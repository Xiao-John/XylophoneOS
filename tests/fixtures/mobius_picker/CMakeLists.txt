# SPDX-License-Identifier: LicenseRef-MITNC-1.0
cmake_minimum_required(VERSION 3.21)
project(mobius_picker_host LANGUAGES CXX)
find_package(Qt6 REQUIRED COMPONENTS Widgets Test)
set(CMAKE_CXX_STANDARD 20)
set(root "${CMAKE_CURRENT_SOURCE_DIR}/../../..")
set(aurora "${root}/src/ports/qt6/aurora")
set(fatfs "${root}/src/third_party/fatfs")
add_executable(picker_host
    picker_host.cpp
    "${root}/tests/fixtures/file_semantics/libc_service.cpp"
    "${root}/src/user/sdk/file_client.cpp"
    "${root}/src/user/sdk/text.cpp"
    "${root}/src/user/services/fatfs_unicode.cpp"
    "${root}/src/user/loader/elf.cpp"
    "${fatfs}/ff.c"
    "${aurora}/style.cpp"
    "${aurora}/theme.cpp"
    "${aurora}/blur.cpp"
    "${aurora}/semantics.cpp"
    "${aurora}/ssg.cpp")
set_source_files_properties("${fatfs}/ff.c" PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-w")
target_include_directories(picker_host PRIVATE "${root}/src/shared/include" "${fatfs}")
target_compile_options(picker_host PRIVATE -idirafter "${root}/src/user/include"
    -ffunction-sections -fdata-sections -O1)
target_link_libraries(picker_host PRIVATE Qt6::Widgets Qt6::Test)
qt6_add_resources(picker_host xos_aurora PREFIX /xos BASE "${aurora}/assets"
    FILES "${aurora}/assets/aurora.bmp")
if(APPLE)
    target_link_options(picker_host PRIVATE -Wl,-dead_strip)
    foreach(hook xos_console_read_hook xos_console_write_hook xos_file_request_id xos_file_session_exchange
            xos_file_session_exchange_until xos_file_session_lock xos_file_session_lock_until xos_file_session_unlock)
        target_link_options(picker_host PRIVATE "-Wl,-U,_${hook}")
    endforeach()
else()
    target_link_options(picker_host PRIVATE -Wl,--gc-sections)
endif()
if(PICKER_SESSION_APPEARANCE)
    target_compile_definitions(picker_host PRIVATE XOS_SESSION_APPEARANCE=1)
endif()
if(PICKER_SANITIZE)
    target_compile_options(picker_host PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(picker_host PRIVATE -fsanitize=address,undefined)
endif()
