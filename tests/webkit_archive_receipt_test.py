#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise archive receipt checks with tiny CMake targets, without certifying WebCore."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'src/ports/webkit/page'))
import record_archive as record


class archive_receipt_tests(unittest.TestCase):
    def setUp(self):
        temporary = TemporaryDirectory(prefix='archive_test_')
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name).resolve()
        self.source = self.work / 'source'
        self.build = self.work / 'build'
        self.files = self.source / 'Source/example'
        self.files.mkdir(parents=True)
        self.env = dict(os.environ, LC_ALL='C')
        self.ninja = shutil.which('ninja')
        self.ar = shutil.which('x86_64-elf-ar')
        self.nm = shutil.which('x86_64-elf-nm')
        self.cxx = shutil.which('x86_64-elf-g++')
        self.assertTrue(self.ninja and self.ar and self.cxx, 'Ninja and x86_64-elf GNU tools required')
        self.inputs = record.link.input_set()
        self.receipt = {}

    def configure(self):
        # These fixtures use no runtime headers or libraries. Exercise the port's
        # real cxx wrapper without borrowing a configured WebKit tree or SDK.
        driver = self.work / 'cxx'
        driver.symlink_to(record.link.webkit / 'icu/xos-compiler')
        includes = self.work / 'includes.txt'
        includes.write_text('')
        self.env.update(XOS_ICU_SDK=str(self.work), XOS_ICU_CXX=self.cxx,
                        XOS_ICU_CXX_INCLUDES=str(includes))
        (self.files / 'unit.cpp').write_text('int number() { return 42; }\n')
        (self.files / 'other.cpp').write_text('int other() { return 23; }\n')
        (self.source / 'CMakeLists.txt').write_text('''
cmake_minimum_required(VERSION 3.20)
project(miniature LANGUAGES CXX)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
file(WRITE "${CMAKE_BINARY_DIR}/UnifiedSource.cpp" "#include <unit.cpp>\\n")
add_library(miniature STATIC "${CMAKE_BINARY_DIR}/UnifiedSource.cpp" Source/example/other.cpp)
target_include_directories(miniature PRIVATE Source/example)
''')
        subprocess.run(['cmake', '-S', self.source, '-B', self.build, '-G', 'Ninja', '-DCMAKE_SYSTEM_NAME=Generic',
                        '-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY', '-DCMAKE_CXX_COMPILER=' + str(driver),
                        '-DCMAKE_AR=' + self.ar, '-DCMAKE_RANLIB=' + shutil.which('x86_64-elf-ranlib'),
                        '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON'], check=True, env=self.env, stdout=subprocess.DEVNULL)

    def build_target(self, incremental):
        record.build_archives(self.ninja, self.build, self.env, self.work, self.receipt,
                              ['miniature'], incremental, 1)

    def test_real_ninja_graph_and_compiler_dependencies(self):
        self.configure()
        with self.assertRaisesRegex(ValueError, 'Unbuilt'):
            self.build_target(False)
        self.assertFalse((self.build / 'lib/libminiature.a').exists())
        self.build_target(True)
        self.assertEqual(self.receipt['ninja_dry_run'], 'no work to do')
        self.assertEqual(self.receipt['archive_build_exit'], 0)
        objects = record.archive_objects(self.ninja, self.build, self.env, 'libminiature.a')
        self.assertEqual(len(objects), 2)
        paths = [self.build / obj for obj in objects]
        info = record.verify_members(self.build / 'lib/libminiature.a', self.ar, paths, self.inputs)
        self.assertEqual(info['members'], 2)
        with self.assertRaisesRegex(ValueError, 'member bytes'):
            record.verify_members(self.build / 'lib/libminiature.a', self.ar, paths[::-1], self.inputs)
        owners = dict.fromkeys(objects, 'libminiature.a')
        with self.assertRaisesRegex(ValueError, 'Missing compiled source witnesses'):
            record.compiler_witnesses(self.ninja, self.nm, self.build, self.source, owners, self.inputs, self.env)
        with patch.object(record, 'witnesses', {'libminiature.a': ('example/unit.cpp', 'example/other.cpp')}), \
             patch.object(record, 'generated_witnesses', ()), \
             patch.object(record, 'symbol_prefixes', {'example/unit.cpp': 'number('}):
            evidence = record.compiler_witnesses(self.ninja, self.nm, self.build, self.source,
                                                 owners, self.inputs, self.env)
            self.assertEqual(evidence['example/unit.cpp']['source_sha256'], record.link.sha(self.files / 'unit.cpp'))
            self.assertEqual(evidence['example/unit.cpp']['defined_symbol_prefix'], 'number(')
            self.assertEqual(len(evidence), 2)
        with self.assertRaisesRegex(ValueError, 'lacks a definition'):
            record.check_symbol(self.nm, paths[0], 'unknown_function(', self.env)
        self.build_target(False)
        self.inputs.recheck()

    def test_thin_archive_is_tied_to_exact_objects(self):
        self.configure()
        self.build_target(True)
        objects = record.archive_objects(self.ninja, self.build, self.env, 'libminiature.a')
        paths = [self.build / obj for obj in objects]
        archive = self.work / 'libthin.a'
        subprocess.run([self.ar, 'crsT', archive, *paths], check=True)
        info = record.verify_members(archive, self.ar, paths, self.inputs)
        self.assertEqual(info['thin_members_sha256'], info['ninja_objects_sha256'])
        with self.assertRaisesRegex(ValueError, 'member count'):
            record.verify_members(archive, self.ar, paths[:1], self.inputs)
        with self.assertRaisesRegex(ValueError, 'member bytes'):
            record.verify_members(archive, self.ar, paths[::-1], self.inputs)

    def test_real_failed_build_keeps_exit_code(self):
        self.configure()
        (self.files / 'unit.cpp').write_text('#error deliberate compile rejection\n')
        with self.assertRaisesRegex(RuntimeError, 'archive_build.log'):
            self.build_target(True)
        self.assertNotEqual(self.receipt['archive_build_exit'], 0)
        self.assertNotIn('ninja_dry_run', self.receipt)

    def test_ninja_always_dirty_rejected(self):
        self.build.mkdir()
        (self.build / 'build.ninja').write_text('rule mark\n  command = echo pending\nbuild miniature: mark\n')
        with self.assertRaisesRegex(ValueError, 'pending Ninja work'):
            self.build_target(True)
        self.assertEqual(self.receipt['archive_build_exit'], 0)

    def test_config_and_effective_probe_reject_enabled_jit(self):
        self.build.mkdir()
        cache = {'CMAKE_GENERATOR': 'Ninja', 'PORT': 'JSCOnly', 'CMAKE_HOME_DIRECTORY': self.source,
                 'CMAKE_SYSROOT': self.work, 'ENABLE_STATIC_JSC': 'ON', 'XOS_WEBCORE_SOFTWARE': 'ON',
                 'USE_SKIA': 'ON', 'USE_SKIA_ENCODERS': 'OFF', 'ENABLE_JIT': 'OFF',
                 'ENABLE_WEBASSEMBLY': 'OFF', 'ENABLE_WEBGL': 'OFF', 'ENABLE_WEBGPU': 'OFF',
                 'CMAKE_CXX_COMPILER': self.cxx}
        cmake = self.build / 'CMakeCache.txt'
        cmake.write_text(''.join(f'{key}:STRING={value}\n' for key, value in cache.items()))
        record.read_configuration(self.build, self.source, self.work)
        cmake.write_text(cmake.read_text().replace('ENABLE_WEBGPU:STRING=OFF', 'ENABLE_WEBGPU:STRING=ON'))
        with self.assertRaisesRegex(ValueError, 'WEBGPU'):
            record.read_configuration(self.build, self.source, self.work)
        header = self.source / 'Source/WebCore/config.h'
        header.parent.mkdir()
        header.write_text('#define OS(x) 1\n#define CPU(x) 1\n#define USE(x) use_ ## x\n'
                          '#define use_SKIA 1\n#define use_HARFBUZZ 1\n#define ENABLE(x) 0\n')
        unit = self.build / 'example.cpp'
        unit.write_text('int example;\n')
        obj = 'Source/WebCore/CMakeFiles/WebCore.dir/example.cpp.obj'
        commands = [{'arguments': [self.cxx, '-o', obj, '-c', str(unit)], 'file': str(unit),
                     'output': str(self.build / obj), 'directory': str(self.build)}]
        args = (self.build, self.source, commands, {obj: 'libexample.a'}, cache,
                self.work, self.env, self.inputs, self.receipt)
        record.verify_compilers(*args)
        self.assertEqual(self.receipt['generated_unit_count'], 1)
        cache['USE_SKIA_ENCODERS'] = 'ON'
        with self.assertRaisesRegex(RuntimeError, 'CPU Skia'):
            record.verify_compilers(*args)
        header.write_text(header.read_text() + '#define use_SKIA_ENCODERS 1\n')
        record.verify_compilers(*args)
        header.write_text(header.read_text().replace('#define ENABLE(x) 0', '#define ENABLE(x) enable_ ## x\n'
                                                                           '#define enable_JIT 1'))
        with self.assertRaisesRegex(RuntimeError, 'Unexpected engine feature'):
            record.verify_compilers(*args)

    def test_configuration_binds_exact_dependency_set_and_graph(self):
        path = self.work / 'configure.json'
        common = dict.fromkeys(('sdk_profile_sha256', 'sdk_manifest_sha256',
                                'prepared_source_manifest_sha256', 'source_archive_sha256'), 'input')
        graph = {**record.link.graph_files, 'cmakeconfig.h': 'cmake_config_header_sha256'}
        for active in (False, True):
            libraries = dict.fromkeys(record.link.target_dependencies(active), {'sha256': 'example'})
            config = {**common, 'status': 'software_webcore_configured', 'skia_encoders': active,
                      'configure': {'exit': 0}, 'software_lock_sha256': 'locked', 'libraries': libraries,
                      'builder_sha256': record.link.sha(record.link.page / 'configure_software.py'),
                      'graph': dict.fromkeys(graph, 'source')}
            archive = {**common, 'configuration': {'skia_encoders': active},
                       'software_source_lock_sha256': 'locked', **dict.fromkeys(graph.values(), 'source')}

            def check():
                path.write_text(json.dumps(config))
                record.bind_configured_libraries(path, record.link.input_set(), archive)

            check()
            self.assertEqual(archive['libraries'], libraries)
            config['skia_encoders'] = not active
            with self.assertRaisesRegex(ValueError, 'Configured libraries'):
                check()
            config['skia_encoders'] = active
            config['graph']['cmakeconfig.h'] = 'changed'
            with self.assertRaisesRegex(ValueError, 'cmakeconfig.h'):
                check()
            config['graph']['cmakeconfig.h'] = 'source'
            del libraries['libwebpmux.a' if active else 'libwebp.a']
            with self.assertRaisesRegex(ValueError, 'Configured libraries'):
                check()

    def test_missing_source_cannot_publish_archive_success(self):
        output = self.work / 'output'
        result = subprocess.run([sys.executable, '-B', record.link.page / 'record_archive.py',
                                 '--prepared', self.source, '--build', self.build,
                                 '--sdk-kit', self.work / 'kit', '--output', output],
                                capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        receipt = json.loads((output / 'archive.json').read_bytes())
        self.assertEqual(receipt['status'], 'preflight_failed')
        self.assertEqual(receipt['local_page_guest'], 'not_run')
        self.assertNotIn('archives', receipt)


if __name__ == '__main__':
    unittest.main()
