#define _CRT_SECURE_NO_WARNINGS
#if !defined(_WIN32)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#endif

#include "c_mysql_con.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif
typedef SOCKET c_mysql_socket_t;
#define C_MYSQL_INVALID_SOCKET INVALID_SOCKET
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netdb.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
typedef int c_mysql_socket_t;
#define C_MYSQL_INVALID_SOCKET (-1)
#endif

#include "mysql_stream.h"
#include "mysql_parser.h"
#include "mysql_byteorder.h"
#include "mysql_types.h"
#include "sha1.h"
#include "sha256.h"

/* Capability flags */
#define MYSQL_CAPFLAG_CLIENT_LONG_PASSWORD      0x00000001
#define MYSQL_CAPFLAG_CLIENT_FOUND_ROWS         0x00000002
#define MYSQL_CAPFLAG_CLIENT_LONG_FLAG          0x00000004
#define MYSQL_CAPFLAG_CLIENT_CONNECT_WITH_DB    0x00000008
#define MYSQL_CAPFLAG_CLIENT_LOCAL_FILES        0x00000080
#define MYSQL_CAPFLAG_CLIENT_PROTOCOL_41        0x00000200
#define MYSQL_CAPFLAG_CLIENT_SECURE_CONNECTION  0x00008000
#define MYSQL_CAPFLAG_CLIENT_MULTI_STATEMENTS   0x00010000
#define MYSQL_CAPFLAG_CLIENT_MULTI_RESULTS      0x00020000
#define MYSQL_CAPFLAG_CLIENT_PS_MULTI_RESULTS   0x00040000
#define MYSQL_CAPFLAG_CLIENT_PLUGIN_AUTH        0x00080000

#define MYSQL_CHARSET_UTF8    33
#define MYSQL_CHARSET_UTF8MB4 45
#define MYSQL_CHARSET_BINARY  63

#define C_MYSQL_DEFAULT_PORT "3306"
#define C_MYSQL_RECV_CHUNK 8192

struct c_mysql_con {
    c_mysql_socket_t fd;
    int connected;
    uint8_t seqid;
    uint32_t capability_flags;
    char charset_name[32];
    char server_version[128];
};

static void c_mysql_set_error(c_mysql_error_t *err, int code, int mysql_errno,
                              const char *sqlstate, const char *msg) {
    if (!err) return;
    err->errcode = code;
    err->mysql_errno = mysql_errno;
    if (sqlstate && sqlstate[0]) {
        strncpy(err->sqlstate, sqlstate, 5);
        err->sqlstate[5] = '\0';
    } else {
        strcpy(err->sqlstate, "00000");
    }
    if (!msg) msg = "unknown error";
    strncpy(err->errmsg, msg, sizeof(err->errmsg) - 1);
    err->errmsg[sizeof(err->errmsg) - 1] = '\0';
}

const char *c_mysql_error_message(const c_mysql_error_t *err) {
    if (!err) return "unknown error";
    return err->errmsg[0] ? err->errmsg : "unknown error";
}

const char *c_mysql_server_version(const c_mysql_con_t *conn) {
    if (!conn) return "";
    return conn->server_version;
}

static void c_mysql_set_sys_error(c_mysql_error_t *err, int code, const char *prefix) {
    char buf[512];
#ifdef _WIN32
    int e = WSAGetLastError();
    snprintf(buf, sizeof(buf), "%s: winsock error %d", prefix, e);
#else
    snprintf(buf, sizeof(buf), "%s: %s", prefix, strerror(errno));
#endif
    c_mysql_set_error(err, code, 0, "HY000", buf);
}

static int c_mysql_socket_init(void) {
#ifdef _WIN32
    static int inited = 0;
    if (!inited) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return -1;
        inited = 1;
    }
#endif
    return 0;
}

static void c_mysql_socket_close(c_mysql_socket_t fd) {
    if (fd == C_MYSQL_INVALID_SOCKET) return;
#ifdef _WIN32
    closesocket(fd);
#else
    close(fd);
#endif
}

static int c_mysql_send_all(c_mysql_socket_t fd, const unsigned char *buf, size_t len, c_mysql_error_t *err) {
    size_t off = 0;
    while (off < len) {
#ifdef _WIN32
        int n = send(fd, (const char *)buf + off, (int)(len - off), 0);
#else
        ssize_t n = send(fd, (const char *)buf + off, len - off, 0);
        if (n < 0 && errno == EINTR) continue;
#endif
        if (n <= 0) {
            c_mysql_set_sys_error(err, -1, "send failed");
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

static int c_mysql_recv_some(c_mysql_socket_t fd, unsigned char *buf, size_t cap, c_mysql_error_t *err) {
    for (;;) {
#ifdef _WIN32
        int n = recv(fd, (char *)buf, (int)cap, 0);
#else
        ssize_t n = recv(fd, (char *)buf, cap, 0);
        if (n < 0 && errno == EINTR) continue;
#endif
        if (n == 0) {
            c_mysql_set_error(err, -2, 0, "HY000", "connection closed by peer");
            return -2;
        }
        if (n < 0) {
            c_mysql_set_sys_error(err, -1, "recv failed");
            return -1;
        }
        return (int)n;
    }
}

static int c_mysql_send_packet(c_mysql_con_t *conn, const unsigned char *payload, size_t len,
                               uint8_t *seqid_inout, c_mysql_error_t *err) {
    size_t off = 0;
    uint8_t seq = seqid_inout ? *seqid_inout : conn->seqid;
    if (len == 0) {
        unsigned char hdr[4];
        int3store(hdr, 0);
        hdr[3] = seq++;
        if (c_mysql_send_all(conn->fd, hdr, 4, err) != 0) return -1;
    } else {
        while (off < len) {
            size_t chunk = len - off;
            if (chunk > 0xFFFFFF) chunk = 0xFFFFFF;
            unsigned char hdr[4];
            int3store(hdr, (uint32_t)chunk);
            hdr[3] = seq++;
            if (c_mysql_send_all(conn->fd, hdr, 4, err) != 0) return -1;
            if (c_mysql_send_all(conn->fd, payload + off, chunk, err) != 0) return -1;
            off += chunk;
            if (chunk == 0xFFFFFF && off == len) {
                /* exact multiple: trailing empty packet */
                int3store(hdr, 0);
                hdr[3] = seq++;
                if (c_mysql_send_all(conn->fd, hdr, 4, err) != 0) return -1;
            }
        }
    }
    if (seqid_inout) *seqid_inout = seq;
    else conn->seqid = seq;
    return 0;
}

static int c_mysql_read_packet(c_mysql_con_t *conn, mysql_stream_t *stream,
                               const unsigned char **out_buf, size_t *out_len,
                               c_mysql_error_t *err) {
    unsigned char tmp[C_MYSQL_RECV_CHUNK];
    for (;;) {
        int n = c_mysql_recv_some(conn->fd, tmp, sizeof(tmp), err);
        if (n < 0) return n;
        size_t off = 0;
        while (off < (size_t)n) {
            size_t consumed = (size_t)n - off;
            int r = mysql_stream_write(tmp + off, &consumed, stream);
            if (r < 0) {
                c_mysql_set_error(err, -1, 0, "HY000", "stream buffer allocation failed");
                return -1;
            }
            off += consumed;
            if (r > 0) {
                const void *p = NULL;
                size_t l = 0;
                mysql_stream_get_buf(&p, &l, stream);
                conn->seqid = (uint8_t)(mysql_stream_get_seq(stream) + 1);
                *out_buf = (const unsigned char *)p;
                *out_len = l;
                return 1;
            }
        }
    }
}

/* Read a complete MySQL packet and return ownership of the payload buffer.
 * seqid is updated on conn. */
static int c_mysql_read_payload(c_mysql_con_t *conn, unsigned char **out, size_t *out_len, c_mysql_error_t *err) {
    mysql_stream_t stream;
    mysql_stream_init(&stream);
    const unsigned char *buf = NULL;
    size_t len = 0;
    int r = c_mysql_read_packet(conn, &stream, &buf, &len, err);
    if (r < 0) {
        mysql_stream_deinit(&stream);
        return r;
    }
    if (stream.buf) {
        /* Transfer buffer ownership directly without extra malloc + memcpy */
        *out = (unsigned char *)stream.buf;
        *out_len = len;
        stream.buf = NULL;
        mysql_stream_deinit(&stream);
        return 0;
    }
    unsigned char *empty = (unsigned char *)malloc(1);
    mysql_stream_deinit(&stream);
    if (!empty) {
        c_mysql_set_error(err, -1, 0, "HY000", "out of memory");
        return -1;
    }
    *out = empty;
    *out_len = 0;
    return 0;
}

static void c_mysql_native_password_auth(const char *password, const unsigned char seed[20], unsigned char out[20]) {
    if (!password || password[0] == '\0') {
        memset(out, 0, 20);
        return;
    }
    unsigned char stage1[20];
    unsigned char stage2[20];
    unsigned char combined[40];
    c_mysql_sha1((const unsigned char *)password, strlen(password), stage1);
    c_mysql_sha1(stage1, 20, stage2);
    memcpy(combined, seed, 20);
    memcpy(combined + 20, stage2, 20);
    unsigned char hash3[20];
    c_mysql_sha1(combined, 40, hash3);
    for (int i = 0; i < 20; i++) out[i] = stage1[i] ^ hash3[i];
}

static void c_mysql_caching_sha2_auth(const char *password, const unsigned char seed[20], unsigned char out[32]) {
    if (!password || password[0] == '\0') {
        memset(out, 0, 32);
        return;
    }
    unsigned char stage1[32];
    unsigned char stage2[32];
    unsigned char combined[52];
    unsigned char hash3[32];
    c_mysql_sha256((const unsigned char *)password, strlen(password), stage1);
    c_mysql_sha256(stage1, 32, stage2);
    memcpy(combined, stage2, 32);
    memcpy(combined + 32, seed, 20);
    c_mysql_sha256(combined, 52, hash3);
    for (int i = 0; i < 32; i++) out[i] = stage1[i] ^ hash3[i];
}

static uint8_t c_mysql_charset_code(const char *charset) {
    if (!charset || !charset[0]) return MYSQL_CHARSET_UTF8MB4;
    if (strcmp(charset, "utf8mb4") == 0) return MYSQL_CHARSET_UTF8MB4;
    if (strcmp(charset, "utf8") == 0) return MYSQL_CHARSET_UTF8;
    if (strcmp(charset, "binary") == 0) return MYSQL_CHARSET_BINARY;
    return MYSQL_CHARSET_UTF8MB4;
}

static int c_mysql_parse_handshake(const unsigned char *buf, size_t len,
                                   uint8_t *protocol_version,
                                   uint32_t *capability_flags,
                                   uint8_t *charset,
                                   uint16_t *status_flags,
                                   unsigned char seed_out[20],
                                   char *auth_plugin, size_t auth_plugin_sz,
                                   char *server_version, size_t sv_sz,
                                   c_mysql_error_t *err) {
    const unsigned char *p = buf;
    const unsigned char *end = buf + len;
    if (p >= end) { c_mysql_set_error(err, -2, 0, "HY000", "empty handshake packet"); return -1; }
    *protocol_version = *p++;
    if (*protocol_version == 255) {
        if (p + 2 > end) { c_mysql_set_error(err, -2, 0, "HY000", "bad handshake error packet"); return -1; }
        int code = (int)uint2korr(p);
        p += 2;
        char sqlstate[6] = "HY000";
        const char *msg = (const char *)p;
        size_t msglen = (size_t)(end - p);
        if (p < end && *p == '#') {
            p++;
            if (p + 5 <= end) {
                memcpy(sqlstate, p, 5); sqlstate[5] = '\0';
                p += 5;
                msg = (const char *)p;
                msglen = (size_t)(end - p);
            }
        }
        char m[512]; size_t cpy = msglen < sizeof(m)-1 ? msglen : sizeof(m)-1;
        memcpy(m, msg, cpy); m[cpy] = '\0';
        c_mysql_set_error(err, -1, code, sqlstate, m);
        return -1;
    }
    if (*protocol_version != 10) {
        c_mysql_set_error(err, -1, 0, "HY000", "unsupported mysql protocol version");
        return -1;
    }
    const unsigned char *sv = p;
    while (p < end && *p) p++;
    if (p >= end) { c_mysql_set_error(err, -2, 0, "HY000", "bad handshake (server version)"); return -1; }
    if (server_version && sv_sz) {
        size_t n = (size_t)(p - sv); if (n >= sv_sz) n = sv_sz - 1;
        memcpy(server_version, sv, n); server_version[n] = '\0';
    }
    p++;
    if (p + 4 + 8 + 1 + 2 + 1 + 2 + 2 + 1 + 10 > end) {
        c_mysql_set_error(err, -2, 0, "HY000", "handshake packet too short");
        return -1;
    }
    p += 4; /* connection id */
    memcpy(seed_out, p, 8);
    p += 8;
    p += 1; /* filler */
    uint16_t cap_low = uint2korr(p); p += 2;
    *charset = *p++;
    *status_flags = uint2korr(p); p += 2;
    uint16_t cap_high = uint2korr(p); p += 2;
    *capability_flags = ((uint32_t)cap_high << 16) | cap_low;
    uint8_t auth_len = 0;
    if (*capability_flags & MYSQL_CAPFLAG_CLIENT_PLUGIN_AUTH) {
        auth_len = *p++;
    } else {
        p++;
    }
    p += 10; /* reserved */
    size_t part2_len = 0;
    if (*capability_flags & MYSQL_CAPFLAG_CLIENT_SECURE_CONNECTION) {
        part2_len = 13;
        if (auth_len > 8) {
            size_t total = auth_len;
            part2_len = total - 8;
        }
        if (p + part2_len > end) { c_mysql_set_error(err, -2, 0, "HY000", "handshake auth data truncated"); return -1; }
        size_t copy_n = part2_len > 13 ? 13 : part2_len;
        size_t seed2 = copy_n > 12 ? 12 : copy_n;
        memcpy(seed_out + 8, p, seed2);
        p += part2_len;
    }
    auth_plugin[0] = '\0';
    if ((*capability_flags & MYSQL_CAPFLAG_CLIENT_PLUGIN_AUTH) && p < end) {
        const unsigned char *ns = p;
        while (p < end && *p) p++;
        size_t nlen = (size_t)(p - ns);
        if (nlen >= auth_plugin_sz) nlen = auth_plugin_sz - 1;
        memcpy(auth_plugin, ns, nlen);
        auth_plugin[nlen] = '\0';
    } else {
        strncpy(auth_plugin, "mysql_native_password", auth_plugin_sz - 1);
        auth_plugin[auth_plugin_sz - 1] = '\0';
    }
    return 0;
}

static int c_mysql_read_err_packet(const unsigned char *payload, size_t len, c_mysql_error_t *err) {
    if (len < 3) { c_mysql_set_error(err, -2, 0, "HY000", "malformed error packet"); return -1; }
    const unsigned char *p = payload + 1;
    int code = (int)uint2korr(p);
    p += 2;
    char sqlstate[6] = "HY000";
    const unsigned char *end = payload + len;
    if (p < end && *p == '#') {
        p++;
        if (p + 5 <= end) {
            memcpy(sqlstate, p, 5); sqlstate[5] = '\0';
            p += 5;
        }
    }
    size_t mlen = (size_t)(end - p);
    char m[512]; size_t cpy = mlen < sizeof(m)-1 ? mlen : sizeof(m)-1;
    memcpy(m, p, cpy); m[cpy] = '\0';
    c_mysql_set_error(err, -1, code, sqlstate, m);
    return -1;
}

static int c_mysql_encode_auth_token(const char *plugin, const char *password,
                                     const unsigned char seed[20],
                                     unsigned char out[32], uint8_t *out_len,
                                     c_mysql_error_t *err) {
    if (!password || !password[0]) {
        *out_len = 0;
        return 0;
    }
    if (!plugin || !plugin[0] || strcmp(plugin, "mysql_native_password") == 0) {
        c_mysql_native_password_auth(password, seed, out);
        *out_len = 20;
        return 0;
    }
    if (strcmp(plugin, "caching_sha2_password") == 0) {
        c_mysql_caching_sha2_auth(password, seed, out);
        *out_len = 32;
        return 0;
    }
    char msg[256];
    snprintf(msg, sizeof(msg), "unsupported auth plugin '%s' (supported: mysql_native_password, caching_sha2_password)", plugin);
    c_mysql_set_error(err, -1, 0, "HY000", msg);
    return -1;
}

static int c_mysql_do_handshake(c_mysql_con_t *conn, const char *user, const char *password,
                                const char *db, uint8_t charset, c_mysql_error_t *err) {
    unsigned char *payload = NULL;
    size_t len = 0;
    if (c_mysql_read_payload(conn, &payload, &len, err) != 0) return -1;

    uint8_t proto = 0;
    uint32_t caps = 0;
    uint8_t srv_charset = 0;
    uint16_t status = 0;
    unsigned char seed[20];
    char auth_plugin[64];
    memset(seed, 0, sizeof(seed));
    auth_plugin[0] = '\0';
    conn->server_version[0] = '\0';

    if (c_mysql_parse_handshake(payload, len, &proto, &caps, &srv_charset, &status,
                                seed, auth_plugin, sizeof(auth_plugin),
                                conn->server_version, sizeof(conn->server_version), err) != 0) {
        free(payload);
        return -1;
    }
    free(payload);

    uint32_t client_caps = MYSQL_CAPFLAG_CLIENT_PROTOCOL_41 |
                           MYSQL_CAPFLAG_CLIENT_SECURE_CONNECTION |
                           MYSQL_CAPFLAG_CLIENT_PLUGIN_AUTH |
                           MYSQL_CAPFLAG_CLIENT_MULTI_RESULTS |
                           MYSQL_CAPFLAG_CLIENT_MULTI_STATEMENTS |
                           MYSQL_CAPFLAG_CLIENT_PS_MULTI_RESULTS |
                           MYSQL_CAPFLAG_CLIENT_LOCAL_FILES;
    if (db && db[0]) client_caps |= MYSQL_CAPFLAG_CLIENT_CONNECT_WITH_DB;

    const char *plugin_to_use = auth_plugin[0] ? auth_plugin : "mysql_native_password";
    unsigned char auth_resp[32];
    uint8_t auth_len = 0;
    if (c_mysql_encode_auth_token(plugin_to_use, password, seed, auth_resp, &auth_len, err) != 0) {
        return -1;
    }

    size_t user_len = user ? strlen(user) : 0;
    size_t db_len = (db && db[0]) ? strlen(db) : 0;
    size_t plugin_len = strlen(plugin_to_use);
    size_t pkt_len = 4 + 4 + 1 + 23 + (user_len + 1) + 1 + auth_len + (db_len ? (db_len + 1) : 0) + (plugin_len + 1);
    unsigned char *pkt = (unsigned char *)malloc(pkt_len);
    if (!pkt) { c_mysql_set_error(err, -1, 0, "HY000", "out of memory"); return -1; }
    unsigned char *w = pkt;

    int4store(w, client_caps); w += 4;
    int4store(w, 0x01000000); w += 4; /* max packet size 16MB */
    *w++ = charset;
    memset(w, 0, 23); w += 23;
    if (user_len) { memcpy(w, user, user_len); w += user_len; }
    *w++ = 0;
    *w++ = auth_len;
    if (auth_len) { memcpy(w, auth_resp, auth_len); w += auth_len; }
    if (db_len) { memcpy(w, db, db_len); w += db_len; *w++ = 0; }
    memcpy(w, plugin_to_use, plugin_len); w += plugin_len;
    *w++ = 0;

    size_t actual_len = (size_t)(w - pkt);
    uint8_t seq = conn->seqid;
    int sr = c_mysql_send_packet(conn, pkt, actual_len, &seq, err);
    free(pkt);
    if (sr != 0) return -1;
    conn->seqid = seq;

    unsigned char *resp = NULL;
    size_t resp_len = 0;
    if (c_mysql_read_payload(conn, &resp, &resp_len, err) != 0) return -1;

    if (resp_len == 0) {
        free(resp);
        c_mysql_set_error(err, -2, 0, "HY000", "empty auth response");
        return -1;
    }

    unsigned char first = resp[0];
    if (first == 0x00) {
        free(resp);
        conn->capability_flags = caps;
        conn->connected = 1;
        return 0;
    }
    if (first == 0xFF) {
        c_mysql_read_err_packet(resp, resp_len, err);
        free(resp);
        return -1;
    }
    if (first == 0x01 && resp_len >= 2 && resp[1] == 0x03) {
        /* caching_sha2_password fast auth success, read following OK packet */
        free(resp);
        unsigned char *ok_resp = NULL;
        size_t ok_len = 0;
        if (c_mysql_read_payload(conn, &ok_resp, &ok_len, err) != 0) return -1;
        if (ok_len > 0 && ok_resp[0] == 0x00) {
            free(ok_resp);
            conn->capability_flags = caps;
            conn->connected = 1;
            return 0;
        }
        if (ok_len > 0 && ok_resp[0] == 0xFF) {
            c_mysql_read_err_packet(ok_resp, ok_len, err);
            free(ok_resp);
            return -1;
        }
        free(ok_resp);
        c_mysql_set_error(err, -1, 0, "HY000", "unexpected packet after caching_sha2 fast auth");
        return -1;
    }
    if (first == 0xFE) {
        const unsigned char *p = resp + 1;
        const unsigned char *end = resp + resp_len;
        const unsigned char *ns = p;
        while (p < end && *p) p++;
        char plugin2[64];
        size_t nlen = (size_t)(p - ns);
        if (nlen >= sizeof(plugin2)) nlen = sizeof(plugin2) - 1;
        memcpy(plugin2, ns, nlen); plugin2[nlen] = '\0';
        if (p < end) p++;
        unsigned char seed2[20]; memset(seed2, 0, sizeof(seed2));
        size_t remain = (size_t)(end - p);
        if (remain >= 20) memcpy(seed2, p, 20);
        else if (remain > 0) memcpy(seed2, p, remain);

        unsigned char auth2[32];
        uint8_t a2len = 0;
        if (c_mysql_encode_auth_token(plugin2, password, seed2, auth2, &a2len, err) != 0) {
            free(resp);
            return -1;
        }
        free(resp);
        uint8_t seq2 = conn->seqid;
        if (c_mysql_send_packet(conn, a2len ? auth2 : NULL, a2len, &seq2, err) != 0) return -1;
        conn->seqid = seq2;

        unsigned char *resp2 = NULL; size_t resp2_len = 0;
        if (c_mysql_read_payload(conn, &resp2, &resp2_len, err) != 0) return -1;
        if (resp2_len > 0 && resp2[0] == 0x00) {
            free(resp2);
            conn->capability_flags = caps;
            conn->connected = 1;
            return 0;
        }
        if (resp2_len >= 2 && resp2[0] == 0x01 && resp2[1] == 0x03) {
            free(resp2);
            unsigned char *ok_resp = NULL; size_t ok_len = 0;
            if (c_mysql_read_payload(conn, &ok_resp, &ok_len, err) != 0) return -1;
            if (ok_len > 0 && ok_resp[0] == 0x00) {
                free(ok_resp);
                conn->capability_flags = caps;
                conn->connected = 1;
                return 0;
            }
            if (ok_len > 0 && ok_resp[0] == 0xFF) {
                c_mysql_read_err_packet(ok_resp, ok_len, err);
                free(ok_resp);
                return -1;
            }
            free(ok_resp);
            c_mysql_set_error(err, -1, 0, "HY000", "unexpected packet after auth switch fast auth");
            return -1;
        }
        if (resp2_len > 0 && resp2[0] == 0xFF) {
            c_mysql_read_err_packet(resp2, resp2_len, err);
            free(resp2);
            return -1;
        }
        free(resp2);
        c_mysql_set_error(err, -1, 0, "HY000", "unexpected auth switch response");
        return -1;
    }

    char msg[128];
    snprintf(msg, sizeof(msg), "unexpected auth response packet type 0x%02x", (unsigned)first);
    c_mysql_set_error(err, -1, 0, "HY000", msg);
    free(resp);
    return -1;
}

int c_mysql_connect(c_mysql_con_t **out, const char *host, const char *port,
                    const char *user, const char *password, const char *db,
                    const char *charset, c_mysql_error_t *err) {
    if (!out) {
        c_mysql_set_error(err, -1, 0, "HY000", "out pointer is NULL");
        return -1;
    }
    *out = NULL;
    if (!host || !host[0]) host = "127.0.0.1";
    if (!port || !port[0]) port = C_MYSQL_DEFAULT_PORT;
    if (!user) user = "";
    if (!password) password = "";
    if (!db) db = "";

    char *endp = NULL;
    long port_num = strtol(port, &endp, 10);
    if (endp == port || *endp != '\0' || port_num <= 0 || port_num > 65535) {
        c_mysql_set_error(err, -1, 0, "HY000", "invalid port number");
        return -1;
    }

    if (c_mysql_socket_init() != 0) {
        c_mysql_set_error(err, -1, 0, "HY000", "socket init failed");
        return -1;
    }

#ifdef _WIN32
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    int gai = getaddrinfo(host, port, &hints, &res);
    if (gai != 0) {
        char msg[256];
        snprintf(msg, sizeof(msg), "getaddrinfo(%s:%s) failed: %s", host, port, gai_strerrorA(gai));
        c_mysql_set_error(err, -1, 0, "HY000", msg);
        return -1;
    }
    c_mysql_socket_t fd = C_MYSQL_INVALID_SOCKET;
    struct addrinfo *rp;
    for (rp = res; rp != NULL; rp = rp->ai_next) {
        fd = (c_mysql_socket_t)socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd == C_MYSQL_INVALID_SOCKET) continue;
        if (connect(fd, rp->ai_addr, (int)rp->ai_addrlen) == 0) break;
        c_mysql_socket_close(fd);
        fd = C_MYSQL_INVALID_SOCKET;
    }
    freeaddrinfo(res);
    if (fd == C_MYSQL_INVALID_SOCKET) {
        c_mysql_set_sys_error(err, -1, "connect failed");
        return -1;
    }
#else
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)port_num);
    unsigned long addr = inet_addr(host);
    if (addr == INADDR_NONE) {
        struct hostent *he = gethostbyname(host);
        if (!he || !he->h_addr_list || !he->h_addr_list[0]) {
            char msg[256];
            snprintf(msg, sizeof(msg), "resolve host failed: %s", host);
            c_mysql_set_error(err, -1, 0, "HY000", msg);
            return -1;
        }
        memcpy(&sa.sin_addr, he->h_addr_list[0], (size_t)he->h_length);
    } else {
        sa.sin_addr.s_addr = addr;
    }
    c_mysql_socket_t fd = (c_mysql_socket_t)socket(AF_INET, SOCK_STREAM, 0);
    if (fd == C_MYSQL_INVALID_SOCKET) {
        c_mysql_set_sys_error(err, -1, "socket failed");
        return -1;
    }
    if (connect(fd, (struct sockaddr *)&sa, (int)sizeof(sa)) != 0) {
        c_mysql_set_sys_error(err, -1, "connect failed");
        c_mysql_socket_close(fd);
        return -1;
    }
#endif

    c_mysql_con_t *conn = (c_mysql_con_t *)calloc(1, sizeof(*conn));
    if (!conn) {
        c_mysql_socket_close(fd);
        c_mysql_set_error(err, -1, 0, "HY000", "out of memory");
        return -1;
    }
    conn->fd = fd;
    conn->connected = 0;
    conn->seqid = 0;
    strncpy(conn->charset_name, (charset && charset[0]) ? charset : "utf8mb4", sizeof(conn->charset_name) - 1);

    if (c_mysql_do_handshake(conn, user, password, db, c_mysql_charset_code(conn->charset_name), err) != 0) {
        c_mysql_socket_close(fd);
        free(conn);
        return -1;
    }

    c_mysql_set_error(err, 0, 0, "00000", "");
    *out = conn;
    return 0;
}

static char *c_mysql_strdup_range(const char *base, size_t off, size_t len) {
    char *s = (char *)malloc(len + 1);
    if (!s) return NULL;
    if (len && base) memcpy(s, base + off, len);
    s[len] = '\0';
    return s;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + c - 'a';
    if (c >= 'A' && c <= 'F') return 10 + c - 'A';
    return -1;
}

static void c_mysql_urldecode(const char *src, size_t len, char *dst, size_t dst_sz) {
    size_t di = 0;
    if (!dst || dst_sz == 0) return;
    for (size_t i = 0; i < len && di + 1 < dst_sz; i++) {
        if (src[i] == '%' && i + 2 < len) {
            int hi = hexval(src[i+1]);
            int lo = hexval(src[i+2]);
            if (hi >= 0 && lo >= 0) { dst[di++] = (char)((hi << 4) | lo); i += 2; continue; }
        }
        if (src[i] == '+') { dst[di++] = ' '; continue; }
        dst[di++] = src[i];
    }
    dst[di] = '\0';
}

static void c_mysql_copy_str(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    strncpy(dst, src, dst_sz - 1);
    dst[dst_sz - 1] = '\0';
}

int c_mysql_parse_url(const char *url,
                      char *host, size_t host_sz,
                      char *port, size_t port_sz,
                      char *user, size_t user_sz,
                      char *pass, size_t pass_sz,
                      char *db, size_t db_sz,
                      char *charset, size_t charset_sz,
                      char *err, size_t err_sz) {
    if (host && host_sz) host[0] = '\0';
    if (port && port_sz) port[0] = '\0';
    if (user && user_sz) user[0] = '\0';
    if (pass && pass_sz) pass[0] = '\0';
    if (db && db_sz) db[0] = '\0';
    if (charset && charset_sz) charset[0] = '\0';
    if (!url) { c_mysql_copy_str(err, err_sz, "url is NULL"); return -1; }
    const char *p = url;
    const char *scheme_end = strstr(p, "://");
    if (!scheme_end) { c_mysql_copy_str(err, err_sz, "invalid url: missing scheme"); return -1; }
    size_t scheme_len = (size_t)(scheme_end - p);
    if (!(scheme_len == 5 && strncmp(p, "mysql", 5) == 0) &&
        !(scheme_len == 7 && strncmp(p, "mariadb", 7) == 0)) {
        c_mysql_copy_str(err, err_sz, "invalid url: scheme must be mysql:// or mariadb://");
        return -1;
    }
    p = scheme_end + 3;
    const char *slash = strchr(p, '/');
    const char *qmark = strchr(p, '?');
    const char *authority_end = p + strlen(p);
    if (slash && slash < authority_end) authority_end = slash;
    if (qmark && qmark < authority_end) authority_end = qmark;

    const char *at = NULL;
    for (const char *t = authority_end; t > p; --t) {
        if (t[-1] == '@') { at = t - 1; break; }
    }
    const char *hostport = p;
    if (at) {
        const char *colon = NULL;
        for (const char *t = p; t < at; ++t) { if (*t == ':') { colon = t; break; } }
        if (colon) {
            c_mysql_urldecode(p, (size_t)(colon - p), user, user_sz);
            c_mysql_urldecode(colon + 1, (size_t)(at - (colon + 1)), pass, pass_sz);
        } else {
            c_mysql_urldecode(p, (size_t)(at - p), user, user_sz);
        }
        hostport = at + 1;
    }
    if (*hostport == '[') {
        const char *rb = strchr(hostport, ']');
        if (!rb || rb >= authority_end) { c_mysql_copy_str(err, err_sz, "invalid url: bad ipv6 host"); return -1; }
        if (host && host_sz > 0) {
            size_t hlen = (size_t)(rb - hostport - 1);
            if (hlen >= host_sz) hlen = host_sz - 1;
            memcpy(host, hostport + 1, hlen); host[hlen] = '\0';
        }
        if (rb + 1 < authority_end && rb[1] == ':' && port && port_sz > 0) {
            size_t plen = (size_t)(authority_end - (rb + 2));
            if (plen >= port_sz) plen = port_sz - 1;
            memcpy(port, rb + 2, plen); port[plen] = '\0';
        }
    } else {
        const char *colon = NULL;
        for (const char *t = authority_end; t > hostport; --t) {
            if (t[-1] == ':') { colon = t - 1; break; }
        }
        if (colon) {
            if (host && host_sz > 0) {
                size_t hlen = (size_t)(colon - hostport);
                if (hlen >= host_sz) hlen = host_sz - 1;
                memcpy(host, hostport, hlen); host[hlen] = '\0';
            }
            if (port && port_sz > 0) {
                size_t plen = (size_t)(authority_end - (colon + 1));
                if (plen >= port_sz) plen = port_sz - 1;
                memcpy(port, colon + 1, plen); port[plen] = '\0';
            }
        } else if (host && host_sz > 0) {
            size_t hlen = (size_t)(authority_end - hostport);
            if (hlen >= host_sz) hlen = host_sz - 1;
            memcpy(host, hostport, hlen); host[hlen] = '\0';
        }
    }

    const char *path = slash && slash < (url + strlen(url)) ? slash : NULL;
    if (path) {
        const char *path_end = qmark ? qmark : (url + strlen(url));
        if (path_end > path + 1) {
            c_mysql_urldecode(path + 1, (size_t)(path_end - (path + 1)), db, db_sz);
        }
    }
    if (qmark) {
        const char *q = qmark + 1;
        const char *qend = url + strlen(url);
        while (q < qend) {
            const char *amp = memchr(q, '&', (size_t)(qend - q));
            const char *pair_end = amp ? amp : qend;
            const char *eq = memchr(q, '=', (size_t)(pair_end - q));
            const char *k = q;
            size_t klen = eq ? (size_t)(eq - q) : (size_t)(pair_end - q);
            const char *v = eq ? eq + 1 : pair_end;
            size_t vlen = (size_t)(pair_end - v);
            char key[64], val[64];
            c_mysql_urldecode(k, klen, key, sizeof(key));
            c_mysql_urldecode(v, vlen, val, sizeof(val));
            if (strcmp(key, "character_set") == 0 || strcmp(key, "charset") == 0) {
                c_mysql_copy_str(charset, charset_sz, val);
            } else if (strcmp(key, "user") == 0 && user && !user[0]) {
                c_mysql_copy_str(user, user_sz, val);
            } else if (strcmp(key, "password") == 0 && pass && !pass[0]) {
                c_mysql_copy_str(pass, pass_sz, val);
            }
            q = pair_end + (amp ? 1 : 0);
        }
    }

    if (host && host_sz > 0 && !host[0]) c_mysql_copy_str(host, host_sz, "127.0.0.1");
    if (port && port_sz > 0 && !port[0]) c_mysql_copy_str(port, port_sz, C_MYSQL_DEFAULT_PORT);
    if (charset && charset_sz > 0 && !charset[0]) c_mysql_copy_str(charset, charset_sz, "utf8mb4");
    return 0;
}

void c_mysql_result_free(c_mysql_result_t *res) {
    if (!res) return;
    if (res->rows && res->col_count) {
        unsigned long long total = res->row_count * res->col_count;
        for (unsigned long long i = 0; i < total; i++) {
            free(res->rows[i].data);
        }
    }
    free(res->rows);
    if (res->cols) {
        for (unsigned int i = 0; i < res->col_count; i++) {
            free(res->cols[i].name);
            free(res->cols[i].db);
            free(res->cols[i].table);
            free(res->cols[i].org_name);
            free(res->cols[i].type);
        }
    }
    free(res->cols);
    free(res->info);
    memset(res, 0, sizeof(*res));
}

static int c_mysql_fill_result(const mysql_parser_t *parser, c_mysql_result_t *res, c_mysql_error_t *err) {
    if (res) memset(res, 0, sizeof(*res));
    if (parser->packet_type == MYSQL_PACKET_ERROR) {
        const char *msg = NULL; size_t mlen = 0;
        mysql_parser_get_err_msg(&msg, &mlen, (mysql_parser_t *)parser);
        char m[512]; size_t c = mlen < sizeof(m)-1 ? mlen : sizeof(m)-1;
        memcpy(m, msg, c); m[c] = '\0';
        c_mysql_set_error(err, -1, parser->error, "HY000", m);
        if (parser->net_state_offset && err) {
            const char *st = (const char *)parser->buf + parser->net_state_offset;
            memcpy(err->sqlstate, st, 5); err->sqlstate[5] = '\0';
        }
        return -1;
    }

    if (!res) {
        c_mysql_set_error(err, 0, 0, "00000", "");
        return 0;
    }

    mysql_result_set_cursor_t cursor;
    struct __mysql_result_set *rs = NULL;
    mysql_result_set_cursor_init(&cursor, (mysql_parser_t *)parser);
    if (mysql_result_set_cursor_next(&rs, &cursor) != 0 || !rs) {
        res->has_resultset = 0;
        c_mysql_set_error(err, 0, 0, "00000", "");
        return 0;
    }

    if (rs->type == MYSQL_PACKET_OK) {
        res->has_resultset = 0;
        res->affected_rows = rs->affected_rows;
        res->insert_id = rs->insert_id;
        res->warnings = (unsigned int)rs->warning_count;
        res->server_status = (unsigned int)rs->server_status;
        if (rs->info_len > 0 && parser->buf) {
            res->info = c_mysql_strdup_range((const char *)parser->buf, rs->info_offset, (size_t)rs->info_len);
            if (!res->info) {
                c_mysql_set_error(err, -1, 0, "HY000", "out of memory");
                return -1;
            }
        }
        c_mysql_set_error(err, 0, 0, "00000", "");
        return 0;
    }
    if (rs->type != MYSQL_PACKET_GET_RESULT) {
        c_mysql_set_error(err, -1, 0, "HY000", "unexpected mysql packet type");
        return -1;
    }

    res->has_resultset = 1;
    res->affected_rows = 0;
    res->insert_id = 0;
    res->warnings = 0;
    res->server_status = (unsigned int)rs->server_status;
    res->col_count = (unsigned int)rs->field_count;
    res->row_count = (unsigned long long)rs->row_count;

    if (res->col_count > 0) {
        res->cols = (c_mysql_col_t *)calloc(res->col_count, sizeof(c_mysql_col_t));
        if (!res->cols) { c_mysql_set_error(err, -1, 0, "HY000", "out of memory"); goto fail; }
        for (unsigned int i = 0; i < res->col_count; i++) {
            const mysql_field_t *f = rs->fields[i];
            const char *base = (const char *)parser->buf;
            res->cols[i].name = c_mysql_strdup_range(base, f->name_offset, (size_t)f->name_length);
            res->cols[i].org_name = c_mysql_strdup_range(base, f->org_name_offset, (size_t)f->org_name_length);
            res->cols[i].db = c_mysql_strdup_range(base, f->db_offset, (size_t)f->db_length);
            res->cols[i].table = c_mysql_strdup_range(base, f->table_offset, (size_t)f->table_length);
            const char *t = datatype2str(f->data_type);
            res->cols[i].type = c_mysql_strdup_range(t, 0, strlen(t));
            if (!res->cols[i].name || !res->cols[i].org_name || !res->cols[i].db ||
                !res->cols[i].table || !res->cols[i].type) {
                c_mysql_set_error(err, -1, 0, "HY000", "out of memory");
                goto fail;
            }
            res->cols[i].charsetnr = (unsigned int)f->charsetnr;
            res->cols[i].length = (unsigned long)f->length;
            res->cols[i].flags = (unsigned int)f->flags;
            res->cols[i].decimals = (unsigned char)f->decimals;
        }
    }

    if (res->row_count > 0 && res->col_count > 0) {
        if (res->row_count > (SIZE_MAX / sizeof(c_mysql_cell_t)) / res->col_count) {
            c_mysql_set_error(err, -1, 0, "HY000", "result set size overflow");
            goto fail;
        }
        unsigned long long total = res->row_count * res->col_count;
        res->rows = (c_mysql_cell_t *)calloc((size_t)total, sizeof(c_mysql_cell_t));
        if (!res->rows) { c_mysql_set_error(err, -1, 0, "HY000", "out of memory"); goto fail; }

        const unsigned char *p = (const unsigned char *)parser->buf + rs->rows_begin_offset;
        const unsigned char *end = (const unsigned char *)parser->buf + rs->rows_end_offset;
        for (unsigned long long r = 0; r < res->row_count; r++) {
            for (unsigned int c = 0; c < res->col_count; c++) {
                if (p >= end) { c_mysql_set_error(err, -2, 0, "HY000", "truncated row data"); goto fail; }
                if (*p == MYSQL_PACKET_HEADER_NULL) {
                    p++;
                    res->rows[r * res->col_count + c].is_null = 1;
                    res->rows[r * res->col_count + c].data = NULL;
                    res->rows[r * res->col_count + c].len = 0;
                } else {
                    const unsigned char *cell = NULL;
                    unsigned long long clen = 0;
                    int dr = decode_string(&cell, &clen, &p, end);
                    if (dr <= 0) { c_mysql_set_error(err, -2, 0, "HY000", "malformed row data"); goto fail; }
                    char *copy = (char *)malloc((size_t)clen + 1);
                    if (!copy) { c_mysql_set_error(err, -1, 0, "HY000", "out of memory"); goto fail; }
                    if (clen) memcpy(copy, cell, (size_t)clen);
                    copy[clen] = '\0';
                    res->rows[r * res->col_count + c].is_null = 0;
                    res->rows[r * res->col_count + c].data = copy;
                    res->rows[r * res->col_count + c].len = (size_t)clen;
                }
            }
        }
    }

    c_mysql_set_error(err, 0, 0, "00000", "");
    return 0;
fail:
    c_mysql_result_free(res);
    return -1;
}

static int c_mysql_feed_parser(mysql_stream_t *stream, mysql_parser_t *parser,
                               const unsigned char *data, size_t n,
                               int *done, c_mysql_error_t *err) {
    size_t off = 0;
    while (off < n) {
        size_t consumed = n - off;
        int r = mysql_stream_write(data + off, &consumed, stream);
        if (r < 0) {
            c_mysql_set_error(err, -1, 0, "HY000", "stream buffer allocation failed");
            return -1;
        }
        off += consumed;
        if (r > 0) {
            const void *buf = NULL; size_t blen = 0;
            mysql_stream_get_buf(&buf, &blen, stream);
            int pr = mysql_parser_parse(buf, blen, parser);
            if (pr < 0) {
                if (pr == -2) c_mysql_set_error(err, -2, 0, "HY000", "malformed mysql packet");
                else c_mysql_set_error(err, -1, 0, "HY000", "mysql parser error");
                return -1;
            }
            if (pr == 1) { *done = 1; return 0; }
        }
    }
    return 0;
}

static int c_mysql_send_command(c_mysql_con_t *conn, uint8_t cmd,
                                const void *arg, size_t arg_len,
                                c_mysql_result_t *res, c_mysql_error_t *err) {
    if (res) memset(res, 0, sizeof(*res));
    if (!conn || !c_mysql_is_connected(conn)) {
        c_mysql_set_error(err, -1, 0, "HY000", "not connected");
        return -1;
    }

    size_t payload_len = 1 + arg_len;
    unsigned char *payload = (unsigned char *)malloc(payload_len);
    if (!payload) { c_mysql_set_error(err, -1, 0, "HY000", "out of memory"); return -1; }
    payload[0] = cmd;
    if (arg_len && arg) memcpy(payload + 1, arg, arg_len);

    uint8_t seq = 0;
    int sr = c_mysql_send_packet(conn, payload, payload_len, &seq, err);
    free(payload);
    if (sr != 0) {
        conn->connected = 0;
        return -1;
    }
    conn->seqid = seq;

    mysql_stream_t stream;
    mysql_stream_init(&stream);
    mysql_parser_t parser;
    mysql_parser_init(&parser);
    mysql_parser_set_command(cmd, &parser);

    int done = 0;
    int rc = 0;
    unsigned char tmp[C_MYSQL_RECV_CHUNK];
    while (!done) {
        int n = c_mysql_recv_some(conn->fd, tmp, sizeof(tmp), err);
        if (n < 0) { rc = -1; conn->connected = 0; break; }
        if (c_mysql_feed_parser(&stream, &parser, tmp, (size_t)n, &done, err) != 0) { rc = -1; break; }
    }

    parser.buf = stream.buf;
    if (rc == 0) {
        rc = c_mysql_fill_result(&parser, res, err);
    }

    mysql_parser_deinit(&parser);
    mysql_stream_deinit(&stream);
    return rc;
}

int c_mysql_query_len(c_mysql_con_t *conn, const char *sql, size_t sql_len,
                      c_mysql_result_t *res, c_mysql_error_t *err) {
    if (!sql) { sql = ""; sql_len = 0; }
    return c_mysql_send_command(conn, MYSQL_COM_QUERY, sql, sql_len, res, err);
}

int c_mysql_query(c_mysql_con_t *conn, const char *sql, c_mysql_result_t *res, c_mysql_error_t *err) {
    if (!sql) sql = "";
    return c_mysql_query_len(conn, sql, strlen(sql), res, err);
}

int c_mysql_exec(c_mysql_con_t *conn, const char *sql,
                 unsigned long long *affected_rows,
                 unsigned long long *insert_id,
                 c_mysql_error_t *err) {
    c_mysql_result_t res;
    memset(&res, 0, sizeof(res));
    if (c_mysql_query(conn, sql, &res, err) != 0) {
        c_mysql_result_free(&res);
        return -1;
    }
    if (affected_rows) *affected_rows = res.affected_rows;
    if (insert_id) *insert_id = res.insert_id;
    c_mysql_result_free(&res);
    return 0;
}

int c_mysql_ping(c_mysql_con_t *conn, c_mysql_error_t *err) {
    return c_mysql_send_command(conn, MYSQL_COM_PING, NULL, 0, NULL, err);
}

int c_mysql_select_db(c_mysql_con_t *conn, const char *db, c_mysql_error_t *err) {
    if (!db || !db[0]) {
        c_mysql_set_error(err, -1, 0, "HY000", "database name is empty");
        return -1;
    }
    return c_mysql_send_command(conn, MYSQL_COM_INIT_DB, db, strlen(db), NULL, err);
}

int c_mysql_begin(c_mysql_con_t *conn, c_mysql_error_t *err) {
    return c_mysql_exec(conn, "START TRANSACTION", NULL, NULL, err);
}

int c_mysql_commit(c_mysql_con_t *conn, c_mysql_error_t *err) {
    return c_mysql_exec(conn, "COMMIT", NULL, NULL, err);
}

int c_mysql_rollback(c_mysql_con_t *conn, c_mysql_error_t *err) {
    return c_mysql_exec(conn, "ROLLBACK", NULL, NULL, err);
}

size_t c_mysql_escape_string(char *dst, size_t dst_sz, const char *src, size_t src_len) {
    if (!dst || dst_sz == 0) return (size_t)-1;
    if (!src && src_len > 0) return (size_t)-1;
    size_t di = 0;
    for (size_t i = 0; i < src_len; i++) {
        char c = src[i];
        char esc = 0;
        switch (c) {
            case '\0': esc = '0'; break;
            case '\n': esc = 'n'; break;
            case '\r': esc = 'r'; break;
            case '\\': esc = '\\'; break;
            case '\'': esc = '\''; break;
            case '\"': esc = '\"'; break;
            case '\x1a': esc = 'Z'; break;
            default: esc = 0; break;
        }
        if (esc) {
            if (di + 2 >= dst_sz) { dst[0] = '\0'; return (size_t)-1; }
            dst[di++] = '\\';
            dst[di++] = esc;
        } else {
            if (di + 1 >= dst_sz) { dst[0] = '\0'; return (size_t)-1; }
            dst[di++] = c;
        }
    }
    dst[di] = '\0';
    return di;
}

const c_mysql_cell_t *c_mysql_result_cell(const c_mysql_result_t *res,
                                          unsigned long long row,
                                          unsigned int col) {
    if (!res || !res->has_resultset || !res->rows) return NULL;
    if (row >= res->row_count || col >= res->col_count) return NULL;
    return &res->rows[row * res->col_count + col];
}

int c_mysql_result_find_col(const c_mysql_result_t *res, const char *col_name) {
    if (!res || !res->cols || !col_name) return -1;
    for (unsigned int i = 0; i < res->col_count; i++) {
        if (res->cols[i].name && strcmp(res->cols[i].name, col_name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

const char *c_mysql_result_get_str(const c_mysql_result_t *res,
                                   unsigned long long row,
                                   unsigned int col,
                                   const char *default_val) {
    const c_mysql_cell_t *cell = c_mysql_result_cell(res, row, col);
    if (!cell || cell->is_null || !cell->data) return default_val;
    return cell->data;
}

long long c_mysql_result_get_int64(const c_mysql_result_t *res,
                                   unsigned long long row,
                                   unsigned int col,
                                   long long default_val) {
    const c_mysql_cell_t *cell = c_mysql_result_cell(res, row, col);
    if (!cell || cell->is_null || !cell->data || !cell->data[0]) return default_val;
    char *endp = NULL;
    long long val = strtoll(cell->data, &endp, 10);
    if (endp == cell->data) return default_val;
    return val;
}

double c_mysql_result_get_double(const c_mysql_result_t *res,
                                 unsigned long long row,
                                 unsigned int col,
                                 double default_val) {
    const c_mysql_cell_t *cell = c_mysql_result_cell(res, row, col);
    if (!cell || cell->is_null || !cell->data || !cell->data[0]) return default_val;
    char *endp = NULL;
    double val = strtod(cell->data, &endp);
    if (endp == cell->data) return default_val;
    return val;
}

int c_mysql_connect_url(c_mysql_con_t **out, const char *url, c_mysql_error_t *err) {
    char host[256]={0}, port[32]={0}, user[256]={0}, pass[256]={0}, db[256]={0}, charset[64]={0}, perr[256]={0};
    if (c_mysql_parse_url(url, host, sizeof(host), port, sizeof(port), user, sizeof(user), pass, sizeof(pass),
                          db, sizeof(db), charset, sizeof(charset), perr, sizeof(perr)) != 0) {
        c_mysql_set_error(err, -1, 0, "HY000", perr[0] ? perr : "invalid url");
        return -1;
    }
    return c_mysql_connect(out, host, port, user, pass, db, charset, err);
}

int c_mysql_is_connected(const c_mysql_con_t *conn) {
    return conn && conn->connected && conn->fd != C_MYSQL_INVALID_SOCKET;
}

void c_mysql_close(c_mysql_con_t *conn) {
    if (!conn) return;
    if (conn->fd != C_MYSQL_INVALID_SOCKET) {
        unsigned char quit = MYSQL_COM_QUIT;
        uint8_t seq = 0;
        c_mysql_error_t e; memset(&e, 0, sizeof(e));
        c_mysql_send_packet(conn, &quit, 1, &seq, &e);
        c_mysql_socket_close(conn->fd);
        conn->fd = C_MYSQL_INVALID_SOCKET;
    }
    conn->connected = 0;
    free(conn);
}
