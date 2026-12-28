#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Host checks for the reader link boundary and the scanout oracle."""

from base64 import b64decode
from copy import deepcopy
from pathlib import Path
import re
from tempfile import TemporaryDirectory
import unittest

import webkit_qt_viewport_guest as guest

reader = guest.reader
link = guest.link


class linked_reader_tests(unittest.TestCase):
    def setUp(self):
        self.hash = '1' * 64
        self.archive = {'libraries': {name: {'sha256': self.hash} for name in link.target_dependencies(True)}}
        completed = {'exit': 0, 'log_truncated': False, 'diagnostic_sha256': self.hash,
                     'log_sha256': self.hash, 'command_sha256': self.hash}
        self.target = {
            'status': 'qt_viewport_linked', 'compile_only': False, 'configure': completed,
            'qt_build': completed.copy(), 'qt_ui_sha256': self.hash, 'qpa_sha256': self.hash,
            'objects': {'page.cpp.o': {}, 'TestPage.cpp.o': {}},
            'link_order': [*link.engine_names, guest.build_platform.library_name, *self.archive['libraries'],
                           *link.runtime_names, 'libclarke_reader_xos_qpa.a',
                           *('libQt6' + module + '.a' for module in reader.qt_modules)],
            'archives': {**dict.fromkeys(link.engine_names, {}), **deepcopy(self.archive['libraries'])},
        }

    def test_requires_complete_and_singular_libraries(self):
        guest.verify_build(self.target, self.archive, link.runtime_names)
        for item in self.target['link_order']:
            with self.subTest(item=item):
                target = deepcopy(self.target)
                target['link_order'].remove(item)
                with self.assertRaises(ValueError):
                    guest.verify_build(target, self.archive, link.runtime_names)
        for item in ('libQt6BundledFreetype.a', 'libQt6BundledHarfbuzz.a', 'libWebCore.a'):
            with self.subTest(item=item):
                target = deepcopy(self.target)
                target['link_order'].append(item)
                with self.assertRaises(ValueError):
                    guest.verify_build(target, self.archive, link.runtime_names)

    def test_rejects_build_failures_and_changed_dependencies(self):
        for key, value in [('compile_only', True), ('qpa_sha256', 'xx'), ('status', 'compiled_only'),
                           ('objects', {'page.cpp.o': {}})]:
            with self.subTest(key=key), self.assertRaises(ValueError):
                guest.verify_build({**self.target, key: value}, self.archive, link.runtime_names)
        for key, value in [('exit', 1), ('exit', False), ('log_truncated', True)]:
            target = deepcopy(self.target)
            target['qt_build'][key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                guest.verify_build(target, self.archive, link.runtime_names)
        self.target['archives']['libskia_raster.a']['sha256'] = '2' * 64
        with self.assertRaises(ValueError):
            guest.verify_build(self.target, self.archive, link.runtime_names)

    def test_trace_uses_exact_archives_despite_repeated_link_group(self):
        with TemporaryDirectory() as name:
            work = Path(name).resolve()
            qt = {module: work / ('libQt6' + module + '.a') for module in reader.qt_modules}
            engine = work / 'libWebCore.a'
            qpa = work / 'libclarke_reader_xos_qpa.a'
            other = work / 'other' / 'libWebCore.a'
            other.parent.mkdir()
            for path in [engine, qpa, other, *qt.values()]:
                path.write_bytes(b'trace test')
            lines = ['[5/7] Linking CXX static library ' + qpa.name, qpa.name,
                     str(engine), *(str(value) for value in qt.values()), str(engine)]
            inputs = link.input_set()
            verify = lambda data: reader.verify_trace(data, work, inputs, [engine], qt, [])
            self.assertEqual(verify(lines)['link_order'].count(engine.name), 1)
            with self.assertRaisesRegex(ValueError, 'Unexpected'):
                verify(lines + [str(other)])
            with self.assertRaisesRegex(ValueError, 'Missing'):
                verify([item for item in lines if item != str(engine)])
            qpa.write_bytes(b'changed')
            with self.assertRaisesRegex(ValueError, 'changed'):
                inputs.recheck()

    def test_qt_compiler_tools_require_sdk_identity(self):
        tools = {'x86_64-elf-' + name: self.hash for name in ('gcc', 'g++', 'as', 'ld', 'ar', 'nm', 'ranlib')}
        manifest = {'tools': {name: {'sha256': digest} for name, digest in tools.items()}}
        hosts = {name: {'version': '1.0', 'sha256': self.hash} for name in ('cmake', 'ninja')}
        record = {'target_tools': tools, 'host_tools': hosts}
        guest.verify_tools(record, manifest)
        for name in tools:
            with self.subTest(tool=name), self.assertRaisesRegex(ValueError, 'SDK'):
                guest.verify_tools({**record, 'target_tools': {**tools, name: '2' * 64}}, manifest)
        with self.assertRaisesRegex(ValueError, 'host tools'):
            guest.verify_tools({**record, 'host_tools': {}}, manifest)


class scanout_tests(unittest.TestCase):
    def test_document_uses_the_decoder_fixtures_unchanged(self):
        header = (guest.FIXTURES / 'image_decoder_data.h').read_text()
        vectors = {name: bytes(int(value, 16) for value in re.findall('0x([0-9a-f]{2})', data))
                   for name, data in re.findall(r'uint8_t (\w+)\[\] \{([^}]+)\}', header)}
        html = (guest.FIXTURES / 'viewport.html').read_text()
        images = [(kind, b64decode(data, validate=True))
                  for kind, data in re.findall(r'src="data:image/(\w+);base64,([^"]+)"', html)]
        self.assertEqual(images, [('png', vectors['rgbaPng']), ('webp', vectors['rgbaWebP']),
                                  ('jpeg', vectors['solidJpeg'])])

    class samples:
        size = 800, 600

        def __init__(self):
            self.colors = {(6, 6): (17, 47, 52), (60, 154): (248, 247, 242), (44, 110): (226, 235, 229),
                           (622, 174): (7, 93, 87), (620, 283): (240, 16, 32), (720, 92): (148, 182, 167)}
            for x in (156, 376):
                self.colors.update({(x, 259): (255, 0, 0), (x + 48, 259): (127, 255, 127),
                                    (x, 307): (0, 0, 255), (x + 48, 307): (255, 255, 191)})
            self.colors.update({(x, 147): (22, 46, 56) for x in range(82, 142)})

        def getpixel(self, point):
            return self.colors.get(point, (0, 0, 0))

    def test_cancelled_label_needs_capital_curve_and_trailing_stems(self):
        frame = self.samples()
        paper = (226, 235, 229)
        ink = (17, 47, 52)
        frame.colors.update({(x, y): paper for y in range(562, 578) for x in range(52, 140)})
        self.assertFalse(guest.navigation_cancelled(frame))
        frame.colors.update({(x, 564): ink for x in (55, 56, 57, 58, 91, 94, 109)})
        frame.colors[53, 568] = ink
        self.assertTrue(guest.navigation_cancelled(frame))
        for point in ((58, 568), (91, 564), (109, 564), (83, 575), (56, 564)):
            with self.subTest(point=point):
                before = frame.colors[point]
                frame.colors[point] = paper if before == ink else ink
                self.assertFalse(guest.navigation_cancelled(frame))
                frame.colors[point] = before

    def test_help_requires_article_and_heading(self):
        frame = self.samples()
        self.assertFalse(guest.reader_help(frame))
        for y in (275, 330, 385):
            frame.colors[72, y] = (248, 247, 242)
            frame.colors[98, y] = (255, 255, 255)
        self.assertFalse(guest.reader_help(frame))
        frame.colors.update({(x, 263): (7, 93, 87) for x in range(115, 148)})
        self.assertTrue(guest.reader_help(frame))
        del frame.colors[98, 330]
        self.assertFalse(guest.reader_help(frame))

    def test_loading_needs_centered_label_and_unrendered_page(self):
        frame = self.samples()
        self.assertFalse(guest.preparing(frame))
        for point in ((622, 174), (180, 265), (620, 265)):
            frame.colors[point] = (248, 247, 242)
        self.assertFalse(guest.preparing(frame))
        frame.colors.update({(x, 300): (66, 98, 99) for x in range(390, 410)})
        self.assertTrue(guest.preparing(frame))
        frame.colors[622, 174] = (7, 93, 87)
        self.assertFalse(guest.preparing(frame))

    def test_rejects_geometry_alpha_missing_ink_and_stale_state(self):
        frame = self.samples()
        self.assertTrue(guest.atlas(frame, 696, False))
        self.assertFalse(guest.atlas(frame, 576, False))
        self.assertFalse(guest.atlas(frame, 696, True))
        self.assertFalse(guest.atlas(frame, 696, False, 40))
        frame.colors[622, 174] = 175, 64, 50
        self.assertFalse(guest.atlas(frame, 696, True))
        frame.colors[720, 92] = 175, 64, 50
        self.assertTrue(guest.atlas(frame, 696, True))
        for point in [(204, 259), (424, 307), (620, 283), (82, 147), (720, 92)]:
            with self.subTest(point=point):
                frame = self.samples()
                del frame.colors[point]
                self.assertFalse(guest.atlas(frame, 696, False))


if __name__ == '__main__':
    unittest.main()
