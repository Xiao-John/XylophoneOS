# SPDX-License-Identifier: LicenseRef-MITNC-1.0
cmake_minimum_required(VERSION 3.21)
project(mobius_input_host LANGUAGES CXX)
find_package(Qt6 REQUIRED COMPONENTS Widgets GuiPrivate Test)

set(port "${CMAKE_CURRENT_SOURCE_DIR}/../../../src/ports/qt6/input_method")
include("${port}/pinyin.cmake")
add_executable(input_host input_host.cpp)
target_link_libraries(input_host PRIVATE Qt6::Test)
mobius_link_pinyin(input_host input_host "${XOS_PINYIN_INPUTS}")
set_source_files_properties(input_host.cpp "${port}/pinyin_context.cpp"
    PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
if(INPUT_SANITIZE)
    foreach(target IN ITEMS input_host mobius_pinyin)
        target_compile_options(${target} PRIVATE -O1 -g -fno-omit-frame-pointer
            -fsanitize=address,undefined -fno-sanitize-recover=all)
    endforeach()
    target_link_options(input_host PRIVATE -fsanitize=address,undefined)
endif()
