#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise ClarkE component admission and serial result checks with tiny host fixtures."""

from copy import deepcopy
from hashlib import sha256
import json
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

import webkit_component_guest as runner
import webkit_local_page_guest as page_guest


def write_json(path, data):
    path.parent.mkdir(exist_ok=True, parents=True)
    path.write_text(json.dumps(data))
    return runner.digest(path)


def tiny_elf():
    header = bytearray(120)
    struct.pack_into('<16sHHIQQ', header, 0, b'\x7fELF\x02\x01\x01', 2, 62, 1, 0x40000000, 64)
    struct.pack_into('<HHH', header, 52, 64, 56, 1)
    struct.pack_into('<IIQQQQQQ', header, 64, 1, 5, 0, 0x40000000, 0, len(header), len(header), 4096)
    return header


class component_guest_tests(unittest.TestCase):
    def setUp(self):
        work = Path(self.enterContext(TemporaryDirectory()))
        self.args = SimpleNamespace(component='keyed_coding', target=work / 'target', sdk_kit=work / 'kit', prepared=None, timeout=120,
                                    archive_receipt=work / 'archive.json', configure_receipt=work / 'config.json',
                                    system=work / 'system', output=work / 'reports')
        self.args.target.mkdir()
        self.args.system.mkdir()
        image = self.args.system / 'xos-install.iso'
        image.write_bytes(b'image')
        write_json(self.args.system / 'manifest.json',
                   {'build_id': 'example', 'artifacts': {image.name: {'sha256': runner.digest(image)}}})
        self.checksum = sha256(b'input').hexdigest()
        self.enterContext(patch.object(runner, 'verify_profile', return_value={'sdk_tree_sha256': self.checksum}))
        self.target = self.link_receipt('keyed_coding')

    def link_receipt(self, name):
        args = self.args
        args.component = name
        self.elf = args.target / (name + '.elf')
        self.elf.write_bytes(tiny_elf())
        port = runner.PORT
        link = runner.link
        common = self.checksum
        tools = {'x86_64-elf-' + suffix: common for suffix in ('g++', 'as', 'ld', 'ar', 'nm')}
        manifest = write_json(args.sdk_kit / 'sdk/manifest.json',
                              {'tools': {key: {'sha256': value} for key, value in tools.items()}})
        runtime = ['xos_start.o', 'crti.o', 'crtbegin.o', 'xos_start_c.o', 'crtend.o', 'crtn.o', *link.runtime_names]
        artifacts = {'user.ld': common, **{'usr/lib/' + n: common for n in runtime}}
        profile = write_json(args.sdk_kit / 'profile.json', {
            'features': ['cxx_runtime'], 'sdk_binding': {'sdk_manifest_sha256': manifest, 'link_artifacts': artifacts}})
        base, base_hash = runner.metadata_snapshot(port / 'source_lock.json')
        software, software_hash = runner.metadata_snapshot(port / 'page/source_lock.json')
        shared = {'sdk_manifest_sha256': manifest, 'sdk_profile_sha256': profile, 'sdk_tree_sha256': common,
                  'prepared_source_manifest_sha256': common, 'source_archive_sha256': base['sha256']}
        scripts = {key: runner.digest(port / 'page' / (file + '.py')) for key, file in (
            ('builder_sha256', 'link_component'), ('link_recipe_sha256', 'link_local_page'),
            ('compiler_recipe_sha256', 'compile_webcore'),
            ('configure_recipe_sha256', 'configure_software'), ('archive_reader_sha256', 'record_archive'))}
        wrapper = runner.digest(port / 'icu/xos-compiler')
        graph = {**link.graph_files, 'cmakeconfig.h': 'cmake_config_header_sha256'}
        fields = {key: common for key in graph.values()}
        library = {'sha256': common, 'members': 1, 'bytes': 64}
        engines = {key: {**library, 'thin_members_sha256': common} for key in link.engine_names}
        dependencies = {key: dict(library) for key in link.dependencies}
        configure = write_json(args.configure_receipt, {
            **shared, 'builder_sha256': scripts['configure_recipe_sha256'], 'status': 'software_webcore_configured',
            'software_lock_sha256': software_hash, 'configure': {'exit': 0}, 'libraries': dependencies,
            'graph': {filename: common for filename in graph}})
        archive = write_json(args.archive_receipt, {
            **shared, **fields, 'status': 'full_static_archive_passed', 'archive_build_exit': 0,
            'archives': {key: {**info, 'ninja_objects_sha256': common} for key, info in engines.items()},
            'software_source_lock_sha256': software_hash, 'builder_sha256': scripts['archive_reader_sha256'],
            'link_recipe_sha256': scripts['link_recipe_sha256'], 'compiler_wrapper_sha256': wrapper,
            'target_tools': tools, 'configuration': {'port': 'JSCOnly', 'software_webcore': True, 'jit': False,
                                                       'wasm': False, 'webgl': False, 'webgpu': False}})
        patch_name, sources = runner.link_component.components[name]
        obj = {'exit': 0, 'sha256': common, 'dependency_sha256': common}
        record = {
            **shared, **fields, **scripts, 'component': name, 'compile_only': False, 'status': 'component_linked',
            'link_exit': 0, 'guest': 'not_run', 'local_page': 'not_run', 'elf_sha256': runner.digest(self.elf),
            'fixture_sha256': runner.digest(runner.FIXTURES / (name + '.cpp')),
            'page_owner_sha256': runner.digest(port / 'threading/page_owner.hpp'),
            'source_lock_sha256': base_hash, 'software_lock_sha256': software_hash, 'compiler_wrapper_sha256': wrapper,
            'component_patch': next(p for p in software['patches'] if p['path'] == 'page/' + patch_name),
            'component_sources': dict.fromkeys(sources, common), 'objects': {name + '.cpp.o': obj},
            'archive_receipt_sha256': archive, 'configure_receipt_sha256': configure, 'target_tools': tools,
            'program_headers': link.verify_elf(self.elf), 'archives': {**engines, **dependencies},
            'sdk_link_artifacts': artifacts,
        }
        for key in ('software_context', 'software_buffers', 'software_graph'):
            record[key + '_sha256'] = runner.digest(port / 'page' / (key + '.patch'))
        if name == 'offline_viewport':
            record['viewport_html_sha256'] = runner.digest(runner.FIXTURES / 'viewport.html')
            record['viewport_header_sha256'] = runner.digest(port / 'page/offline_viewport.hpp')
        if name in ('offline_page_strategy', 'local_accessibility', 'offline_viewport'):
            record['objects']['TestPage.cpp.o'] = obj
            record['test_page_sha256'] = common
            record['offline_page_strategy_sha256'] = runner.digest(port / 'page/offline_page_strategy.hpp')
        record['dependencies_sha256'] = common
        record['link_order'] = [*runtime[:4], *record['objects'], *link.engine_names,
                                *sorted(link.dependencies), *link.runtime_names, *runtime[4:6]]
        write_json(args.target / (name + '_link.json'), record)
        return record

    def verify(self, target):
        return runner.verify_link(self.args, target, self.elf)

    def test_offline_page_and_qt_require_one_engine_graph(self):
        target = self.link_receipt('offline_viewport')
        archive = json.loads(self.args.archive_receipt.read_bytes())
        archive['configure_receipt_sha256'] = target['configure_receipt_sha256']
        archive['libraries'] = {name: target['archives'][name] for name in runner.link.dependencies}
        target['dependencies_sha256'] = self.checksum
        target['builder_sha256'] = target['link_recipe_sha256']
        target['objects']['local_page.cpp.o'] = target['objects'].pop('offline_viewport.cpp.o')
        for item in target['objects'].values():
            item['dependency_count'] = 5
        order = target['link_order']
        order[order.index('offline_viewport.cpp.o')] = 'local_page.cpp.o'
        order.insert(order.index('libbmalloc.a') + 1, runner.build_platform.library_name)
        self.enterContext(patch.object(runner.link, 'verify_profile', return_value={'sdk_tree_sha256': self.checksum}))

        def verify(record):
            page_guest.verify_offline_page(record, archive, self.elf, self.args.sdk_kit)

        verify(target)
        for name in ('configure_receipt_sha256', 'sdk_tree_sha256', 'software_lock_sha256',
                     'builder_sha256', 'archive_reader_sha256'):
            with self.subTest(field=name):
                change = {**target, name: '0' * 64}
                with self.assertRaises(ValueError):
                    verify(change)
        for invalid in ({'link_order': list(reversed(order))}, {'program_headers': []},
                        {'sdk_link_artifacts': {}}, {'objects': {}},
                        {'target_tools': {**target['target_tools'], 'x86_64-elf-ld': '2' * 64}}):
            with self.subTest(field=next(iter(invalid))), self.assertRaises(ValueError):
                verify({**target, **invalid})
        incomplete = deepcopy(target)
        incomplete['objects']['TestPage.cpp.o']['dependency_count'] = 0
        with self.assertRaisesRegex(ValueError, 'Invalid page object'):
            verify(incomplete)

    def test_each_component_requires_its_own_inputs(self):
        self.assertEqual(set(runner.cases), set(runner.link_component.components))
        for name in runner.cases:
            with self.subTest(component=name):
                target = self.link_receipt(name)
                fixture = (runner.FIXTURES / (name + '.cpp')).read_text()
                for _, marker in runner.cases[name]:
                    self.assertIn('"' + marker + '"', fixture)
                self.assertEqual(self.verify(target)['fixture_sha256'], target['fixture_sha256'])
                for key in ('component_patch', 'component_sources', 'objects'):
                    with self.assertRaises(ValueError):
                        self.verify({**target, key: {}})
                if name == 'offline_viewport':
                    for key in ('viewport_html_sha256', 'viewport_header_sha256'):
                        with self.assertRaisesRegex(ValueError, key):
                            self.verify({**target, key: self.checksum})
                if name in ('offline_page_strategy', 'local_accessibility', 'offline_viewport'):
                    with self.assertRaisesRegex(ValueError, 'offline_page_strategy_sha256'):
                        self.verify({**target, 'offline_page_strategy_sha256': self.checksum})

    def test_compilation_and_failed_link_never_boot(self):
        for changes in ({'status': 'compiled_only'}, {'compile_only': True}, {'link_exit': 1},
                        {'link_exit': False}, {'component': 'system_fonts'}, {'status': 'linked'}):
            with self.subTest(changes=changes), self.assertRaisesRegex(ValueError, 'component link'):
                runner.verify_link(self.args, {**self.target, **changes}, Path('absent'))

    def test_mismatched_hashes_sdk_and_elf(self):
        for key in self.verify(self.target):
            with self.subTest(key=key), self.assertRaises(ValueError):
                self.verify({**self.target, key: '0' * 64})
        self.elf.write_bytes(b'wrong')
        with self.assertRaisesRegex(ValueError, 'elf_sha256'):
            self.verify(self.target)
        with self.assertRaisesRegex(RuntimeError, 'ELF64'):
            self.verify({**self.target, 'elf_sha256': runner.digest(self.elf)})

    def test_graph_mismatch_even_when_new_receipt_digest_is_supplied(self):
        for field in ('build_ninja_sha256', 'sdk_tree_sha256', 'builder_sha256', 'source_archive_sha256'):
            path = self.args.archive_receipt
            before = path.read_bytes()
            archive = json.loads(before)
            archive[field] = '0' * 64
            with self.subTest(field=field), self.assertRaises(ValueError):
                self.verify({**self.target, 'archive_receipt_sha256': write_json(path, archive)})
            path.write_bytes(before)
        for name, key in (('libWebCore.a', 'thin_members_sha256'), ('libsqlite3.a', 'sha256')):
            target = deepcopy(self.target)
            target['archives'][name][key] = '0' * 64
            with self.assertRaisesRegex(ValueError, 'archive differs'):
                self.verify(target)
        with self.assertRaisesRegex(ValueError, 'link input order'):
            self.verify({**self.target, 'link_order': self.target['link_order'][1:]})

    def test_encoder_archive_requires_matching_mux_order_and_configuration(self):
        config = json.loads(self.args.configure_receipt.read_bytes())
        archive = json.loads(self.args.archive_receipt.read_bytes())
        mux = 'libwebpmux.a'
        config['skia_encoders'] = True
        config['libraries'][mux] = dict(config['libraries']['libwebp.a'])
        self.target['configure_receipt_sha256'] = write_json(self.args.configure_receipt, config)
        archive['configuration']['skia_encoders'] = True
        archive['libraries'] = config['libraries']
        archive['configure_receipt_sha256'] = self.target['configure_receipt_sha256']
        self.target['archive_receipt_sha256'] = write_json(self.args.archive_receipt, archive)
        with self.assertRaisesRegex(ValueError, 'component archives'):
            self.verify(self.target)
        self.target['archives'][mux] = config['libraries'][mux]
        with self.assertRaisesRegex(ValueError, 'link input order'):
            self.verify(self.target)
        self.target['link_order'].insert(self.target['link_order'].index('libwebp.a'), mux)
        self.verify(self.target)
        config['skia_encoders'] = False
        self.target['configure_receipt_sha256'] = write_json(self.args.configure_receipt, config)
        with self.assertRaisesRegex(ValueError, 'encoder mode'):
            self.verify(self.target)

    def test_retained_component_sources_are_rehashed(self):
        args = self.args
        target = self.link_receipt('offline_page_strategy')
        args.prepared = args.target.parent / 'source-tree'
        base, _ = runner.metadata_snapshot(runner.PORT / 'source_lock.json')
        prepared = {'status': 'source_prepared', 'source': 'source/' + base['archive_root'],
                    'base_lock_sha256': target['source_lock_sha256'], 'archive_sha256': base['sha256'],
                    'software_lock_sha256': target['software_lock_sha256'],
                    'recipe_sha256': runner.digest(runner.PORT / 'page/prepare_source.py')}
        manifest = write_json(args.prepared / 'manifest.json', prepared)
        target['prepared_source_manifest_sha256'] = manifest
        for path, key in ((args.archive_receipt, 'archive_receipt_sha256'),
                          (args.configure_receipt, 'configure_receipt_sha256')):
            record = json.loads(path.read_bytes())
            target[key] = write_json(path, {**record, 'prepared_source_manifest_sha256': manifest})
        webcore = args.prepared / prepared['source'] / 'Source/WebCore'
        for name in [*target['component_sources'], 'testing/TestPage.cpp']:
            path = webcore / name
            path.parent.mkdir(exist_ok=True, parents=True)
            path.write_bytes(b'input')
        self.verify(target)
        path.write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, 'test_page_sha256'):
            self.verify(target)

    def test_iso_rejected_before_creating_a_disk(self):
        (self.args.system / 'xos-install.iso').write_bytes(b'wrong')
        with self.assertRaisesRegex(ValueError, 'system ISO'):
            runner.run(self.args)
        self.assertFalse(self.args.output.exists())

    def simulate_guest(self):
        fake = Mock(command=['qemu'], output=b'test serial')
        self.enterContext(patch.object(runner, 'create_fat32', side_effect=lambda disk, size: disk.touch()))
        stage = self.enterContext(patch.object(runner, 'transfer'))
        self.enterContext(patch.object(runner, 'Guest', return_value=fake))
        self.enterContext(patch.object(runner, 'fat_readback',
                                       return_value={runner.guest_path: self.target['elf_sha256']}))
        self.enterContext(patch.object(runner.subprocess, 'check_output', return_value='test version'))
        return fake, stage

    def test_publishes_only_the_selected_component(self):
        self.simulate_guest()
        replies = [b'', b'XOS_WEBCORE_KEYED_CODING_PASS\n[wait] pid=3 kind=exited code=0\n']
        with patch.object(runner, 'send_bytes'), patch.object(runner, 'command', side_effect=replies), \
                patch.object(runner, 'resources', return_value=(100, 3, 1)):
            report = runner.run(self.args)
        self.assertEqual(report['status'], 'passed_subset')
        self.assertEqual(report['component'], 'keyed_coding')
        self.assertEqual(report['timeout_seconds'], 120)
        self.assertEqual(report['local_page'], 'not_run')
        self.assertEqual([item['marker'] for item in report['checks']], ['XOS_WEBCORE_KEYED_CODING_PASS'])

    def test_large_component_load_timeout(self):
        self.simulate_guest()
        replies = [b'', b'XOS_WEBCORE_KEYED_CODING_PASS\n[wait] pid=3 kind=exited code=0\n']
        with patch.object(runner, 'send_bytes'), patch.object(runner, 'command', side_effect=replies) as execute, \
                patch.object(runner, 'resources', return_value=(100, 3, 1)):
            for timeout in [119, 601, 120.5]:
                self.args.timeout = timeout
                with self.assertRaisesRegex(ValueError, 'timeout'):
                    runner.run(self.args)
                execute.assert_not_called()
            self.args.timeout = 600
            report = runner.run(self.args)
        self.assertEqual(report['timeout_seconds'], 600)
        self.assertEqual(execute.call_args.kwargs['timeout'], 600)

    def test_failed_run_reclaims_disk_and_cannot_publish_success(self):
        fake, stage = self.simulate_guest()
        with patch.object(runner, 'run_checks', side_effect=AssertionError('unexpected result')):
            with self.assertRaisesRegex(AssertionError, 'unexpected result'):
                runner.run(self.args)
        fake.close.assert_called_once()
        stage.assert_called_once()
        self.assertEqual(stage.call_args.args[1:], ('import', runner.guest_path, self.elf))
        self.assertFalse(stage.call_args.args[0].parent.exists())
        self.assertEqual(json.loads((self.args.output / 'report.json').read_text())['status'], 'failed')
        self.assertEqual({path.name for path in self.args.output.iterdir()}, {'report.json', 'guest.serial.log'})

    def test_changed_graph_after_execution_is_not_accepted(self):
        def change(*_):
            path = self.args.configure_receipt
            path.write_bytes(path.read_bytes() + b'\n')

        self.simulate_guest()
        with patch.object(runner, 'run_checks', side_effect=change):
            with self.assertRaisesRegex(ValueError, 'configure_receipt_sha256'):
                runner.run(self.args)
        self.assertEqual(json.loads((self.args.output / 'report.json').read_text())['status'], 'failed')

    def test_streamed_fat_binding_matches_the_checked_elf(self):
        guest, _ = self.simulate_guest()
        with patch.object(runner, 'fat_readback', return_value={runner.guest_path: '0' * 64}) as verify:
            with self.assertRaisesRegex(ValueError, 'FAT32 changed'):
                runner.run(self.args)
        expected = self.target['elf_sha256']
        size = (self.args.target / 'keyed_coding.elf').stat().st_size
        self.assertEqual(verify.call_args.args[1], {'/PROBE.ELF': (size, expected)})
        self.assertFalse(verify.call_args.args[0].exists())
        guest.expect.assert_not_called()
        self.assertEqual(json.loads((self.args.output / 'report.json').read_text())['status'], 'failed')

    def check_output(self, sequences, final=(100, 3, 1), name='keyed_coding'):
        report = {'checks': [], 'timeout_seconds': 120}
        with patch.object(runner, 'send_bytes'), patch.object(runner, 'command', side_effect=[b'', *sequences]), \
                patch.object(runner, 'resources', side_effect=[(100, 3, 1)] * len(sequences) + [final]):
            runner.run_checks(Mock(), name, report)
        return report['checks']

    def test_marker_exit_and_reclamation_are_all_required(self):
        marker = b'XOS_WEBCORE_KEYED_CODING_PASS\r\n'
        wait = b'[wait] pid=15 kind=exited code=0\r\n'
        self.assertEqual(self.check_output([marker + wait])[0]['marker_count'], 1)
        for output in (wait, marker + marker + wait, marker + wait * 2, marker + wait.replace(b'0', b'1'),
                       marker + wait.replace(b'exited', b'faulted'), marker.replace(b'KEYED_CODING', b'SYSTEM_FONTS') + wait):
            with self.subTest(output=output), self.assertRaises(AssertionError):
                self.check_output([output])
        with self.assertRaises(AssertionError):
            self.check_output([marker + wait], final=(99, 3, 1))

    def test_offline_requires_a_second_independent_foreign_result(self):
        lines = [b'XOS_WEBCORE_OFFLINE_' + mode + b'_PASS\n[wait] pid=2 kind=exited code=0\n'
                 for mode in (b'STRATEGY', b'FOREIGN')]
        checks = self.check_output(lines, name='offline_page_strategy')
        self.assertEqual([item['argument'] for item in checks], ['', '--foreign'])
        with self.assertRaises(AssertionError):
            self.check_output(lines[:1] * 2, name='offline_page_strategy')


if __name__ == '__main__':
    unittest.main()
