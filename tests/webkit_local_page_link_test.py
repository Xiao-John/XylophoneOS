#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the page linker's real GNU x86-64 commands with small, isolated inputs."""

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
import link_local_page as link


class page_link_tests(unittest.TestCase):
    def setUp(self):
        temporary = TemporaryDirectory(prefix='page link ')
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name).resolve()
        self.tools = {key: shutil.which('x86_64-elf-' + key) for key in ('g++', 'ar', 'as', 'ld', 'nm')}
        self.assertTrue(all(self.tools.values()), 'Requires the GNU x86_64-elf toolchain')
        self.env = dict(os.environ, LC_ALL='C')
        self.script = self.work / 'page.ld'
        self.script.write_text('ENTRY(_start)\nSECTIONS { . = 0x40000000; .text : { *(.text*) } }\n')
        self.program = self.work / 'probe.elf'

    def compile(self, name, code):
        obj = self.work / (name + '.o')
        subprocess.run([self.tools['g++'], '-x', 'c++', '-ffreestanding', '-c', '-', '-o', obj],
                       input=code, text=True, check=True)
        return obj

    def archive(self, name, *members, thin=False):
        path = self.work / ('lib' + name + '.a')
        subprocess.run([self.tools['ar'], 'crsT' if thin else 'crs', path, *members], check=True)
        return path

    def test_group_resolves_cycle_without_discarding_sections(self):
        start = self.compile('start', 'int a(); extern "C" int _start() { return a(); }')
        first = self.compile('first', 'int b(); int a() { return b(); }')
        second = self.compile('second', 'int c(); int b() { return c(); }')
        last = self.compile('last', 'int c() { return 23; }')
        archives = [self.archive('one', first, last, thin=True), self.archive('two', second)]
        command = link.link_command(self.tools['ld'], self.script, [start], archives, [], self.program)
        self.assertNotIn('--gc-sections', command)
        ungrouped = [arg for arg in command if arg not in ('--start-group', '--end-group')]
        rejected = subprocess.run(ungrouped, env=self.env, capture_output=True)
        self.assertNotEqual(rejected.returncode, 0)
        self.assertIn(b'undefined reference', rejected.stderr)
        receipt = {}
        link.run_link(command, self.tools['nm'], [start, *archives], self.work / 'link.log', receipt, self.env)
        self.assertEqual(receipt['link_exit'], 0)
        self.assertEqual(receipt['link_order'], ['start.o', 'libone.a', 'libtwo.a'])
        self.assertTrue(any(item['type'] == 1 for item in link.verify_elf(self.program)))

    def test_missing_symbols_keep_member_ownership(self):
        start = self.compile('start', 'int a(); extern "C" int _start() { return a(); }')
        missing = self.compile('missing', 'int x(); int y(); int a() { return x() + y() + x(); }')
        library = self.archive('missing', missing)
        command = link.link_command(self.tools['ld'], self.script, [start], [library], [], self.program)
        receipt = {}
        with patch.object(link, 'log_limit', 1), self.assertRaisesRegex(RuntimeError, 'GNU ld exited'):
            link.run_link(command, self.tools['nm'], [start, library], self.work / 'link.log', receipt, self.env)
        self.assertFalse(self.program.exists())
        self.assertTrue(receipt['link_log_truncated'])
        self.assertEqual((self.work / 'link.log').stat().st_size, 1)
        self.assertNotEqual(receipt['link_log_sha256'], receipt['link_diagnostic_sha256'])
        self.assertEqual(receipt['observed_unresolved_symbols'], 2)
        self.assertEqual(set(receipt['unresolved']), {'_Z1xv', '_Z1yv'})
        for symbol in receipt['unresolved'].values():
            self.assertEqual(symbol, {'references': ['libmissing.a(missing.o)'], 'definitions': []})
        self.assertNotIn(str(self.work), json.dumps(receipt))

    def test_thin_member_mutation_keeps_index_but_changes_link_input(self):
        member = self.compile('owner', 'int a() {return 1;}')
        archive = self.archive('thin', member, thin=True)
        inputs = link.input_set()
        info = link.archive_info(archive, self.tools['ar'], inputs)
        self.assertEqual(info['members'], 1)
        owners = link.symbol_owners(self.tools['nm'], [archive], {'_Z1av'}, self.env)
        self.assertEqual(owners['_Z1av']['definitions'], ['libthin.a(owner.o)'])
        self.compile('owner', 'int a() {return 2;}')
        self.assertEqual(link.sha(archive), info['sha256'])
        with self.assertRaisesRegex(ValueError, 'changed during the link'):
            inputs.recheck()
        with self.assertRaisesRegex(ValueError, 'thin_members_sha256'):
            link.archive_info(archive, self.tools['ar'], link.input_set(), info)

    def test_plain_archive_requires_target_objects(self):
        member = self.compile('owner', 'int a() {return 1;}')
        archive = self.archive('plain', member)
        info = link.archive_info(archive, self.tools['ar'], link.input_set())
        self.assertEqual(info['members'], 1)
        self.assertNotIn('thin_members_sha256', info)
        with self.assertRaisesRegex(ValueError, 'differs from archive receipt'):
            link.archive_info(archive, self.tools['ar'], link.input_set(), dict(info, members=2))
        other = self.work / 'foreign.o'
        subprocess.run([self.tools['as'], '--32', '-o', other, '-'], input=b'nop\n', check=True)
        wrong = self.archive('mixed', member, other)
        with self.assertRaisesRegex(ValueError, 'ELF64'):
            link.archive_info(wrong, self.tools['ar'], link.input_set())

    def test_same_name_members_are_checked_and_reported_in_order(self):
        members = []
        for name in ('first', 'second'):
            (self.work / name).mkdir()
            source = 'int missing(); int ' + name + '() { return missing(); }'
            members.append(self.compile(name + '/same member long name', source))
        library = self.archive('repeated', *members)
        info = link.archive_info(library, self.tools['ar'], link.input_set())
        self.assertEqual(info['members'], 2)
        owners = link.symbol_owners(self.tools['nm'], [library], {'_Z7missingv'}, self.env)
        label = 'librepeated.a(same member long name.o)'
        self.assertEqual(owners['_Z7missingv']['references'], [label, label + '#2'])
        subprocess.run([self.tools['as'], '--32', '-o', members[1], '-'], input=b'nop\n', check=True)
        wrong = self.archive('wrong', *members)
        with self.assertRaisesRegex(ValueError, 'ELF64'):
            link.archive_info(wrong, self.tools['ar'], link.input_set())

    def test_compile_reuses_target_flags_and_tracks_header(self):
        header = self.work / 'page header.h'
        header.write_text('constexpr int result = PAGE_VALUE;\n')
        for name in ('local_page.cpp', 'TestPage.cpp'):
            (self.work / name).write_text('#include "page header.h"\nint value() {return result;}\n')
        output = 'Source/WebCore/CMakeFiles/WebCore.dir/selected.cpp.obj'
        unit = {'directory': str(self.work), 'output': str(self.work / output), 'file': 'selected.cpp',
                'command': 'cxx -DPAGE_VALUE=42 -MD -MF stale.d -o ' + output + ' -c selected.cpp'}
        with self.assertRaisesRegex(ValueError, 'output path'):
            link.compile_flags([{**unit, 'output': output + '.other'}], self.work)
        (self.work / 'compile_commands.json').write_text(json.dumps([unit]))
        inputs = link.input_set()
        receipt = {}
        temporary = self.work / 'temporary'
        temporary.mkdir()
        with patch.object(link, 'fixtures', self.work):
            objects = link.compile_page(self.work, self.work, {'cxx_runtime': {'include_directories': []}},
                                        self.tools, self.work / 'TestPage.cpp', temporary, self.work,
                                        inputs, receipt, self.env)
        self.assertEqual(len(objects), 2)
        self.assertFalse((self.work / 'stale.d').exists())
        self.assertTrue(all(info['dependency_count'] >= 2 for info in receipt['objects'].values()))
        inputs.recheck()
        header.write_text('constexpr int result = 0;\n')
        with self.assertRaisesRegex(ValueError, 'page header.h changed'):
            inputs.recheck()

    def test_reject_partial_graph_and_incompatible_options(self):
        archive = json.loads(link.default_receipt.read_bytes())
        link.check_configuration(archive)
        with self.assertRaisesRegex(ValueError, 'complete software archive'):
            link.check_configuration({**archive, 'archives': {'libJavaScriptCore.a': {}}})
        for key in ('jit', 'wasm', 'webgl', 'webgpu'):
            config = {**archive['configuration'], key: True}
            with self.assertRaisesRegex(ValueError, 'software WebCore configuration'):
                link.check_configuration({**archive, 'configuration': config})
        with self.assertRaisesRegex(ValueError, r'Missing C\+\+ WebCore'):
            link.compile_flags([], self.work)

    def test_compile_only_requires_configured_graph_and_rejects_link_inputs(self):
        output = self.work / 'compile'
        command = [sys.executable, '-B', link.page / 'link_local_page.py', '--compile-only',
                   '--sdk-kit', self.work / 'sdk', '--prepared', self.work / 'prepared',
                   '--build', self.work / 'build', '--output', output]
        for flag in ('--archive', '--archive-receipt'):
            with self.subTest(flag=flag):
                result = subprocess.run([*command, flag, 'unwanted'], capture_output=True)
                self.assertEqual(result.returncode, 2)
                self.assertFalse(output.exists())
        result = subprocess.run(command, capture_output=True)
        self.assertEqual(result.returncode, 1)
        self.assertIn(b'configure.json', result.stderr)
        self.assertFalse((output / 'local_page_link.json').exists())
        receipt = json.loads((output / 'local_page_compile.json').read_bytes())
        self.assertTrue(receipt['compile_only'])
        self.assertEqual(receipt['status'], 'preflight_failed')
        self.assertEqual(receipt['guest'], 'not_run')

    def test_mismatched_source_lock_rejects_before_compile(self):
        archive = json.loads(link.default_receipt.read_bytes())
        archive['software_source_lock_sha256'] = '0' * 64
        record = self.work / 'archive.json'
        record.write_text(json.dumps(archive))
        output = self.work / 'out'
        command = [sys.executable, '-B', link.page / 'link_local_page.py', '--archive-receipt', record,
                   '--sdk-kit', self.work / 'sdk', '--prepared', self.work / 'prepared',
                   '--build', self.work / 'build', '--output', output]
        result = subprocess.run(command, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('source_lock.json differs', result.stderr)
        self.assertFalse((output / 'local_page.elf').exists())
        receipt = json.loads((output / 'local_page_link.json').read_bytes())
        self.assertEqual(receipt['status'], 'preflight_failed')
        self.assertEqual(receipt['guest'], 'not_run')
        self.assertEqual(receipt['archive_receipt_sha256'], link.sha(record))

    def test_reject_changed_profile_before_compilation(self):
        archive = json.loads(link.default_receipt.read_bytes())
        (self.work / 'profile.json').write_text('{}')
        with self.assertRaisesRegex(ValueError, 'SDK metadata digest mismatch'):
            link.bind_sdk(self.work, archive, link.input_set(), {})


if __name__ == '__main__':
    unittest.main()
