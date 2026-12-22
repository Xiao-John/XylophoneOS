# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Test deterministic XPK OCI layout and the named-install publication gate."""
import argparse
import hashlib
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import release_xypm_ghcr as release
from xypm_format import PackageError, canonical, load_json, sha_file


class ReleaseTests(unittest.TestCase):
    def test_layout_has_stable_digest_and_one_xpk_layer(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            xpk = root / 'test.xpk'
            xpk.write_bytes(b'XPK fixture')
            first = release.layout(root / 'one', xpk, 'https://github.com/owner/repo')
            second = release.layout(root / 'two', xpk, 'https://github.com/owner/repo')
            self.assertEqual(first, second)
            manifest = root / 'one/blobs/sha256' / first[7:]
            self.assertEqual(sha_file(manifest), first[7:])
            data = load_json(manifest)
            self.assertEqual(data['layers'][0]['digest'], 'sha256:' + sha_file(xpk))
            self.assertEqual(data['layers'][0]['mediaType'], release.XPK)

    def test_promotion_requires_cold_boot_and_preserves_existing_versions(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            profile = root / 'profile.json'
            installer = root / 'xypm.elf'
            image = root / 'xos.iso'
            for file in (profile, installer, image):
                file.write_bytes(file.name.encode())
            args = argparse.Namespace(bundle=root, output=root, report=root / 'report.json', image=image)
            manifest = b'tested manifest'
            digest = hashlib.sha256(manifest).hexdigest()
            packages = {p: {'repository': 'owner/xypm-' + p,
                            'manifest_sha256': digest, 'xpk_sha256': 'b' * 64}
                        for p in release.PORTS}
            catalog = root / 'catalog.json'
            catalog.write_bytes(canonical({'registry_ip': '192.0.2.1', 'blob_ip': '192.0.2.2',
                                           'ca_generation': 1, 'ca_sha256': 'a' * 64,
                                           'packages': packages}))
            (root / 'versions.json').write_bytes(canonical({p: '1.0-r0' for p in packages}))
            report = {'status': 'passed', 'catalog_sha256': sha_file(catalog),
                      'image_sha256': sha_file(image), 'profile_sha256': sha_file(profile),
                      'xypm_sha256': sha_file(installer),
                      'packages': {p: {**pins, 'installed': True, 'cold_boot_verified': True}
                                   for p, pins in packages.items()}}
            report['packages']['zstd']['cold_boot_verified'] = False
            args.report.write_bytes(canonical(report))
            with patch.object(release, 'oras', return_value=b'') as oras:
                with self.assertRaisesRegex(PackageError, 'unqualified package'):
                    release.promote(args)
                self.assertFalse(any(call.args[0] == 'tag' for call in oras.call_args_list))

            report['packages']['zstd']['cold_boot_verified'] = True
            args.report.write_bytes(canonical(report))
            with patch.object(release, 'oras', return_value=b'1.0-r0\n') as oras, \
                    patch.object(release, 'anonymous_manifest', return_value=b'different manifest'):
                with self.assertRaisesRegex(PackageError, 'version tag already differs'):
                    release.promote(args)
                self.assertFalse(any(call.args[0] == 'tag' for call in oras.call_args_list))

            with patch.object(release, 'oras', return_value=b'') as oras, \
                    patch.object(release, 'anonymous_manifest', return_value=manifest):
                release.promote(args)
                self.assertEqual(sum(call.args[0] == 'tag' for call in oras.call_args_list), 8)


if __name__ == '__main__':
    unittest.main()
