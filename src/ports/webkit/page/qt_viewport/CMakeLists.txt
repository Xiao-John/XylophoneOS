# SPDX-License-Identifier: LicenseRef-MITNC-1.0
cmake_minimum_required(VERSION 3.21)
project(clarke_viewport LANGUAGES CXX)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "XOS" OR NOT XOS_GLIBC_SDK)
    message(FATAL_ERROR "Use the XOS glibc Qt Widgets toolchain")
endif()

find_package(Qt6 6.8.3 EXACT REQUIRED COMPONENTS Widgets)
set(inputs "")
foreach(module IN ITEMS Core Gui Widgets BundledFreetype BundledHarfbuzz BundledPcre2 BundledZLIB)
    get_target_property(type Qt6::${module} TYPE)
    get_target_property(archive Qt6::${module} IMPORTED_LOCATION_RELEASE)
    file(REAL_PATH "${archive}" selected)
    if(NOT type STREQUAL "STATIC_LIBRARY" OR NOT EXISTS "${selected}")
        message(FATAL_ERROR "Missing static Qt 6.8.3 archive for ${module}")
    endif()
    string(APPEND inputs "${module}=${selected}\n")
endforeach()
string(APPEND inputs "moc=$<TARGET_FILE:Qt6::moc>\nrcc=$<TARGET_FILE:Qt6::rcc>\n")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/qt_inputs.txt" CONTENT "${inputs}")

add_library(clarke_ui OBJECT main.cpp)
target_compile_features(clarke_ui PRIVATE cxx_std_17)
target_link_libraries(clarke_ui PRIVATE Qt6::Widgets)

# The WebCore and Qt font libraries come from the same QtBase archive.
# Both sides must resolve FreeType and HarfBuzz through the same targets.
# Qt's zlib symbols carry the z_ prefix and coexist with WebCore's zlib.
if(CLARKE_ARCHIVES)
    set_property(TARGET Qt6::BundledFreetype PROPERTY IMPORTED_LOCATION_RELEASE "${CLARKE_FREETYPE}")
    set_property(TARGET Qt6::BundledHarfbuzz PROPERTY IMPORTED_LOCATION_RELEASE "${CLARKE_HARFBUZZ}")
    list(REMOVE_ITEM CLARKE_ARCHIVES "${CLARKE_FREETYPE}" "${CLARKE_HARFBUZZ}")
endif()

# Keep SDK startup and termination objects in their toolchain-defined order.
# The static group also covers dependencies introduced by Qt's imported targets.
string(REPLACE "<LINK_LIBRARIES>" "-Wl,--start-group <LINK_LIBRARIES> -Wl,--end-group"
       CMAKE_CXX_LINK_EXECUTABLE "${CMAKE_CXX_LINK_EXECUTABLE}")
qt6_add_executable(clarke_reader $<TARGET_OBJECTS:clarke_ui> ${CLARKE_OBJECTS})
set_target_properties(clarke_reader PROPERTIES SUFFIX ".elf" LINKER_LANGUAGE CXX)
target_link_options(clarke_reader PRIVATE "-Wl,--no-keep-memory,--reduce-memory-overheads,--warn-once,--trace")
target_link_libraries(clarke_reader PRIVATE ${CLARKE_ARCHIVES} Qt6::Widgets)
include("${XOS_SOURCE_ROOT}/src/ports/qt6/glibc/xos_qpa.cmake")
xos_link_qpa(clarke_reader "${CLARKE_FONT}")
add_custom_target(clarke_compile DEPENDS clarke_ui clarke_reader_xos_qpa)
