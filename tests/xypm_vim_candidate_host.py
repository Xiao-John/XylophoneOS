# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise Vim admission using a synthetic SDK capsule and a real-format XPK."""
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import build_xypm_ghcr_candidate as candidate
import xypm_vim_candidate as vim
from seed_preflight_cases import make_elf
from xypm_ghcr_provenance_host import candidate_fixture, digest, write_json
from xypm_format import PackageError, canonical, load_json, pack_package, sha_file


class vim_candidate_tests(unittest.TestCase):
    def setUp(self):
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        fixture = self.enterContext(candidate_fixture(root / 'fixture'))
        bundle = self.bundle = fixture.bundle
        self.commit = fixture.source_commit
        for name in candidate.BUNDLE_MEMBERS - candidate.COMMON_MEMBERS:
            (bundle / name).unlink()
        for name in ('gcc/shared_source_auth.json', 'gcc/source_lock.json', 'vim/source_lock.json', 'vim/build_probe.py'):
            destination = fixture.repository / 'src/ports' / name
            destination.parent.mkdir(exist_ok=True)
            shutil.copyfile(vim.ROOT / 'src/ports' / name, destination)
        source = load_json(bundle / 'source.json')
        source.update(vim_only=True, inputs=candidate.repository_inputs())
        source['upstream_inputs'].update({entry['archive']: entry['sha256'] for entry in vim.upstream_locks()})
        write_json(bundle / 'source.json', source)
        inputs = source['inputs']
        # Update every dependent record to use the same synthetic SDK tools.
        objcopy = digest(b'objcopy')
        fixture.sdk_manifest['tools'] = {'x86_64-elf-objcopy': {'sha256': objcopy}}
        fixture.sdk_files['manifest.json'] = canonical(fixture.sdk_manifest)
        sdk_digest = digest(fixture.sdk_files['manifest.json'])
        (bundle / 'sdk.tar').unlink()
        candidate.write_capsule(bundle / 'sdk.tar', fixture.sdk_files)
        fixture.profile['sdk_binding']['sdk_manifest_sha256'] = sdk_digest
        write_json(bundle / 'profile.json', fixture.profile)
        write_json(bundle / 'installer-receipt.json', {**fixture.installer_receipt, 'sdk_manifest_sha256': sdk_digest})
        profile = sha_file(bundle / 'profile.json')
        gcc = load_json(vim.ROOT / 'src/ports/gcc/shared_source_auth.json')
        write_json(bundle / 'vim-gcc-source-verification.json', {
            **gcc, 'status': 'upstream_signature_verified', 'gpgv_exit': 0,
            'source_lock_sha256': inputs['src/ports/gcc/source_lock.json'],
            'authentication_lock_sha256': inputs['src/ports/gcc/shared_source_auth.json']})
        write_json(bundle / 'vim-build-environment.json', {
            'source_date_epoch': int(vim.VIM_SOURCE_DATE_EPOCH), 'locale': 'C', 'configure_site': 'disabled',
            'inherited_build_selectors': 'removed'})
        ncurses = source['upstream_inputs']['ncurses-6.5.tar.gz']
        library, term = digest(b'libncursesw'), digest(b'terminfo')
        write_json(bundle / 'ncurses-receipt.json', {
            'source_sha256': ncurses, 'archive_sha256': library, 'runtime_family': 'glibc',
            'archive_valid': True, 'inputs_unchanged': True, 'sdk_profile_sha256': profile})
        ncurses_report = sha_file(bundle / 'ncurses-receipt.json')
        write_json(bundle / 'terminfo-receipt.json', {
            'status': 'built_guest_not_run', 'entry': 'x/xterm', 'entry_sha256': term,
            'target_report_sha256': ncurses_report, 'source_sha256': ncurses, 'target_library_sha256': library})
        lock = load_json(vim.ROOT / 'src/ports/vim/source_lock.json')
        executable = make_elf()
        receipt = {
            'status': 'cross_linked_guest_not_run', 'source_commit': lock['commit'], 'modified_by': 'XylophoneOS',
            'sdk_manifest_sha256': sdk_digest, 'source_sha256': lock['codeload_sha256'], 'profile_sha256': profile,
            'build_recipe_sha256': inputs['src/ports/vim/build_probe.py'], 'ncurses_sha256': library,
            'source_lock_sha256': inputs['src/ports/vim/source_lock.json'], 'runtime_files': 2,
            'runtime_guest_path': '/usr/share/vim/vim91',
            'runtime_tree_sha256': digest(b'doc/help\0' + bytes.fromhex(digest(b'help')) +
                                          b'doc.txt\0' + bytes.fromhex(digest(b'text')))}
        write_json(bundle / 'vim-receipt.json', receipt)
        embedded = {
            'package': 'thirdparty.vim', 'revision': fixture.revision, 'vim_build': receipt,
            'vim_build_receipt_sha256': sha_file(bundle / 'vim-receipt.json'), 'ncurses_report_sha256': ncurses_report,
            'terminfo_receipt_sha256': sha_file(bundle / 'terminfo-receipt.json'), 'ncurses_source_sha256': ncurses,
            'terminfo_sha256': term, 'ncurses_archive_sha256': library, 'public_elf_sha256': digest(executable),
            'profile_sha256': profile, 'objcopy_sha256': objcopy}
        path = 'usr/share/vim/build_receipt.json'
        data = {path: canonical(embedded), 'usr/bin/vim': executable, 'usr/share/terminfo/x/xterm': b'terminfo',
                'usr/share/vim/vim91/doc/help': b'help', 'usr/share/vim/vim91/doc.txt': b'text',
                'usr/share/vim/LICENSE': b'fixture license'}
        entries = []
        for name, content in data.items():
            dest = root / 'payload' / name
            dest.parent.mkdir(exist_ok=True, parents=True)
            dest.write_bytes(content)
            entries.append({'path': name, 'type': 'file', 'size': len(content), 'sha256': digest(content),
                            'role': 'executable' if name == 'usr/bin/vim' else 'data'})
        manifest = {'format_version': 1, 'id': 'thirdparty.vim', 'upstream_version': lock['version'],
                    'revision': fixture.revision, 'target_profile': candidate.PROFILE,
                    'required_features': [], 'runtime_dependencies': [], 'files': entries,
                    'licenses': ['usr/share/vim/LICENSE'], 'build_receipt': {'path': path, 'sha256': digest(data[path])},
                    'source': 'synthetic fixture only'}
        pack_package(root / 'payload', manifest, bundle / 'vim.xpk')
        write_json(bundle / 'vim-runtime-source-check.json', {
            'status': 'passed', 'source_sha256': lock['codeload_sha256'],
            'xpk_sha256': sha_file(bundle / 'vim.xpk'), 'runtime_files': 2})

    def verify(self):
        names = sorted(candidate.VIM_MEMBERS - {'SHA256SUMS'})
        (self.bundle / 'SHA256SUMS').write_text(''.join(f'{sha_file(self.bundle / n)}  {n}\n' for n in names))
        return candidate.verify_bundle(self.bundle, self.commit, vim_only=True)

    def test_manually_selected_candidate_and_four_port_gate(self):
        self.assertEqual(self.verify()['files']['vim.xpk'], sha_file(self.bundle / 'vim.xpk'))
        with self.assertRaisesRegex(PackageError, 'member set differs'):
            candidate.verify_bundle(self.bundle, self.commit)

    def test_rehashing_modified_receipts_does_not_authorize_them(self):
        for file, key, value in (('source', 'vim_only', False), ('source', 'release_revision', 42),
                                 ('vim-gcc-source-verification', 'gpgv_exit', 1),
                                 ('vim-receipt', 'source_commit', '1' * 40),
                                 ('vim-build-environment', 'source_date_epoch', 0),
                                 ('ncurses-receipt', 'archive_valid', False), ('terminfo-receipt', 'entry', 'invalid'),
                                 ('vim-runtime-source-check', 'runtime_files', 1),
                                 ('installer-receipt', 'xypm_installer', False)):
            path = self.bundle / (file + '.json')
            original = path.read_bytes()
            with self.subTest(file=file, key=key), self.assertRaises(PackageError):
                write_json(path, {**load_json(path), key: value})
                self.verify()
            path.write_bytes(original)


if __name__ == '__main__':
    unittest.main()
