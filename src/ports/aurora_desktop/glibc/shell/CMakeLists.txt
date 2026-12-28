# SPDX-License-Identifier: LicenseRef-MITNC-1.0
# Keep the shell's RCC and QPA targets separate from the resident MU1 desktop.
set(shell_source "${aurora}/shell")
set(shell_files "${aurora}/desktop_shell.cpp" "${CMAKE_BINARY_DIR}/shell_assets/shell.qrc")
foreach(component IN ITEMS background docker applicationbrowser application_manager filewindow
                           fileworkspace contextmenu settingwindow windowedge status)
    list(APPEND shell_files "${shell_source}/${component}.cpp" "${shell_source}/${component}.h")
endforeach()
set(file_sources "${user_source}/sdk/file_client.cpp" "${user_source}/sdk/text.cpp")
set_source_files_properties(${file_sources} PROPERTIES COMPILE_OPTIONS "-ffreestanding;-fno-exceptions;-fno-rtti")
set(shell_target mobius_shell)
if(XOS_RESIDENT_SHELL)
    set(shell_target mobius)
    list(APPEND shell_files "${shell_source}/resident_session.cpp")
endif()
qt6_add_executable(${shell_target} ${shell_files} ${file_sources})
# RCC v1 stores the same zlib payloads without per-render modification times.
set_target_properties(${shell_target} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    AUTOMOC ON AUTORCC ON AUTORCC_OPTIONS "--compress-algo;zlib;--format-version;1")
target_link_libraries(${shell_target} PRIVATE Qt6::Widgets)
target_link_options(${shell_target} PRIVATE "LINKER:--require-defined=xos_file_session_exchange")
xos_link_qpa(${shell_target} "${XOS_MOBIUS_FONT}")
target_compile_definitions(${shell_target}_xos_qpa PRIVATE XOS_QPA_QUIET_FRAMES)
if(XOS_RESIDENT_SHELL)
    target_compile_definitions(mobius PRIVATE XOS_RESIDENT_SHELL)
    target_compile_definitions(mobius_xos_qpa PRIVATE XOS_QPA_WINDOW_CONTROL XOS_RESIDENT_SHELL)
    if(XOS_SESSION_APPEARANCE)
        target_compile_definitions(mobius PRIVATE XOS_SESSION_APPEARANCE)
        target_compile_definitions(mobius_xos_qpa PRIVATE XOS_SESSION_APPEARANCE)
    endif()
endif()
