# SPDX-License-Identifier: LicenseRef-MITNC-1.0
# The caller verifies and copies the prepared tree before CMake configuration.
function(mobius_link_pinyin target consumer inputs)
    set(port "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    if(NOT TARGET mobius_pinyin)
        set(runtime dictlist dicttrie lpicache matrixsearch mystdlib ngram
            searchutility spellingtrie splparser utf16char)
        list(TRANSFORM runtime PREPEND "${inputs}/share/")
        list(TRANSFORM runtime APPEND ".cpp")
        add_library(mobius_pinyin STATIC ${runtime} "${port}/pinyin_context.cpp")
        target_compile_features(mobius_pinyin PUBLIC cxx_std_17)
        target_include_directories(mobius_pinyin PUBLIC "${port}" PRIVATE "${inputs}/include")
        target_link_libraries(mobius_pinyin PUBLIC Qt6::GuiPrivate Qt6::Widgets)
        set_property(TARGET mobius_pinyin PROPERTY MOBIUS_INPUT_PATH "${inputs}")
    endif()
    get_target_property(bound mobius_pinyin MOBIUS_INPUT_PATH)
    if(NOT bound STREQUAL inputs)
        message(FATAL_ERROR "Use one verified PinyinIME build per desktop")
    endif()
    target_link_libraries(${consumer} PRIVATE mobius_pinyin)
    qt6_add_resources(${target} ${target}_pinyin BIG_RESOURCES PREFIX /xos
        BASE "${inputs}/data"
        FILES "${inputs}/data/mobius_hans.ttf" "${inputs}/data/dict_pinyin.dat"
        OPTIONS --compress-algo zlib --compress 9 --threshold 0)
    qt6_add_resources(${target} ${target}_pinyin_notices PREFIX /xos/notices
        BASE "${inputs}/licenses"
        FILES "${inputs}/licenses/noto_sans_sc_ofl.txt" "${inputs}/licenses/pinyinime_notice.txt")
endfunction()

function(xos_link_pinyin target inputs)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "XOS" OR NOT XOS_GLIBC_SDK OR NOT TARGET ${target}_xos_qpa)
        message(FATAL_ERROR "Enable PinyinIME after linking the XOS glibc Widgets QPA")
    endif()
    mobius_link_pinyin(${target} ${target}_xos_qpa "${inputs}")
    target_compile_definitions(${target}_xos_qpa PRIVATE XOS_QPA_PINYIN)
endfunction()
