#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Test the isolated offline platform archive and locked Qt member checks."""

from copy import deepcopy
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path
import subprocess
import sys
import tarfile
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'src/ports/webkit/page'))
import build_platform as backend
import link_local_page as link


class platform_tests(unittest.TestCase):
    def setUp(self):
        self.work = Path(self.enterContext(TemporaryDirectory(prefix='xos backend ')))
        self.inputs = link.input_set()
        self.font = self.work / backend.font_name
        self.font.write_bytes(b'font input')
        self.enterContext(patch.object(backend, 'font_sha256', link.sha(self.font)))

    def tiny_archive(self):
        recipe = backend.source_inputs(self.inputs)
        names = [source + '.o' for source in backend.sources]
        units = [self.work / name for name in names]
        for index, obj in enumerate(units):
            subprocess.run(['x86_64-elf-as', '--64', '-o', obj, '-'], text=True,
                           input=f'.text\n.byte {index}\n', check=True)
        library = self.work / backend.library_name
        subprocess.run(['x86_64-elf-ar', 'rcsD', library, *units], check=True)
        common = sha256(b'graph').hexdigest()
        info = {name: {'sha256': link.sha(self.work / name), 'dependency_count': 1, 'exit': 0,
                       'dependency_sha256': common} for name in names}
        tools = {'x86_64-elf-' + name: common for name in ('g++', 'as', 'ld', 'ar', 'nm')}
        graph = dict.fromkeys(backend.graph_keys, common)
        graph['link_recipe_sha256'] = recipe['link_recipe_sha256']
        receipt = {**recipe, **graph, 'status': 'offline_platform_built', 'target_tools': tools,
                   'objects': info, 'library': backend.inspect_library(library, info, self.inputs),
                   'archive_command': {'exit': 0}}
        graph['software_source_lock_sha256'] = graph.pop('software_lock_sha256')
        graph['target_tools'] = dict(tools)
        return graph, receipt

    def verify(self, graph, receipt):
        (self.work / backend.manifest_name).write_text(json.dumps(receipt))
        return backend.verify_platform(self.work, graph, link.input_set())

    def test_receipt_members_and_link_order(self):
        graph, receipt = self.tiny_archive()
        archive, info = self.verify(graph, receipt)
        self.assertEqual(archive, self.work / backend.library_name)
        order = [*link.engine_names, backend.library_name, 'libc.a']
        target = {'link_order': order, 'offline_platform': info}
        self.assertEqual(backend.verify_linked(self.work, target, graph), info)
        for bad in (order[:-2], [*order, backend.library_name], order[::-1], [order[0], *order],
                    [order[1], order[0], *order[2:]], [order[0], *order[2:]]):
            with self.subTest(order=bad), self.assertRaises(ValueError):
                backend.verify_linked(self.work, {**target, 'link_order': bad}, graph)
        with self.assertRaises(ValueError):
            backend.verify_linked(None, target, graph)
        self.assertIsNone(backend.verify_linked(None, {}, graph))
        with archive.open('ab') as stream:
            stream.write(b'changed')
        with self.assertRaises(ValueError):
            self.verify(graph, receipt)

    def test_every_configuration_and_source_binding(self):
        graph, receipt = self.tiny_archive()
        for key in (*backend.graph_keys, 'link_recipe_sha256', 'compiler_recipe_sha256',
                    'compiler_wrapper_sha256', 'builder_sha256', 'qtbase_archive_sha256',
                    'qtbase_version', 'font_sha256', 'font_notice_sha256', 'status'):
            with self.subTest(key=key), self.assertRaises(ValueError):
                self.verify(graph, {**receipt, key: 'modified'})
        for key in ('sources', 'qtbase_files', 'target_tools'):
            modified = deepcopy(receipt)
            modified[key][next(iter(modified[key]))] = '0' * 64
            with self.subTest(key=key), self.assertRaises(ValueError):
                self.verify(graph, modified)
        for key, value in (('exit', 1), ('exit', False), ('sha256', 0), ('dependency_sha256', 0),
                           ('dependency_count', 0), ('dependency_count', -1), ('dependency_count', True)):
            modified = deepcopy(receipt)
            modified['objects'][backend.sources[0] + '.o'][key] = value
            with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                self.verify(graph, modified)
        with self.assertRaises(ValueError):
            self.verify(graph, {**receipt, 'archive_command': {'exit': False}})
        self.font.write_bytes(b'other')
        with self.assertRaisesRegex(ValueError, 'DEJAVU.TTF'):
            self.verify(graph, receipt)

    def test_vendor_archive_matching_digest_is_not_enough(self):
        # Even a matching container must have individually bound file bytes.
        fixture = {'psl_data.cpp': b'psl', 'src/lookup_string_in_fixed_set.c': b'lookup'}
        expected = {name: sha256(data).hexdigest() for name, data in fixture.items()}
        prefix = 'qtbase-everywhere-src-6.8.3/src/3rdparty/libpsl/'
        for scenario in ('valid', 'changed', 'missing', 'repeated', 'symlink'):
            with self.subTest(scenario=scenario):
                archive = self.work / (scenario + '.tar.xz')
                with tarfile.open(archive, 'w:xz') as output:
                    for name, data in fixture.items():
                        record = tarfile.TarInfo(prefix + name)
                        if name == 'psl_data.cpp':
                            if scenario == 'missing':
                                continue
                            if scenario == 'changed':
                                data += b'!'
                            if scenario == 'symlink':
                                record.type = tarfile.SYMTYPE
                                record.linkname = 'outside'
                                data = b''
                        record.size = len(data)
                        output.addfile(record, BytesIO(data))
                        if scenario == 'repeated':
                            output.addfile(record, BytesIO(data))
                metadata = {'qtbase_files': expected, 'qtbase_archive_sha256': link.sha(archive),
                            'qtbase_version': '6.8.3'}
                directory = self.work / scenario
                inputs = link.input_set()
                if scenario == 'valid':
                    backend.extract_lookup(archive, directory, metadata, inputs)
                    inputs.recheck()
                    self.assertEqual((directory / 'psl_data.cpp').read_bytes(), b'psl')
                    (directory / 'psl_data.cpp').write_bytes(b'X')
                    with self.assertRaises(ValueError):
                        inputs.recheck()
                else:
                    with self.assertRaises(ValueError):
                        backend.extract_lookup(archive, directory, metadata, inputs)


if __name__ == '__main__':
    unittest.main()
