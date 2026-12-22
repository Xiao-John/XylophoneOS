#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Small host tests for the XOS WebCore CMake setup and target receipt checks."""

from argparse import Namespace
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
import configure_software as setup
from webkit_skia_encoders_test import archive_bytes, disabled


class software_configure_tests(unittest.TestCase):
    def setUp(self):
        temporary = TemporaryDirectory(prefix='software_test_')
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name).resolve()
        self.args = Namespace(**{key.replace('-', '_'): self.work / key for key in setup.arguments}, thin=True, optimize_size=False)
        self.args.openssl_prefix /= 'prefix/usr'
        self.args.sqlite_prefix /= 'prefix'
        self.source = self.work / 'miniature'
        self.source.mkdir()
        self.drivers = self.args.build / 'xos'
        self.drivers.mkdir(parents=True)
        self.sdk = self.args.sdk_kit / 'sdk/sysroot'
        (self.sdk / 'usr/lib').mkdir(parents=True)
        self.inputs = setup.link.input_set()
        self.record = {'source_archive_sha256': 'example'}
        self.tools = {}
        for name in ('gcc', 'g++', 'ar', 'ranlib', 'as', 'ld', 'cmake', 'ninja'):
            executable = shutil.which(name if name in ('cmake', 'ninja') else 'x86_64-elf-' + name)
            self.assertIsNotNone(executable, 'CMake, Ninja and x86_64-elf GNU tools required')
            self.tools[name] = Path(executable).resolve()

    def test_compiler_environment_for_repeated_configuration(self):
        # Use a freestanding project with no SDK runtime or WebKit sources.
        unifdef = self.source / 'Source/ThirdParty/unifdef/unifdef.c'
        unifdef.parent.mkdir(parents=True)
        unifdef.write_text('int main(void) { return 0; }\n')
        setup.host_unifdef(self.source, self.drivers, self.record)
        subprocess.run([self.drivers / 'unifdef'], check=True)
        (self.source / 'a.cpp').write_text('#ifndef __XOS__\n#error wrong_target\n#endif\nint f() { return 5; }\n')
        (self.source / 'a.c').write_text('int g(void) { return 6; }\n')
        (self.source / 'CMakeLists.txt').write_text('''
cmake_minimum_required(VERSION 3.20)
project(miniature LANGUAGES C CXX)
if(NOT CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_NAME STREQUAL "XOS" OR ENABLE_VIDEO OR ENABLE_WEB_AUDIO)
    message(FATAL_ERROR "Unexpected cross configuration")
endif()
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
if(USE_THIN_ARCHIVES)
    set(CMAKE_CXX_ARCHIVE_CREATE "<CMAKE_AR> crT <TARGET> <LINK_FLAGS> <OBJECTS>")
endif()
file(WRITE "${CMAKE_BINARY_DIR}/cmakeconfig.h" "")
get_cmake_property(names CACHE_VARIABLES)
foreach(name IN LISTS names)
    if(name MATCHES "^(USE_|ENABLE_)")
        set(value 0)
        if(${name})
            set(value 1)
        endif()
        file(APPEND "${CMAKE_BINARY_DIR}/cmakeconfig.h" "#define ${name} ${value}\\n")
    endif()
endforeach()
foreach(name IN ITEMS WebCore PAL JavaScriptCore WTF bmalloc)
    add_library(${name} STATIC a.cpp a.c)
endforeach()
''')
        env, shell = setup.compiler_environment(self.sdk, self.drivers, self.tools, ['usr/include/c++'])
        script = self.drivers / 'environment.sh'
        script.write_text(shell)
        for thin in (True, False):
            self.args.thin = thin
            self.args.optimize_size = thin
            paths = {'WebP_MUX_LIBRARY': self.source / 'a.c'} if thin else {}
            options = setup.cmake_options(self.args, self.tools, paths, [])
            self.assertEqual(options['USE_SKIA_ENCODERS'], 'ON' if thin else 'OFF')
            for external in ('ENABLE_XSLT', 'USE_LCMS', 'USE_WOFF2'):
                self.assertEqual(options[external], 'OFF')
            setup.configure_graph(self.args, self.source, self.tools, env, options, self.record)
            flags = self.record['cxx_flags_release'].split()
            self.assertEqual(flags[0], '-Os' if thin else '-O0')
            self.assertEqual('-DRELEASE_WITHOUT_OPTIMIZATIONS' in flags, not thin)
            self.assertEqual(self.record['ninja_objects'], dict.fromkeys(setup.link.engine_names, 2))
            subprocess.run(['sh', '-c', '. "$1"; "$2" -j1 WebCore', 'test', script, self.tools['ninja']],
                           cwd=self.args.build, env=dict(os.environ, CPATH='/host'), check=True, capture_output=True)
            path = self.args.build / 'lib/libWebCore.a'
            self.assertEqual(path.read_bytes()[:8], b'!<thin>\n' if thin else b'!<arch>\n')
            self.assertEqual(setup.link.archive_info(path, self.tools['ar'], setup.link.input_set())['members'], 2)
        project = self.source / 'CMakeLists.txt'
        project.write_text(project.read_text().replace('get_cmake_property(', 'set(ENABLE_VIDEO TRUE)\nget_cmake_property('))
        with self.assertRaisesRegex(ValueError, 'generated WebKit setting: ENABLE_VIDEO'):
            setup.configure_graph(self.args, self.source, self.tools, env, options, self.record)

    def test_sourced_environment_matches_compiler_settings(self):
        drivers = self.work / "dir' with spaces"
        drivers.mkdir()
        with patch.dict(os.environ, CPATH='/host/include', PKG_CONFIG_PATH='/host/pkg', CMAKE_PREFIX_PATH='/host'):
            env, shell = setup.compiler_environment(self.sdk, drivers, self.tools, [])
            script = drivers / 'environment.sh'
            script.write_text(shell)
            dump = 'import json,os; print(json.dumps(dict(os.environ)))'
            result = subprocess.check_output(['sh', '-c', '. "$1"; "$2" -c "$3"', 'test', script, sys.executable, dump])
            sourced = json.loads(result)
        for name in ('CPATH', 'PKG_CONFIG_PATH', 'CMAKE_PREFIX_PATH'):
            self.assertNotIn(name, sourced)
        for name in ('XOS_ICU_CC', 'XOS_ICU_CXX', 'XOS_ICU_SDK', 'COMPILER_PATH', 'PATH', 'PKG_CONFIG_LIBDIR'):
            self.assertEqual(sourced[name], env[name])
        (drivers / 'pkgconfig/host.pc').touch()
        with self.assertRaisesRegex(ValueError, 'pkg-config'):
            setup.compiler_environment(self.sdk, drivers, self.tools, [])

    def test_prepared_source_rejects_stale_lock(self):
        self.args.prepared.mkdir()
        (self.args.prepared / 'manifest.json').write_text(json.dumps({'software_lock_sha256': '0' * 64}))
        with self.assertRaisesRegex(ValueError, 'digest mismatch'):
            setup.prepared_source(self.args.prepared, self.inputs, self.record)

    def test_missing_inputs_cannot_publish_a_configured_graph(self):
        command = [sys.executable, '-B', setup.__file__]
        for name in setup.arguments:
            command.extend(['--' + name, getattr(self.args, name.replace('-', '_'))])
        run = subprocess.run(command, capture_output=True)
        self.assertEqual(run.returncode, 1)
        receipt = json.loads((self.drivers / 'configure.json').read_bytes())
        self.assertEqual(receipt['status'], 'preflight_failed')
        self.assertNotIn('configure', receipt)
        self.assertFalse((self.drivers / 'environment.sh').exists())
        self.assertFalse((self.drivers / 'dependencies.txt').exists())

    def receipt_fixture(self):
        args = self.args
        icu = {'manifest_sha256': 'icu', 'sdk_manifest_sha256': 'kit', 'sdk_profile_sha256': 'profile',
               'profile_binding': {'sdk_tree_sha256': 'tree'}, 'artifacts': {}}
        libc = self.sdk / 'usr/lib/libc.a'
        libc.write_bytes(b'libc')
        checksum = setup.link.sha(libc)

        def target(path, status, **fields):
            path.mkdir(parents=True)
            openssl = path == args.openssl_prefix.parents[1]
            manifest = path / ('report.json' if openssl else 'manifest.json')
            data = {'status': status, 'sdk_manifest_sha256': 'kit', 'sdk_profile_sha256': 'profile',
                    'profile_binding': icu['profile_binding'], 'icu_target': icu, 'artifacts': {},
                    'files': {}, 'installed': {}, **fields}
            manifest.write_text(json.dumps(data))
            return setup.link.sha(manifest)

        fonts = target(args.font_target, 'target_font_stack_linked')
        xml = target(args.xml_target, 'target_libxml2_linked')
        config = target(args.fontconfig_target, 'target_fontconfig_linked', sdk_libc_sha256=checksum,
                        font_target_manifest_sha256=fonts, xml_target_manifest_sha256=xml)
        library = args.raster_target / 'cmake/libskia_raster.a'
        members = archive_bytes([source + '.obj' for source in disabled])
        raster = target(args.raster_target, 'target_skia_raster_linked', freetype_target_manifest_sha256=fonts,
                        source_archives={'webkit': 'example'}, skia_source_count=len(disabled),
                        artifacts={'cmake/libskia_raster.a': setup.sha256(members).hexdigest()})
        library.parent.mkdir()
        library.write_bytes(members)
        target(args.font_backend, 'target_skia_fontconfig_linked', font_target_manifest_sha256=fonts,
               xml_target_manifest_sha256=xml, fontconfig_target_manifest_sha256=config,
               raster_target_manifest_sha256=raster, libc_sha256=checksum,
               c_sdk_manifest_sha256='kit', raster_cxx_sdk_manifest_sha256='kit')
        target(args.webp_target, 'static_webp_installed')
        target(args.sqlite_prefix.parent, 'target_sqlite_linked')
        target(args.openssl_prefix.parents[1], 'static_sdk_and_probe_linked')
        return icu

    def test_rejects_mixed_target_builds(self):
        args = self.args
        icu = self.receipt_fixture()
        receipts = setup.target_receipts(args, icu, self.inputs, self.record)
        self.assertEqual(len(receipts), 9)
        for path, key in ((args.font_target / 'manifest.json', 'icu_target'),
                          (args.fontconfig_target / 'manifest.json', 'font_target_manifest_sha256'),
                          (args.webp_target / 'manifest.json', 'sdk_profile_sha256'),
                          (args.font_backend / 'manifest.json', 'raster_target_manifest_sha256'),
                          (args.raster_target / 'manifest.json', 'source_archives'),
                          (args.sqlite_prefix.parent / 'manifest.json', 'sdk_manifest_sha256'),
                          (args.openssl_prefix.parents[1] / 'report.json', 'sdk_profile_sha256')):
            with self.subTest(path=path):
                original = path.read_bytes()
                changed = json.loads(original)
                changed[key] = {'webkit': 'different'} if key == 'source_archives' else 'different'
                path.write_text(json.dumps(changed))
                with self.assertRaises(ValueError):
                    setup.target_receipts(args, icu, setup.link.input_set(), self.record)
                path.write_bytes(original)

    def test_all_link_dependencies_and_header_rechecks(self):
        args = self.args
        receipts = setup.target_receipts(args, self.receipt_fixture(), self.inputs, self.record)
        obj = self.work / 'unit.o'
        archive = self.work / 'unit.a'
        with (self.work / 'unit.c').open('w') as stream:
            stream.write('int unit(void) { return 1; }\n')
        subprocess.run([self.tools['gcc'], '-c', self.work / 'unit.c', '-o', obj], check=True)
        subprocess.run([self.tools['ar'], 'rcs', archive, obj], check=True)

        def install(path, files):
            for name in files.split():
                target = path / name
                target.parent.mkdir(parents=True, exist_ok=True)
                if name.endswith('.a'):
                    shutil.copyfile(archive, target)
                else:
                    target.write_text('// miniature\n')
                for directory in receipts:
                    if target.is_relative_to(directory):
                        receipts[directory][target.relative_to(directory).as_posix()] = setup.link.sha(target)

        install(args.font_target / 'prefix', 'lib/libfreetype.a lib/libharfbuzz.a lib/libharfbuzz-icu.a '
                'include/freetype2/ft2build.h include/freetype2/freetype/freetype.h '
                'include/harfbuzz/hb.h include/harfbuzz/hb-icu.h')
        install(args.xml_target / 'prefix', 'lib/libxml2.a include/libxml2/libxml/parser.h')
        install(args.fontconfig_target / 'prefix', 'lib/libfontconfig.a include/fontconfig/fontconfig.h')
        install(args.icu_target / 'install', 'lib/libicudata.a lib/libicuuc.a lib/libicui18n.a include/unicode/uvernum.h')
        install(args.webp_target / 'prefix', 'lib/libwebp.a lib/libwebpdemux.a lib/libsharpyuv.a '
                'include/webp/decode.h include/webp/demux.h')
        install(args.openssl_prefix, 'lib/libcrypto.a include/openssl/crypto.h include/openssl/opensslv.h include/openssl/evp.h')
        install(args.sqlite_prefix, 'lib/libsqlite3.a include/sqlite3.h')
        install(args.raster_target, 'cmake/libskia_raster.a zlib/lib/libz.a zlib/include/zlib.h zlib/include/zconf.h '
                'codecs/png/lib/libpng.a codecs/png/include/png.h codecs/png/include/pngconf.h codecs/png/include/pnglibconf.h '
                'codecs/jpeg/lib/libjpeg.a codecs/jpeg/include/jpeglib.h codecs/jpeg/include/jconfig.h '
                'codecs/jpeg/include/jerror.h codecs/jpeg/include/jmorecfg.h')
        install(args.font_backend, 'libskia_fontconfig.a')
        install(args.native_include / 'xos', 'sdk.hpp thread_abi.hpp process_abi.hpp vm_abi.hpp ipc_v1.hpp '
                'net_transport.hpp thread_core.hpp pipe_capacity.h resource_capacity.h resource_limits.h resource_profile.h')

        def paths():
            return setup.dependency_paths(args, self.source, receipts, setup.link.input_set(), self.record, self.tools['ar'])

        options, prefixes, archives = paths()
        self.assertEqual({path.name for path in archives}, setup.link.dependencies)
        self.assertIn(args.openssl_prefix, prefixes)
        self.assertEqual(options['SQLite3_LIBRARY'], args.sqlite_prefix / 'lib/libsqlite3.a')
        self.record['skia_encoders'] = True
        with self.assertRaisesRegex(FileNotFoundError, 'mux.h'):
            paths()
        install(args.webp_target / 'prefix', 'lib/libwebpmux.a include/webp/mux.h')
        options, _, archives = paths()
        self.assertEqual({path.name for path in archives}, setup.link.dependencies | {'libwebpmux.a'})
        self.assertEqual(options['WebP_MUX_LIBRARY'], args.webp_target / 'prefix/lib/libwebpmux.a')
        c_header = args.native_include / 'xos/pipe_capacity.h'
        self.assertEqual(self.record['native_headers'][c_header.name], setup.link.sha(c_header))
        c_header.unlink()
        with self.assertRaisesRegex(FileNotFoundError, 'pipe_capacity.h'):
            paths()
        c_header.write_text('// restored\n')
        injected = args.xml_target / 'prefix/include/foreign.h'
        injected.touch()
        with self.assertRaisesRegex(ValueError, 'Installed headers'):
            paths()
        injected.unlink()
        options['XOS_SKIA_RASTER_ARCHIVE'].write_bytes(b'modified')
        with self.assertRaisesRegex(ValueError, 'recorded digest'):
            paths()


if __name__ == '__main__':
    unittest.main()
