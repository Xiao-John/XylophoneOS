#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check the fixed component selection and exercise GNU ELF compilation with tiny inputs."""

from argparse import Namespace
import json
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'src/ports/webkit/page'))
import link_component as component
import link_local_page as link
import webkit_local_page_guest as page_guest


class component_link_tests(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory(prefix='component test ')
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name).resolve()
        self.args = Namespace(build=self.work / 'build', prepared=self.work / 'prepared', sdk_kit=self.work / 'kit',
                              output=self.work / 'output', archive_receipt=link.default_receipt)
        self.drivers = self.args.build / 'xos'
        self.drivers.mkdir(parents=True)
        self.sdk = self.args.sdk_kit / 'sdk/sysroot'
        (self.sdk / 'usr/lib').mkdir(parents=True)
        upstream = json.loads((link.webkit / 'source_lock.json').read_bytes())
        self.source = self.args.prepared / 'source' / upstream['archive_root']
        self.webcore = self.source / 'Source/WebCore'
        self.test_page = self.webcore / 'testing/TestPage.cpp'
        self.test_page.parent.mkdir(parents=True)
        self.test_page.write_text('int test_page() { return VALUE; }\n')
        for _, paths in component.components.values():
            for name in paths:
                (self.webcore / name).parent.mkdir(parents=True, exist_ok=True)
                (self.webcore / name).write_text('// source witness\n')
        self.tools = {name: shutil.which('x86_64-elf-' + name) for name in ('g++', 'as', 'ar', 'ld', 'nm')}
        self.assertTrue(all(self.tools.values()), 'Tests require GNU x86_64-elf binutils and g++')
        self.binding = {'cxx_runtime': {'include_directories': []}, 'link_artifacts': {}}
        obj = 'Source/WebCore/CMakeFiles/WebCore.dir/selected.cpp.obj'
        command = {'directory': str(self.args.build), 'output': str(self.args.build / obj), 'file': 'selected.cpp',
                   'command': f'cxx -DVALUE=42 -c selected.cpp -o {obj}'}
        (self.args.build / 'compile_commands.json').write_text(json.dumps([command]))

    def test_only_known_components_and_explicit_modes(self):
        args = self.args
        command = [sys.executable, '-B', component.__file__, '--sdk-kit', args.sdk_kit, '--prepared', args.prepared,
                   '--build', args.build, '--output', args.output, '--component']
        for options in (['local_page', '--compile-only'], ['../../other', '--compile-only'], ['keyed_coding'],
                        ['system_fonts', '--archive-receipt', link.default_receipt, '--compile-only'],
                        ['keyed_coding', '--compile-only', '--archive', 'other.a']):
            with self.subTest(options=options):
                self.assertEqual(subprocess.run([*command, *options], capture_output=True).returncode, 2)
                self.assertFalse(args.output.exists())
        run = subprocess.run([*command, 'keyed_coding', '--compile-only'], capture_output=True)
        self.assertEqual(run.returncode, 1)
        record = json.loads((args.output / 'keyed_coding_compile.json').read_bytes())
        self.assertEqual(record['status'], 'preflight_failed')
        self.assertEqual(record['local_page'], 'not_run')
        self.assertEqual(record['guest'], 'not_run')
        self.assertFalse((args.output / 'local_page_link.json').exists())

    def test_component_specific_input_closure(self):
        self.assertEqual(set(component.components), {
            'keyed_coding', 'system_fonts', 'offline_page_strategy', 'pal_services',
            'keyboard_events', 'mime_registry', 'screen_properties', 'text_breaks', 'local_accessibility',
            'image_resources', 'network_state', 'font_features', 'local_pasteboard', 'clip_reset',
            'offline_services', 'offline_viewport',
        })
        for name in component.components:
            with self.subTest(name=name):
                inputs = link.input_set()
                receipt = {'software_lock_sha256': link.sha(link.page / 'source_lock.json')}
                test_page = component.bind_component(name, self.source, inputs, receipt)
                self.assertEqual(receipt['fixture_sha256'], link.sha(link.fixtures / (name + '.cpp')))
                selected = receipt['component_patch']
                self.assertEqual(selected['sha256'], link.sha(link.webkit / selected['path']))
                self.assertEqual(receipt['page_owner_sha256'], link.sha(link.webkit / 'threading/page_owner.hpp'))
                self.assertNotIn('html_sha256', receipt)
                offline = name in ('offline_page_strategy', 'local_accessibility', 'offline_viewport')
                self.assertEqual('viewport_html_sha256' in receipt, name == 'offline_viewport')
                self.assertEqual('viewport_header_sha256' in receipt, name == 'offline_viewport')
                self.assertEqual(test_page, self.test_page if offline else None)
                self.assertEqual('test_page_sha256' in receipt, offline)
                self.assertEqual('offline_page_strategy_sha256' in receipt, offline)
                inputs.recheck()
                unit = self.webcore / next(iter(receipt['component_sources']))
                unit.write_text('// changed\n')
                with self.assertRaisesRegex(ValueError, 'changed'):
                    inputs.recheck()

    def test_archive_graph_and_fixed_library_set(self):
        historical = json.loads(link.default_receipt.read_bytes())
        expected = {'compile_commands_sha256': historical['compile_commands_sha256']}
        libraries = {}
        for name in link.dependencies:
            path = self.work / name
            path.write_text(name)
            libraries[name] = {'sha256': link.sha(path)}
        listing = self.drivers / 'dependencies.txt'
        paths = [self.work / name for name in sorted(libraries)]
        listing.write_text(''.join(str(path) + '\n' for path in paths))

        def check():
            return link.archive_inputs(self.args, expected, libraries, link.input_set(), {})

        self.assertEqual(check()[1], paths)
        expected['compile_commands_sha256'] = '0' * 64
        with self.assertRaisesRegex(ValueError, 'receipts differ'):
            check()
        expected['compile_commands_sha256'] = historical['compile_commands_sha256']
        original = listing.read_text()
        for changed in (original + str(paths[0]) + '\n', original.replace(str(paths[0]), paths[0].name),
                        original.replace(str(paths[0]), str(self.work / 'extra.a'))):
            listing.write_text(changed)
            with self.assertRaisesRegex(ValueError, 'exact configured'):
                check()
        listing.write_text(original)
        paths[0].write_text('changed')
        with self.assertRaisesRegex(ValueError, 'recorded digest'):
            check()

    def prepare_configuration(self):
        upstream = json.loads((link.webkit / 'source_lock.json').read_bytes())
        software = json.loads((link.page / 'source_lock.json').read_bytes())
        patches = [{'path': key, 'sha256': value} for key, value in sorted(upstream['patches'].items())]
        manifest = self.args.prepared / 'manifest.json'
        manifest.write_text(json.dumps({
            'status': 'source_prepared', 'archive_sha256': upstream['sha256'],
            'source': 'source/' + upstream['archive_root'], 'base_lock_sha256': software['base_lock_sha256'],
            'software_lock_sha256': link.sha(link.page / 'source_lock.json'),
            'patches': patches + software['patches'], 'platform_sources': upstream['platform_sources'],
        }))
        driver = self.drivers / 'cxx'
        driver.symlink_to(link.webkit / 'icu/xos-compiler')
        build = self.args.build
        (build / 'build.ninja').touch()
        (build / 'cmakeconfig.h').touch()
        cache = dict(CMAKE_CXX_COMPILER=driver, CMAKE_GENERATOR='Ninja', CMAKE_HOME_DIRECTORY=self.source,
                     CMAKE_SYSROOT=self.sdk, PORT='JSCOnly', ENABLE_STATIC_JSC='ON', XOS_WEBCORE_SOFTWARE='ON',
                     USE_SKIA='ON', ENABLE_JIT='OFF', ENABLE_WEBASSEMBLY='OFF', ENABLE_WEBGL='OFF',
                     ENABLE_WEBGPU='OFF', USE_SKIA_ENCODERS='OFF')
        (build / 'CMakeCache.txt').write_text(''.join(f'{key}:STRING={value}\n' for key, value in cache.items()))
        config = {
            'status': 'software_webcore_configured', 'configure': {'exit': 0},
            'builder_sha256': link.sha(link.page / 'configure_software.py'),
            'prepared_source_manifest_sha256': link.sha(manifest), 'source_archive_sha256': upstream['sha256'],
            'software_lock_sha256': link.sha(link.page / 'source_lock.json'),
            'sdk_profile_sha256': 'profile', 'sdk_manifest_sha256': 'manifest', 'sdk_tree_sha256': 'tree',
            'graph': {name: link.sha(build / name) for name in (*link.graph_files, 'cmakeconfig.h')},
            'libraries': {},
        }
        (self.drivers / 'configure.json').write_text(json.dumps(config))
        return config

    def test_compile_configuration_rejects_changed_graph(self):
        config = self.prepare_configuration()
        build = self.args.build
        source, expected, _ = link.configured_graph(self.args, link.input_set(), {})
        self.assertEqual(source, self.source)
        self.assertEqual(expected['software_source_lock_sha256'], config['software_lock_sha256'])
        for name in config['graph']:
            with self.subTest(name=name):
                original = (build / name).read_bytes()
                (build / name).write_bytes(b'changed')
                with self.assertRaisesRegex(ValueError, 'recorded digest'):
                    link.configured_graph(self.args, link.input_set(), {})
                (build / name).write_bytes(original)

    def test_page_compile_only_checks_both_units_without_archives(self):
        config = self.prepare_configuration()
        self.args.output.mkdir()
        self.args.compile_only = True
        (self.work / 'local_page.cpp').write_text('static_assert(VALUE == 42);\n')
        (self.work / 'local_page.html').write_text('<html></html>')
        receipt = {'sdk_tree_sha256': config['sdk_tree_sha256']}
        with (patch.object(link, 'fixtures', self.work),
              patch.object(link, 'bind_sdk', return_value=(self.binding, self.tools)),
              patch.object(link, 'run_link', side_effect=AssertionError('unexpected link'))):
            with self.assertRaisesRegex(ValueError, 'Configured SDK tree'):
                link.build_page(self.args, {'sdk_tree_sha256': 'other'})
            link.build_page(self.args, receipt)
            self.assertEqual(receipt['status'], 'compiled_only')
            self.assertEqual(receipt['test_page_sha256'], link.sha(self.test_page))
            self.assertEqual(receipt['html_sha256'], link.sha(self.work / 'local_page.html'))
            self.assertEqual(receipt['cmake_config_header_sha256'], config['graph']['cmakeconfig.h'])
            self.assertEqual(set(receipt['objects']), {'local_page.cpp.o', 'TestPage.cpp.o'})
            self.assertFalse({'link_exit', 'archives', 'archive_receipt_sha256', 'elf_sha256'} & receipt.keys())
            self.test_page.write_text('#error invalid upstream API\n')
            rejected = {'sdk_tree_sha256': config['sdk_tree_sha256']}
            with self.assertRaisesRegex(RuntimeError, 'Compiling TestPage.cpp failed'):
                link.build_page(self.args, rejected)
            self.assertEqual(rejected['status'], 'compile_failed')
            self.assertFalse(list(self.args.output.glob('*.elf')))

    def test_compile_only_without_archive_or_test_page(self):
        self.test_page.unlink()
        self.args.output.mkdir()
        (self.work / 'keyed_coding.cpp').write_text('static_assert(VALUE == 42);\n')
        receipt = {}
        # This exercises the target wrapper and compiler with no runtime or engine libraries.
        with (patch.object(link, 'fixtures', self.work),
              patch.object(link, 'bind_sdk', return_value=(self.binding, self.tools))):
            link.build_probe(self.args, {}, link.input_set(), receipt, 'keyed_coding', None, [], compile_only=True)
        self.assertEqual(receipt['status'], 'compiled_only')
        self.assertEqual(set(receipt['objects']), {'keyed_coding.cpp.o'})
        self.assertNotIn('link_exit', receipt)
        self.assertNotIn('archives', receipt)
        self.assertNotIn('elf_sha256', receipt)
        self.assertEqual([p.name for p in self.args.output.iterdir()], ['keyed_coding.cpp.log'])

    def test_missing_generated_header_is_a_compile_failure(self):
        self.args.output.mkdir()
        (self.work / 'system_fonts.cpp').write_text('#include "MissingGeneratedHeader.h"\n')
        receipt = {}
        with (patch.object(link, 'fixtures', self.work),
              patch.object(link, 'bind_sdk', return_value=(self.binding, self.tools))):
            with self.assertRaisesRegex(RuntimeError, 'Compiling system_fonts.cpp failed'):
                link.build_probe(self.args, {}, link.input_set(), receipt, 'system_fonts', None, [], compile_only=True)
        self.assertEqual(receipt['status'], 'compile_failed')
        self.assertNotEqual(receipt['objects']['system_fonts.cpp.o']['exit'], 0)
        self.assertIn('MissingGeneratedHeader.h', (self.args.output / 'system_fonts.cpp.log').read_text())
        self.assertFalse(list(self.args.output.glob('*.elf')))

    def test_real_elf_for_offline_pair_then_failed_link(self):
        # Tiny freestanding units exercise the real cross compiler, grouped link and ELF checks.
        # No production SDK manifest, archive receipt or guest result is generated here.
        (self.args.build / 'lib').mkdir()
        fixture = self.work / 'offline_page_strategy.cpp'
        fixture.write_text('int test_page(); int helper();\n'
                           'extern "C" int _start() { return test_page() + helper(); }\n')
        empty, unit, archive = self.work / 'empty.o', self.work / 'helper.o', self.work / 'mini.a'
        for obj, source in ((empty, ''), (unit, 'int helper() { return 3; }')):
            subprocess.run([self.tools['g++'], '-ffreestanding', '-x', 'c++', '-c', '-', '-o', obj],
                           input=source, text=True, check=True)
        subprocess.run([self.tools['ar'], 'crs', archive, unit], check=True)
        info = link.archive_info(archive, self.tools['ar'], link.input_set())
        record = {'archives': dict.fromkeys(link.engine_names, info)}
        libraries = [self.work / name for name in sorted(link.dependencies)]
        for path in [*(self.args.build / 'lib' / name for name in link.engine_names), *libraries]:
            shutil.copyfile(archive, path)
        script = self.sdk / 'user.ld'
        script.write_text('ENTRY(_start)\nSECTIONS { . = 0x40000000; .text : { *(.text*) } }\n')
        self.binding['link_artifacts']['user.ld'] = link.sha(script)
        for name in ('xos_start.o', 'crti.o', 'crtbegin.o', 'xos_start_c.o', 'crtend.o', 'crtn.o'):
            target = self.sdk / 'usr/lib' / name
            shutil.copyfile(empty, target)
            self.binding['link_artifacts']['usr/lib/' + name] = link.sha(target)

        def build(receipt):
            self.args.output.mkdir()
            with (patch.object(link, 'fixtures', self.work),
                  patch.object(link, 'bind_sdk', return_value=(self.binding, self.tools))):
                link.build_probe(self.args, record, link.input_set(), receipt, 'offline_page_strategy',
                                 self.test_page, libraries, expected=dict.fromkeys(link.dependencies, info))

        success = {}
        build(success)
        elf = self.args.output / 'offline_page_strategy.elf'
        self.assertEqual(success['status'], 'component_linked')
        self.assertEqual(success['elf_sha256'], link.sha(elf))
        with self.assertRaisesRegex(ValueError, 'did not complete'):
            page_guest.verify_link(success, elf, self.args.sdk_kit, link.default_receipt)
        self.assertEqual(set(success['objects']), {'offline_page_strategy.cpp.o', 'TestPage.cpp.o'})
        self.assertFalse((self.args.output / 'local_page.elf').exists())
        self.args.output = self.work / 'failed'
        self.test_page.write_text('int different() { return 0; }\n')
        failure = {}
        with self.assertRaisesRegex(RuntimeError, 'GNU ld exited'):
            build(failure)
        self.assertEqual(failure['status'], 'link_failed')
        self.assertIn('_Z9test_pagev', failure['unresolved'])
        self.assertFalse(list(self.args.output.glob('*.elf')))


if __name__ == '__main__':
    unittest.main()
