#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the real reader widget against a controlled page adapter."""
import os
import shutil
from pathlib import Path
import subprocess
import tempfile
import unittest


class load_lifecycle(unittest.TestCase):
    @unittest.skipUnless(shutil.which("cmake"), "requires CMake")
    def test_widget(self):
        root = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            (work / 'xos').mkdir()
            (work / 'xos/thread.h').write_text('inline long xos_thread_configure(unsigned) { return 0; }')
            (work / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.21)
project(reader_lifecycle LANGUAGES CXX)
find_package(Qt6 COMPONENTS Widgets QUIET)
if(Qt6_FOUND)
    add_executable(reader_test "${XOS_ROOT}/tests/fixtures/webkit/qt_load_lifecycle.cpp")
    add_executable(navigation_test "${XOS_ROOT}/tests/fixtures/webkit/qt_navigation.cpp")
    target_include_directories(navigation_test PRIVATE "${XOS_ROOT}/src/ports/webkit/page/qt_viewport" "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(navigation_test PRIVATE Qt6::Widgets)
    target_compile_features(navigation_test PRIVATE cxx_std_17)
    target_include_directories(reader_test PRIVATE "${XOS_ROOT}/src/ports/webkit/page/qt_viewport")
    target_link_libraries(reader_test PRIVATE Qt6::Widgets)
    target_compile_features(reader_test PRIVATE cxx_std_17)
endif()
''')
            subprocess.run(['cmake', '-S', tmp, '-B', tmp, '-DCMAKE_BUILD_TYPE=Debug',
                            f'-DXOS_ROOT={root}'], check=True)
            subprocess.run(['cmake', '--build', tmp], check=True)
            exe = work / 'reader_test'
            if not exe.exists():
                self.skipTest('requires Qt 6 Widgets')
            subprocess.run([work / 'navigation_test'], env={**os.environ, 'QT_QPA_PLATFORM': 'offscreen'},
                           check=True, timeout=20)
            for mode in ('normal', 'cancel', 'late_frame', 'late_failure', 'fail'):
                with self.subTest(mode=mode):
                    subprocess.run([exe, mode], env={**os.environ, 'QT_QPA_PLATFORM': 'offscreen'},
                                   check=True, timeout=10)


if __name__ == '__main__':
    unittest.main()
