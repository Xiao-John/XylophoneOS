# SPDX-License-Identifier: LicenseRef-MITNC-1.0
# Each independently linked application gets its own Qt resource objects and QPA.
qt6_add_executable(${mu1_app} "${mu1_source}")
set_target_properties(${mu1_app} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
qt6_add_resources(${mu1_app} xos_aurora PREFIX /xos BASE "${aurora}/assets"
    FILES "${aurora}/assets/aurora.bmp")
target_link_libraries(${mu1_app} PRIVATE mobius_aurora)
xos_link_qpa(${mu1_app} "${XOS_MOBIUS_FONT}")
if(XOS_RESIDENT_SHELL)
    target_compile_definitions(${mu1_app}_xos_qpa PRIVATE XOS_QPA_WINDOW_CONTROL)
    target_compile_definitions(${mu1_app} PRIVATE XOS_RESIDENT_APP)
    if(XOS_SESSION_CLIPBOARD)
        target_compile_definitions(${mu1_app}_xos_qpa PRIVATE XOS_QPA_TEXT_CLIPBOARD)
    endif()
endif()

if(mu1_app STREQUAL "notes")
    set(file_sources "${user_source}/sdk/file_client.cpp" "${user_source}/sdk/text.cpp")
    set_source_files_properties(${file_sources} PROPERTIES COMPILE_OPTIONS "-ffreestanding;-fno-exceptions;-fno-rtti")
    target_sources(notes PRIVATE ${file_sources})
    target_link_options(notes PRIVATE "LINKER:--require-defined=xos_file_session_exchange")
endif()
