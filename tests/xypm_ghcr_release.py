# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Test deterministic XPK OCI layout and the named-install publication gate."""
import argparse
import hashlib
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import MagicMock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import release_xypm_ghcr as release
import build_xypm_ghcr_candidate as candidate
import xypm_vim_candidate as vim
from xypm_vim_candidate import vim_build_environment
from xypm_format import PackageError, canonical, load_json, sha_file


class ReleaseTests(unittest.TestCase):
    def test_vim_candidate_stops_when_gcc_source_authentication_fails(self):
        calls = []

        def run(*command, **kwargs):
            calls.append(command)
            if 'scripts/verify_gcc_shared_source.py' in command:
                raise RuntimeError('fixture signature rejected')

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            with patch.object(vim.subprocess, 'check_output', return_value='16.2.0\n'):
                with self.assertRaisesRegex(RuntimeError, 'signature rejected'):
                    vim.build_vim(root, root / 'sdk', root / 'profile.json', root / 'inputs',
                                  root / 'candidate', run)
            self.assertFalse(any('src/ports/vim/package.py' in command for command in calls))
            self.assertFalse((Path(directory) / 'candidate/vim.xpk').exists())

    def test_vim_source_bundle_prepares_locked_gcc_and_signature(self):
        with tempfile.TemporaryDirectory() as directory:
            with patch.object(candidate.subprocess, 'check_output', side_effect=['1' * 40, b'']), \
                    patch.object(candidate, 'repository_inputs', return_value={}), \
                    patch.object(candidate.subprocess, 'run'), \
                    patch.object(candidate.tarfile, 'open', return_value=MagicMock()), \
                    patch.object(candidate, 'download') as download, \
                    patch.object(candidate.shutil, 'copyfile'):
                candidate.prepare(Path(directory) / 'inputs', '1' * 40, vim_only=True)
            requested = {(call.args[1].name, call.args[2]) for call in download.call_args_list}
            gcc = load_json(Path('src/ports/gcc/source_lock.json'))
            auth = load_json(Path('src/ports/gcc/shared_source_auth.json'))
            self.assertIn((gcc['source_archive'], gcc['sha256']), requested)
            self.assertIn((gcc['source_archive'] + '.sig', auth['signature_sha256']), requested)
            self.assertIn(('gnu-keyring.gpg', auth['keyring_sha256']), requested)

    def test_source_capture_rejects_uncommitted_inputs_before_download(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / 'candidate'
            with patch.object(candidate.subprocess, 'check_output', side_effect=['1' * 40, b'src/ports/vim/new.py']) as status, \
                    patch.object(candidate, 'run') as run, patch.object(candidate, 'download') as download:
                with self.assertRaisesRegex(ValueError, 'untracked source inputs'):
                    candidate.prepare(output, '1' * 40, vim_only=True)
                download.assert_not_called()
                self.assertFalse(output.exists())
            self.assertIn('--others', status.call_args.args[0])
            for folder in ('licenses', 'scripts', 'src', 'tests', '.github'):
                self.assertIn(folder, status.call_args.args[0])
                self.assertIn(folder, run.call_args.args)

    def test_manual_candidate_is_separate_from_the_four_port_handoff(self):
        self.assertEqual(candidate.BUNDLE_MEMBERS - candidate.COMMON_MEMBERS,
                         {name + suffix for name in release.PORTS for suffix in ('.xpk', '-receipt.json')})
        self.assertEqual(candidate.VIM_MEMBERS - candidate.COMMON_MEMBERS, vim.MEMBERS)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in candidate.VIM_MEMBERS:
                (root / name).touch()
            with self.assertRaisesRegex(PackageError, 'member set differs'):
                candidate.verify_bundle(root, '1' * 40)
            with self.assertRaisesRegex(PackageError, 'checksum set differs'):
                candidate.verify_bundle(root, '1' * 40, vim_only=True)
            (root / 'handoff.json').touch()
            with self.assertRaisesRegex(PackageError, 'member set differs'):
                candidate.verify_bundle(root, '1' * 40, vim_only=True)

    def test_build_rejects_different_candidate_selection_before_sdk(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'prepared-source.json').write_bytes(canonical({'source_commit': '1' * 40, 'inputs': {}}))
            with patch.object(candidate, 'repository_inputs', return_value={}), patch.object(candidate, 'run') as run:
                with self.assertRaisesRegex(PackageError, 'candidate selection'):
                    candidate.inside(root, 1, '1' * 40, vim_only=True)
                run.assert_not_called()

    def test_vim_candidate_clears_inherited_build_selectors(self):
        inherited = {'PATH': '/fixture/bin', 'XOS_RELEASE_REVISION': '6', 'CFLAGS': '-wrong',
                     'CPATH': '/host/include', 'ac_cv_func_mkdtemp': 'yes',
                     'vim_cv_tgetent': 'host', 'NCURSES_CFLAGS': '-wrong',
                     'CONFIG_SITE': '/host/site', 'MAKEFLAGS': '-e', 'PYTHONPATH': '/host/python',
                     'TERMINFO': '/host/terminfo', 'LIBS': '-lhost', 'SOURCE_DATE_EPOCH': '1'}
        cleaned = vim_build_environment(inherited)
        for name in ('CFLAGS', 'CPATH', 'ac_cv_func_mkdtemp', 'vim_cv_tgetent', 'NCURSES_CFLAGS',
                     'MAKEFLAGS', 'PYTHONPATH', 'TERMINFO', 'LIBS'):
            self.assertNotIn(name, cleaned)
        self.assertEqual(cleaned['CONFIG_SITE'], '/dev/null')
        self.assertEqual(cleaned['LC_ALL'], 'C')
        self.assertEqual(cleaned['SOURCE_DATE_EPOCH'], '1704210671')
        self.assertEqual(cleaned['PATH'], '/fixture/bin')
        self.assertEqual(cleaned['XOS_RELEASE_REVISION'], '6')

    def test_port_selection_preserves_existing_release_and_rejects_duplicates(self):
        self.assertEqual(release.selected_ports(argparse.Namespace(port=None)), ('jq', 'lua', 'lz4', 'zstd'))
        self.assertEqual(release.selected_ports(argparse.Namespace(port=['vim'])), ('vim',))
        for names in (['vim', 'vim'], ['vim', 'jq'], ['jq']):
            with self.subTest(names=names), self.assertRaises(PackageError):
                release.selected_ports(argparse.Namespace(port=names))

    def test_open_vim_distribution_review_blocks_stage_before_network(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            args = argparse.Namespace(bundle=root, output=root / 'out', owner='owner',
                                      source_url='https://example.test', ca_generation=1, port=['vim'])
            with patch.object(release, 'anonymous') as anonymous:
                with self.assertRaisesRegex(PackageError, 'distribution review is incomplete'):
                    release.stage(args)
                anonymous.assert_not_called()
            args.report = root / 'report.json'
            args.image = root / 'image.iso'
            with patch.object(release, 'oras') as oras:
                with self.assertRaisesRegex(PackageError, 'distribution review is incomplete'):
                    release.promote(args)
                oras.assert_not_called()

    def test_vim_distribution_review_is_bound_to_candidate_bytes(self):
        with tempfile.TemporaryDirectory() as directory:
            bundle = Path(directory)
            package = bundle / 'vim.xpk'
            sources = bundle / 'sources.tar.gz'
            package.write_bytes(b'reviewed package')
            sources.write_bytes(b'reviewed source materials')
            for name in ('profile.json', 'xypm.elf', 'ca.bin', 'lwip.tar.xz'):
                (bundle / name).write_bytes(name.encode())
            sums = bundle / 'SHA256SUMS'
            sums.write_text(''.join(f'{sha_file(path)}  {path.name}\n'
                                    for path in sorted(bundle.iterdir()) if path != sums))
            item = {'id': 'vim_runtime_ncurses_release_review', 'status': 'not_applicable',
                    'reason': 'fixture review completed', 'qualified_xpk_sha256': sha_file(package),
                    'qualified_sources_sha256': sha_file(sources), 'qualified_bundle_sha256': sha_file(sums)}
            with patch.object(release, 'load_json', return_value={'items': [item]}):
                release.require_distribution_review(('vim',), bundle)
                (bundle / 'xypm.elf').write_bytes(b'changed installer')
                with self.assertRaisesRegex(PackageError, 'bundle file differs from checksums'):
                    release.require_distribution_review(('vim',), bundle)
                args = argparse.Namespace(bundle=bundle, output=bundle / 'out', port=['vim'])
                with patch.object(release, 'anonymous') as anonymous, patch.object(release, 'oras') as oras:
                    for action in (release.stage, release.promote):
                        with self.assertRaisesRegex(PackageError, 'bundle file differs from checksums'):
                            action(args)
                    anonymous.assert_not_called()
                    oras.assert_not_called()
                (bundle / 'xypm.elf').write_bytes(b'xypm.elf')
                original_sums = sums.read_bytes()
                for suffix in (b'bad checksum entry\n', original_sums.splitlines(keepends=True)[0],
                               b'0' * 64 + b'  ../outside\n'):
                    sums.write_bytes(original_sums + suffix)
                    item['qualified_bundle_sha256'] = sha_file(sums)
                    with self.assertRaisesRegex(PackageError, 'invalid Vim bundle checksum list'):
                        release.require_distribution_review(('vim',), bundle)
                sums.write_bytes(original_sums)
                item['qualified_bundle_sha256'] = sha_file(sums)
                sources.write_bytes(b'different sources')
                with self.assertRaisesRegex(PackageError, 'source bundle differs from distribution review'):
                    release.require_distribution_review(('vim',), bundle)
                args = argparse.Namespace(bundle=bundle, output=bundle / 'out', port=['vim'])
                with patch.object(release, 'anonymous') as anonymous, patch.object(release, 'oras') as oras:
                    for action in (release.stage, release.promote):
                        with self.assertRaisesRegex(PackageError, 'source bundle differs from distribution review'):
                            action(args)
                    anonymous.assert_not_called()
                    oras.assert_not_called()
                sources.write_bytes(b'reviewed source materials')
                package.write_bytes(b'different package')
                with self.assertRaisesRegex(PackageError, 'differs from distribution review'):
                    release.require_distribution_review(('vim',), bundle)
                args = argparse.Namespace(bundle=bundle, output=bundle / 'out', port=['vim'])
                with patch.object(release, 'anonymous') as anonymous, patch.object(release, 'oras') as oras:
                    for action in (release.stage, release.promote):
                        with self.assertRaisesRegex(PackageError, 'differs from distribution review'):
                            action(args)
                    anonymous.assert_not_called()
                    oras.assert_not_called()
                item.pop('qualified_xpk_sha256')
                with self.assertRaisesRegex(PackageError, 'differs from distribution review'):
                    release.require_distribution_review(('vim',), bundle)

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
                self.assertEqual(sum(call.args[0] == 'tag' for call in oras.call_args_list), 2 * len(release.PORTS))


if __name__ == '__main__':
    unittest.main()
