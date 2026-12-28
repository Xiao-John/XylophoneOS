#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the pre-boot input gate independently of WebCore and QEMU."""

import json
from pathlib import Path
import re
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

import webkit_local_page_guest as guest


class receipt_tests(unittest.TestCase):
    def test_scripted_fixture_allowlist(self):
        policy = (guest.PORT / 'page/offline_page_strategy.hpp').read_text()
        self.assertEqual(re.findall(r'actual != "([a-f0-9]{64})"_s', policy),
                         [guest.digest(guest.FIXTURES / name) for name in ('local_page.html', 'viewport.html')])

    def setUp(self):
        temporary = TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.kit = Path(temporary.name)
        (self.kit / 'sdk').mkdir()
        self.probe = self.kit / 'input'
        self.probe.write_bytes(b'identity test only')
        (self.kit / 'sdk/manifest.json').write_text('{}')
        (self.kit / 'profile.json').write_text('{}')
        self.target = {
            'status': 'linked',
            'link_exit': 0,
            'elf_sha256': guest.digest(self.probe),
            'fixture_sha256': guest.digest(guest.FIXTURES / 'local_page.cpp'),
            'page_owner_sha256': guest.digest(guest.PORT / 'threading/page_owner.hpp'),
            'offline_page_strategy_sha256': guest.digest(guest.PORT / 'page/offline_page_strategy.hpp'),
            'html_sha256': guest.digest(guest.FIXTURES / 'local_page.html'),
            'sdk_manifest_sha256': guest.digest(self.kit / 'sdk/manifest.json'),
            'sdk_profile_sha256': guest.digest(self.kit / 'profile.json'),
            'source_lock_sha256': guest.digest(guest.PORT / 'source_lock.json'),
            'software_lock_sha256': guest.digest(guest.PORT / 'page/source_lock.json'),
            'builder_sha256': guest.digest(guest.PORT / 'page/link_local_page.py'),
            'compiler_recipe_sha256': guest.digest(guest.PORT / 'page/compile_webcore.py'),
            'compiler_wrapper_sha256': guest.digest(guest.PORT / 'icu/xos-compiler'),
            'archive_receipt_sha256': guest.digest(guest.ARCHIVE_RECEIPT),
        }

    def verify(self):
        return guest.verify_link(self.target, self.probe, self.kit, guest.ARCHIVE_RECEIPT)

    def test_reject_missing_or_divergent_bindings(self):
        for name in self.verify():
            with self.subTest(name=name):
                saved = self.target.pop(name)
                with self.assertRaisesRegex(ValueError, name):
                    self.verify()
                self.target[name] = '0' * 64
                with self.assertRaisesRegex(ValueError, name):
                    self.verify()
                self.target[name] = saved

    def test_reject_changed_encoder_libraries_before_staging(self):
        record = json.loads(guest.ARCHIVE_RECEIPT.read_bytes())
        record['configuration']['skia_encoders'] = True
        libraries = {name: {'sha256': name} for name in guest.link.target_dependencies(True)}
        record['libraries'] = libraries
        archive = self.kit / 'archive.json'
        archive.write_text(json.dumps(record))
        self.target['archive_receipt_sha256'] = guest.digest(archive)
        self.target['archives'] = {**record['archives'], **libraries}
        guest.verify_link(self.target, self.probe, self.kit, archive)
        self.target['archives']['libwebpmux.a'] = {'sha256': 'different'}
        with self.assertRaisesRegex(ValueError, 'Page libraries'):
            guest.verify_link(self.target, self.probe, self.kit, archive)
        del self.target['archives']['libwebpmux.a']
        with self.assertRaisesRegex(ValueError, 'Page libraries'):
            guest.verify_link(self.target, self.probe, self.kit, archive)

    def test_reject_incomplete_link_before_reading_payload(self):
        self.probe.unlink()
        for status, code in [('linked', 1), ('link_failed', 0), ('verification_failed', 0)]:
            self.target.update(status=status, link_exit=code)
            with self.assertRaisesRegex(ValueError, 'did not complete'):
                self.verify()

    def test_reject_unrecorded_patch_or_platform_change(self):
        base = json.loads((guest.PORT / 'source_lock.json').read_bytes())
        software = json.loads((guest.PORT / 'page/source_lock.json').read_bytes())
        real_digest = guest.digest
        for name in (next(iter(base['patches'])), next(iter(base['platform_sources'])),
                     software['patches'][-1]['path']):
            def modified_digest(path):
                return '0' * 64 if path == guest.PORT / name else real_digest(path)
            with patch.object(guest, 'digest', modified_digest), self.subTest(name=name):
                with self.assertRaisesRegex(ValueError, 'source input changed'):
                    self.verify()


if __name__ == '__main__':
    unittest.main()
