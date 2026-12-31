cmake_minimum_required(VERSION 3.16)

project(c_mysql_con C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_library(c_mysql_con_lib
    src/c_mysql_con.c
    src/mysql_stream.c
    src/mysql_parser.c
    src/mysql_byteorder.c
    src/sha1.c
    src/sha256.c
)

target_include_directories(c_mysql_con_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

if(WIN32)
    target_link_libraries(c_mysql_con_lib PUBLIC ws2_32)
endif()

function(c_mysql_apply_warnings target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /W4)
    else()
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

c_mysql_apply_warnings(c_mysql_con_lib)

add_executable(c_mysql_con_demo src/main.c)
target_link_libraries(c_mysql_con_demo PRIVATE c_mysql_con_lib)
c_mysql_apply_warnings(c_mysql_con_demo)

add_executable(c_mysql_con_test src/test_mysql_con.c)
target_link_libraries(c_mysql_con_test PRIVATE c_mysql_con_lib)
c_mysql_apply_warnings(c_mysql_con_test)

set(EXAMPLE_TARGETS
    01_connect_and_schema
    02_create_insert
    03_read_select
    04_update_and_transaction
    05_delete_and_errors
    06_insert_binary_blob
)

foreach(ex_name IN LISTS EXAMPLE_TARGETS)
    add_executable(example_${ex_name} example/${ex_name}.c)
    target_include_directories(example_${ex_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/example)
    target_link_libraries(example_${ex_name} PRIVATE c_mysql_con_lib)
    c_mysql_apply_warnings(example_${ex_name})
endforeach()
