#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the resident notification tests against a host Qt 6 Widgets install."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PROJECT = r"""
cmake_minimum_required(VERSION 3.21)
project(mobius_notifications_host LANGUAGES CXX)
find_package(Qt6 REQUIRED COMPONENTS Widgets Test)
set(CMAKE_CXX_STANDARD 17)
add_compile_options(-idirafter "${root}/src/user/include")
include_directories("${root}/src/shared/include")
add_library(resident OBJECT "${root}/src/ports/qt6/aurora/shell/resident_session.cpp")
target_link_libraries(resident PRIVATE Qt6::Widgets)
target_compile_options(resident PRIVATE -Wall -Wextra -Werror)
target_compile_definitions(resident PRIVATE XOS_RESIDENT_SHELL)
foreach(mode IN ITEMS ordinary sanitized)
    add_executable(${mode} "${root}/tests/mobius_notifications_host.cpp")
    target_link_libraries(${mode} PRIVATE Qt6::Widgets Qt6::Test)
    target_compile_options(${mode} PRIVATE -Wall -Wextra -Werror)
endforeach()
target_compile_options(sanitized PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all)
target_link_options(sanitized PRIVATE -fsanitize=address,undefined)
if(with_session)
    set(shell "${root}/src/ports/qt6/aurora/shell")
    set(sources "")
    foreach(unit IN ITEMS background docker applicationbrowser application_manager filewindow
                          fileworkspace contextmenu settingwindow windowedge status)
        list(APPEND sources "${shell}/${unit}.cpp")
    endforeach()
    add_library(desktop STATIC ${sources})
    set_target_properties(desktop PROPERTIES AUTOMOC ON)
    target_compile_definitions(desktop PRIVATE XOS_RESIDENT_SHELL)
    target_link_libraries(desktop PUBLIC Qt6::Widgets)
    add_executable(session "${root}/tests/mobius_notifications_session.cpp" $<TARGET_OBJECTS:resident>)
    target_compile_options(session PRIVATE -Wall -Wextra -Werror)
    target_link_libraries(session PRIVATE desktop Qt6::Test)
endif()
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--with-session", action="store_true", help="also run the full host desktop with mock IPC")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="mobius_notifications_") as tmp:
        source = Path(tmp)
        build = source / "build"
        (source / "CMakeLists.txt").write_text(PROJECT)
        subprocess.run(["cmake", "-S", source, "-B", build, f"-Droot={ROOT}",
                        "-Dwith_session=" + ("ON" if args.with_session else "OFF")], check=True)
        subprocess.run(["cmake", "--build", build, "--parallel", "1"], check=True)
        env = dict(os.environ, HOME=str(source), QT_QPA_PLATFORM="offscreen", ASAN_OPTIONS="detect_leaks=0:halt_on_error=1",
                   UBSAN_OPTIONS="halt_on_error=1")
        for mode in (["ordinary", "sanitized"] + (["session"] if args.with_session else [])):
            subprocess.run([build / mode], cwd=source, env=env, check=True)


if __name__ == "__main__":
    main()
