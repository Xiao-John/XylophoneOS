#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""External SDK trust, exact-byte admission and repository-owned sandbox tests."""
import copy
from dataclasses import replace
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import re
import shlex
import subprocess
import sys
import tarfile
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import archive_member_map as archive_map
import build_glibc_host_sdk as sdk
import host_archive


class admission_tests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        fixture_lock = self.root / 'config.json'
        fixture_lock.write_text(json.dumps({'literal_backslash_files': {}}))
        lock_patch = patch.object(sdk, 'LOCK', fixture_lock)
        lock_patch.start()
        self.addCleanup(lock_patch.stop)
        self.output = self.root / 'output'
        self.output.mkdir()
        self.tag = 'xos-sdk-glibc-preview-3'
        self.name = self.tag + '-linux-x86_64'
        self.stage = self.root / self.name
        (self.stage / 'rootfs/opt/xos/bin').mkdir(parents=True)
        (self.stage / 'rootfs/opt/xos/bin/xos-sdk-smoke').write_text('#!/bin/sh\nexit 1\n')
        self.canary = self.root / 'launcher-executed'
        (self.stage / 'xos-sdk').write_text('#!/bin/sh\ntouch "' + str(self.canary) + '"\n')
        (self.stage / 'xos-sdk').chmod(0o755)
        # Existing SDKs contain guest-absolute links; safe extraction stores
        # those links without following them on the host.
        (self.stage / 'rootfs/etc').mkdir()
        (self.stage / 'rootfs/etc/guest-link').symlink_to('/opt/xos')
        self.pack()
        source = self.output / (self.tag + '-sources.tar.zst')
        source.write_bytes(b'externally authenticated source bytes')
        self.package = {'tag': self.tag, 'source_commit': '1' * 40,
                        'profile_sha256': '2' * 64, 'system': {'build_id': 'fixture'},
                        'binding': {'sdk_tree_sha256': '3' * 64},
                        'archive': {'name': self.archive.name, 'sha256': sdk.sha(self.archive)},
                        'source_archive': {'name': source.name, 'sha256': sdk.sha(source)}}
        self.write_package()
        self.expected = {'expected_archive_sha256': self.package['archive']['sha256'],
                         'expected_source_archive_sha256': self.package['source_archive']['sha256'],
                         'expected_source_commit': self.package['source_commit']}

    def pack(self):
        (self.stage / 'file-manifest.json').write_text(json.dumps(sdk.tree(self.stage, exclude=('file-manifest.json',))))
        archive = self.root / 'candidate.tar'
        with tarfile.open(archive, 'w', format=tarfile.GNU_FORMAT) as stream:
            stream.add(self.stage, arcname=self.name)
        self.archive = self.output / (self.name + '.tar.zst')
        with self.archive.open('wb') as stream:
            subprocess.run([shutil.which('zstd', path=os.defpath), '-q', '-c', str(archive)],
                           stdout=stream, check=True)

    def write_package(self):
        (self.output / 'package.json').write_text(json.dumps(self.package))

    def consumer(self, command, **kwargs):
        self.assertEqual(Path(command[0]).name, 'bwrap')
        self.assertEqual(command[-1], '/opt/xos/bin/xos-sdk-smoke')
        self.assertEqual(kwargs['env'], {'PATH': os.defpath, 'LC_ALL': 'C'})
        self.assertEqual(kwargs['stdin'], subprocess.DEVNULL)
        for required in ('--unshare-user', '--unshare-pid', '--unshare-net',
                         '--unshare-ipc', '--unshare-uts', '--clearenv', '--new-session'):
            self.assertIn(required, command)
        self.assertEqual(command.count('--bind'), 1)
        self.assertEqual(command.count('--ro-bind'), 1)
        self.assertEqual(command.count('--proc'), 1)
        root = Path(command[command.index('--ro-bind') + 1])
        work = Path(command[command.index('--bind') + 1])
        self.assertEqual(root.name, 'rootfs')
        self.assertEqual(os.readlink(root / 'etc/guest-link'), '/opt/xos')
        self.assertEqual(list(work.iterdir()), [])
        result = {key: copy.deepcopy(self.package[key])
                  for key in ('source_commit', 'profile_sha256', 'system', 'binding')}
        result['status'] = 'passed'
        (work / 'sdk-smoke').mkdir()
        (work / 'sdk-smoke/qualification.json').write_text(json.dumps(result))
        return subprocess.CompletedProcess(command, 0)

    def test_authenticated_archive_uses_owned_sandbox_never_candidate_launcher(self):
        before = {p.name: sdk.sha(p) for p in self.output.iterdir()}
        with patch.object(sdk.subprocess, 'run', side_effect=self.consumer), \
                patch.dict(os.environ, {'LD_PRELOAD': '/poison', 'GH_TOKEN': 'secret',
                                        'HOME': '/private-home', 'AWS_SECRET_ACCESS_KEY': 'secret'}):
            package, result = sdk.qualify_archive(self.output, **self.expected)
        self.assertEqual(package, self.package)
        self.assertTrue(result['fresh_extraction_verified'])
        self.assertEqual(result['trust']['source_commit'], self.expected['expected_source_commit'])
        self.assertEqual(before, {p.name: sdk.sha(p) for p in self.output.iterdir()})
        self.assertFalse(self.canary.exists())

    @unittest.skipUnless(os.name == 'posix', 'literal backslashes are POSIX filenames')
    def test_linux_consumer_admits_only_exact_inherited_literal_bytes(self):
        name = r'rootfs/usr/lib/systemd/system/system-systemd\x2dmute\x2dconsole.slice'
        target = self.stage / name
        target.parent.mkdir(parents=True)
        target.write_bytes(b'pinned host bytes')
        expected = hashlib.sha256(target.read_bytes()).hexdigest()
        sdk.LOCK.write_text(json.dumps({'literal_backslash_files': {name: expected}}))

        def repack():
            self.pack()
            digest = sdk.sha(self.archive)
            self.expected['expected_archive_sha256'] = digest
            self.package['archive']['sha256'] = digest
            self.write_package()

        repack()
        with patch.object(sdk, 'sys', SimpleNamespace(platform='linux')), \
                patch.object(sdk.subprocess, 'run', side_effect=self.consumer) as run:
            sdk.qualify_archive(self.output, **self.expected)
            run.assert_called_once()

        target.write_bytes(b'candidate changed the inherited file')
        repack()
        with patch.object(sdk, 'sys', SimpleNamespace(platform='linux')), \
                patch.object(sdk.subprocess, 'run') as run:
            with self.assertRaisesRegex(ValueError, 'bytes differ'):
                sdk.qualify_archive(self.output, **self.expected)
            run.assert_not_called()

    def test_self_consistent_candidate_cannot_nominate_new_trust(self):
        (self.stage / 'rootfs/opt/xos/bin/xos-sdk-smoke').write_text('changed candidate')
        self.pack()
        self.package['archive']['sha256'] = sdk.sha(self.archive)
        self.write_package()
        with patch.object(sdk, 'extract_verified_tar') as extract, patch.object(sdk.subprocess, 'run') as run:
            with self.assertRaisesRegex(ValueError, 'independent trust input'):
                sdk.qualify_archive(self.output, **self.expected)
            extract.assert_not_called()
            run.assert_not_called()
        self.assertFalse(self.canary.exists())

    def test_actual_bytes_must_match_both_independent_digests_before_extract(self):
        for field in ('archive', 'source_archive'):
            with self.subTest(field=field):
                path = self.output / self.package[field]['name']
                original = path.read_bytes()
                path.write_bytes(original + b'tampered')
                with patch.object(sdk, 'extract_verified_tar') as extract, patch.object(sdk.subprocess, 'run') as run:
                    with self.assertRaisesRegex(ValueError, 'independent trust input'):
                        sdk.qualify_archive(self.output, **self.expected)
                    extract.assert_not_called()
                    run.assert_not_called()
                path.write_bytes(original)

    def test_source_identity_and_missing_trust_fail_before_execution(self):
        with patch.object(sdk.subprocess, 'run') as run:
            with self.assertRaises(TypeError):
                sdk.qualify_archive(self.output)
            with self.assertRaisesRegex(ValueError, 'independent source commit'):
                sdk.qualify_archive(self.output, **{**self.expected, 'expected_source_commit': '9' * 40})
            run.assert_not_called()

    def test_same_metadata_tampering_is_rejected_before_extract_or_execution(self):
        real_identity, real_pread = archive_map.file_identity, os.pread
        for field in ('archive', 'source_archive'):
            with self.subTest(field=field):
                path = self.output / self.package[field]['name']
                original = path.read_bytes()
                target = real_identity(path.stat())[:2]
                observations, changed = [], False
                def same_tick(info):
                    value = real_identity(info)[:3] + (0, 0)
                    if value[:2] == target:
                        observations.append(value)
                    return value
                def tamper_before_read(descriptor, count, offset):
                    nonlocal changed
                    if not changed and real_identity(os.fstat(descriptor))[:2] == target:
                        # Rewrite after open_regular's admission stat, retaining
                        # inode/size. Model a shared timestamp tick below.
                        with path.open('r+b') as stream:
                            stream.write(bytes([original[0] ^ 1]))
                        changed = True
                    return real_pread(descriptor, count, offset)
                try:
                    with patch.object(archive_map, 'file_identity', side_effect=same_tick), \
                            patch.object(host_archive, 'file_identity', side_effect=same_tick), \
                            patch.object(host_archive.os, 'pread', side_effect=tamper_before_read), \
                            patch.object(sdk, 'extract_verified_tar') as extract, \
                            patch.object(sdk.subprocess, 'run') as run:
                        with self.assertRaisesRegex(ValueError, 'independent trust input'):
                            sdk.qualify_archive(self.output, **self.expected)
                        extract.assert_not_called()
                        run.assert_not_called()
                    self.assertTrue(changed)
                    self.assertGreaterEqual(len(observations), 2)
                    self.assertTrue(all(value == observations[0] for value in observations))
                    self.assertFalse(self.canary.exists())
                    self.assertEqual(list(self.root.glob('.sdk-consumer-*')), [])
                finally:
                    path.write_bytes(original)

    def test_snapshot_survives_path_replacement_but_final_asset_drift_rejected(self):
        original = sdk.extract_verified_tar
        def replace(archive, *args, **kwargs):
            self.archive.write_bytes(b'replaced after admission')
            self.assertEqual(sdk.sha(archive), self.expected['expected_archive_sha256'])
            return original(archive, *args, **kwargs)
        with patch.object(sdk, 'extract_verified_tar', side_effect=replace), \
                patch.object(sdk.subprocess, 'run', side_effect=self.consumer):
            with self.assertRaisesRegex(ValueError, 'archive changed'):
                sdk.qualify_archive(self.output, **self.expected)

    def test_consumer_report_symlink_cannot_read_host_file(self):
        def symlink(command, **kwargs):
            work = Path(command[command.index('--bind') + 1])
            (work / 'sdk-smoke').symlink_to(self.output)
            return subprocess.CompletedProcess(command, 0)
        with patch.object(sdk.subprocess, 'run', side_effect=symlink):
            with self.assertRaisesRegex(ValueError, 'real directory'):
                sdk.qualify_archive(self.output, **self.expected)

    def test_sandbox_failure_has_no_launcher_fallback_or_success_report(self):
        with patch.object(sdk.subprocess, 'run', side_effect=subprocess.CalledProcessError(1, ['bwrap'])) as run:
            with self.assertRaises(subprocess.CalledProcessError):
                sdk.validate(self.output, **self.expected)
            self.assertEqual(run.call_count, 1)
        self.assertFalse(self.canary.exists())
        self.assertFalse((self.output / 'qualification.json').exists())


class snapshot_tests(unittest.TestCase):
    def test_same_metadata_mid_copy_tampering_removes_partial_snapshot(self):
        with tempfile.TemporaryDirectory() as temporary:
            source, destination = Path(temporary) / 'source', Path(temporary) / 'snapshot'
            data = b'a' * host_archive.chunk_bytes + b'b' * host_archive.chunk_bytes
            expected = hashlib.sha256(data).hexdigest()
            source.write_bytes(data)
            real_identity, real_pread = archive_map.file_identity, os.pread
            observations, offsets = [], []
            def same_tick(info):
                value = real_identity(info)[:3] + (0, 0)
                observations.append(value)
                return value
            def tamper_unread_tail(descriptor, count, offset):
                block = real_pread(descriptor, count, offset)
                offsets.append(offset)
                if offset == 0:
                    with source.open('r+b') as stream:
                        stream.seek(host_archive.chunk_bytes)
                        stream.write(b'c' * host_archive.chunk_bytes)
                return block
            with patch.object(archive_map, 'file_identity', side_effect=same_tick), \
                    patch.object(host_archive, 'file_identity', side_effect=same_tick), \
                    patch.object(host_archive.os, 'pread', side_effect=tamper_unread_tail):
                with self.assertRaisesRegex(ValueError, 'independent trust input'):
                    host_archive.verified_snapshot(source, destination, expected)
            self.assertEqual(offsets, [0, host_archive.chunk_bytes])
            self.assertEqual(len(observations), 2)
            self.assertEqual(observations[0], observations[1])
            self.assertFalse(destination.exists())
            # The same admission primitive still accepts the independently
            # expected bytes; a failed attempt does not poison the destination.
            source.write_bytes(data)
            self.assertEqual(host_archive.verified_snapshot(source, destination, expected), destination)
            self.assertEqual(destination.read_bytes(), data)


class extraction_tests(unittest.TestCase):
    def extract(self, entries, limits=host_archive.extraction_limits(), **options):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        root = Path(self.temp.name)
        archive = root / 'input.tar.gz'
        with tarfile.open(archive, 'w:gz') as stream:
            for name, kind, data in entries:
                member = tarfile.TarInfo(name)
                member.type = kind
                if kind == tarfile.REGTYPE:
                    member.size = len(data)
                    stream.addfile(member, io.BytesIO(data))
                else:
                    member.linkname = data
                    stream.addfile(member)
        return host_archive.extract_verified_tar(archive, root, 'sdk', compression='gz', limits=limits, **options)

    def test_parent_traversal_and_absolute_members_rejected(self):
        for name in ('../escaped', '/escaped', 'sdk/../escaped', 'another/file'):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'expected root'):
                self.extract([(name, tarfile.REGTYPE, b'cannot escape')])

    def test_symlink_parent_hardlink_escape_devices_and_duplicates_rejected(self):
        cases = [
            [('sdk/parent', tarfile.SYMTYPE, '/tmp'), ('sdk/parent/file', tarfile.REGTYPE, b'no')],
            [('sdk/file', tarfile.LNKTYPE, '../outside')],
            [('sdk/device', tarfile.CHRTYPE, '')],
            [('sdk/file', tarfile.REGTYPE, b'a'), ('sdk/file', tarfile.REGTYPE, b'b')],
        ]
        for entries in cases:
            with self.subTest(entries=entries), self.assertRaises(ValueError):
                self.extract(entries)

    @unittest.skipUnless(os.name == 'posix', 'literal backslashes are POSIX filenames')
    def test_literal_backslash_exception_is_raw_exact_regular_and_opt_in(self):
        name = r'rootfs/usr/lib/systemd/system/system-systemd\x2dmute\x2dconsole.slice'
        regular = ('sdk/' + name, tarfile.REGTYPE, b'locked base bytes')
        with self.assertRaisesRegex(ValueError, 'expected root'):
            self.extract([regular])
        allowed = {'literal_backslash_files': {name: hashlib.sha256(regular[2]).hexdigest()}}
        root = self.extract([regular], **allowed)
        self.assertEqual((root / name).read_bytes(), b'locked base bytes')
        with self.assertRaisesRegex(ValueError, 'bytes differ'):
            self.extract([('sdk/' + name, tarfile.REGTYPE, b'changed bytes')], **allowed)
        with self.assertRaisesRegex(ValueError, 'filename is missing'):
            self.extract([('sdk/somewhere', tarfile.REGTYPE, b'other')], **allowed)
        for member in [
            ('sdk/./' + name, tarfile.REGTYPE, b'no'),
            ('another/' + name, tarfile.REGTYPE, b'no'),
            ('sdk/' + name + '.other', tarfile.REGTYPE, b'no'),
            ('sdk/' + name, tarfile.SYMTYPE, 'somewhere'),
            ('sdk/hardlink', tarfile.LNKTYPE, 'sdk/' + name),
        ]:
            with self.subTest(member=member), self.assertRaisesRegex(ValueError, 'expected root'):
                self.extract([member], **allowed)

    def test_regular_files_long_names_and_internal_hardlinks_remain_compatible(self):
        name = 'sdk/' + 'long-directory/' * 12 + 'file'
        root = self.extract([(name, tarfile.REGTYPE, b'payload'),
                             ('sdk/link', tarfile.LNKTYPE, name)])
        self.assertEqual((root / 'link').read_bytes(), b'payload')
        self.assertEqual((root / 'link').stat().st_ino, (root.parent / name).stat().st_ino)

    def test_tar_file_count_expansion_name_and_extended_header_budgets(self):
        entries = [('sdk/a', tarfile.REGTYPE, b'ab'), ('sdk/b', tarfile.REGTYPE, b'cd')]
        for limits in (replace(host_archive.extraction_limits(), members=1),
                       replace(host_archive.extraction_limits(), file_bytes=1),
                       replace(host_archive.extraction_limits(), total_bytes=3),
                       replace(host_archive.extraction_limits(), name_bytes=4),
                       replace(host_archive.extraction_limits(), total_name_bytes=9)):
            with self.subTest(limits=limits), self.assertRaises(ValueError):
                self.extract(entries, limits)
        # A declared extended-header size is checked before tarfile allocates
        # or parses its body, even when a compressed attacker input is tiny.
        header = tarfile.TarInfo('sdk/pax')
        header.type = tarfile.XHDTYPE
        header.size = host_archive.chunk_bytes + 1
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / 'oversized.tar'
            path.write_bytes(header.tobuf() + b'\0' * 1024)
            with self.assertRaisesRegex(ValueError, 'extended header exceeds'):
                with tarfile.open(path, mode='r|', tarinfo=host_archive.bounded_tarinfo):
                    pass


class sandbox_runtime_tests(unittest.TestCase):
    def unavailable(self, reason):
        if os.environ.get('XOS_REQUIRE_SANDBOX') == '1':
            self.fail('required sandbox integration cannot run: ' + reason)
        self.skipTest(reason + '; production qualification fails closed')

    def test_host_canary_env_network_and_readonly_root_are_isolated(self):
        ldd = shutil.which('ldd', path=os.defpath)
        readlink = shutil.which('readlink', path=os.defpath)
        if not ldd or not readlink or not shutil.which('bwrap', path=os.defpath):
            self.unavailable('host ldd/readlink/bwrap unavailable')
        with tempfile.TemporaryDirectory() as temporary:
            base = Path(temporary)
            root = base / 'sdk/rootfs'
            work = base / 'work'
            for directory in (root / 'opt/xos/bin', root / 'proc', root / 'dev', root / 'tmp', root / 'work', work):
                directory.mkdir(parents=True, exist_ok=True)
            def install_host_program(source, guest_path):
                # Only known host programs, never a candidate executable, are
                # passed to ldd. Copy their resolved shared objects/interpreter
                # into an otherwise empty rootfs; no host root mount is used.
                target = root / guest_path.lstrip('/')
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(source, target)
                dependencies = subprocess.check_output([ldd, str(source)],
                    text=True, env=host_archive.host_environment)
                self.assertNotIn('not found', dependencies)
                for line in dependencies.splitlines():
                    match = re.search(r'(?:=>\s+)?(/[^\s]+)\s+\(', line)
                    if match:
                        dependency = Path(match.group(1))
                        destination = root / str(dependency).lstrip('/')
                        destination.parent.mkdir(parents=True, exist_ok=True)
                        shutil.copy2(dependency, destination)
            install_host_program('/bin/sh', '/bin/sh')
            install_host_program(readlink, '/bin/readlink')
            canary = base / 'host-private'
            canary.write_text('must not be visible')
            (root / 'readonly').write_text('must not be writable')
            network = os.readlink('/proc/self/ns/net')
            probe = root / 'opt/xos/bin/xos-sdk-smoke'
            probe.write_text('#!/bin/sh\nset -eu\n'
                '[ -z "${GH_TOKEN-}${AWS_SECRET_ACCESS_KEY-}${LD_PRELOAD-}" ] || exit 11\n'
                '[ ! -e ' + shlex.quote(str(canary)) + ' ] || exit 12\n'
                'if (printf bad > /readonly) 2>/dev/null; then exit 13; fi\n'
                '[ -c /dev/null ] && [ -r /proc/self/status ] || exit 14\n'
                '[ "$(/bin/readlink /proc/self/ns/net)" != ' + shlex.quote(network) + ' ] || exit 15\n'
                'printf isolated > /work/isolated\n')
            probe.chmod(0o755)
            # Parent is deliberately credentialed. The actual production env
            # and exact sandbox argv, not a handwritten test sandbox, are used.
            with patch.dict(os.environ, {'GH_TOKEN': 'test-secret', 'AWS_SECRET_ACCESS_KEY': 'test-secret'}):
                result = subprocess.run(sdk.consumer_command(base / 'sdk', work),
                                        env=host_archive.host_environment, stdin=subprocess.DEVNULL,
                                        capture_output=True, text=True, timeout=15)
            if result.returncode and result.stderr.startswith('bwrap:') and any(message in result.stderr for message in
                    ('No permissions to create new namespace', 'Operation not permitted',
                     'Creating new namespace failed', 'setting up uid map')):
                self.unavailable('kernel denied bubblewrap namespaces: ' + result.stderr.strip())
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual((work / 'isolated').read_text(), 'isolated')
            self.assertEqual(canary.read_text(), 'must not be visible')
            self.assertEqual((root / 'readonly').read_text(), 'must not be writable')


if __name__ == '__main__':
    unittest.main()
