# SPDX-License-Identifier: Apache-2.0
"""Host-only capsule/receipt admission; synthetic data is never guest qualification."""
from contextlib import contextmanager
import copy
import hashlib
import io
import json
import os
from pathlib import Path
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import build_xypm_ghcr_candidate as candidate
from xypm_format import PackageError, canonical, pack_package, sha_file
from xypm_ghcr_catalog import header


def digest(data):
    return hashlib.sha256(data).hexdigest()


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(canonical(value))


class synthetic_candidate:
    """Reusable real-format data fixture, with no valid target SDK or executable."""
    source_commit = '1' * 40
    revision = 7

    def __init__(self, directory):
        self.directory = Path(directory)
        self.repository = self.directory / 'repository'
        self.bundle = self.directory / 'candidate'
        self.repository.mkdir(parents=True)
        self.bundle.mkdir()
        for name in ('Makefile', 'VERSION', 'LICENSE', 'NOTICE', 'src/ports/glibc/fixture.c',
                     'scripts/fixture.py', 'tests/fixture.py', 'config/fixture.json',
                     'licenses/fixture.txt', '.github/workflows/fixture.yml'):
            path = self.repository / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('synthetic host fixture\n')
        self.locks = {}
        for port in candidate.PORTS:
            path = self.repository / 'src/ports' / port
            path.mkdir(parents=True)
            (path / 'build.py').write_text('# synthetic recipe ' + port + '\n')
            self.locks[port] = {'version': '1.0', 'archive': port + '.tar.gz', 'sha256': digest(port.encode())}
            write_json(path / 'source_lock.json', self.locks[port])
        write_json(self.repository / 'src/ports/native_tls/source_lock.json', {'archive_sha256': 'a' * 64})
        self.sdk_inputs = {'src/ports/glibc/fixture.c': sha_file(self.repository / 'src/ports/glibc/fixture.c')}

    def populate(self):
        artifacts = {'user.ld': b'synthetic linker script\n', 'usr/lib/libc.a': b'synthetic, not linkable\n'}
        artifact_hashes = {name: digest(data) for name, data in artifacts.items()}
        evidence = canonical({'scope': 'synthetic authentication metadata; no upstream verification claimed'})
        authentication = {'report_sha256': digest(evidence), 'archive_sha256': 'b' * 64,
                          'verification_files': {'source_verification/report.json': digest(evidence)}}
        self.sdk_manifest = {'inputs': self.sdk_inputs, 'artifacts': artifact_hashes,
                             'source_verification_report_sha256': digest(evidence), 'source_sha256': 'b' * 64}
        self.sdk_files = {'manifest.json': canonical(self.sdk_manifest),
                          'source_verification/report.json': evidence,
                          **{'sysroot/' + name: data for name, data in artifacts.items()}}
        tree = digest(canonical(artifact_hashes))
        self.profile = {'id': candidate.PROFILE, 'runtime_family': 'glibc', 'features': [],
                        'sdk_tree_sha256': [tree],
                        'sdk_binding': {'sdk_manifest_sha256': digest(self.sdk_files['manifest.json']),
                                        'sdk_tree_sha256': tree, 'source_authentication': authentication}}
        write_json(self.bundle / 'profile.json', self.profile)
        candidate.write_capsule(self.bundle / 'sdk.tar', self.sdk_files)
        for name in ('xypm.elf', 'ca.bin', 'lwip.tar.xz', 'sources.tar.gz'):
            (self.bundle / name).write_bytes(('synthetic data only: ' + name).encode())
        inputs = candidate.repository_inputs()
        self.installer_receipt = {'status': 'linked', 'profile': candidate.PROFILE, 'xypm_installer': True,
            'network_wire_version': 2, 'elf_sha256': sha_file(self.bundle / 'xypm.elf'),
            'sdk_manifest_sha256': self.profile['sdk_binding']['sdk_manifest_sha256'],
            'glibc_source_sha256': self.sdk_manifest['source_sha256'],
            'glibc_verification_sha256': authentication['report_sha256'],
            'test_root_header_sha256': None, 'inputs': inputs, 'archive_sha256': 'a' * 64}
        write_json(self.bundle / 'installer-receipt.json', self.installer_receipt)
        for port in candidate.PORTS:
            self.pack_port(port)
        write_json(self.bundle / 'source.json', {'schema': 1, 'source_commit': self.source_commit,
            'release_revision': self.revision, 'inputs': inputs,
            'upstream_inputs': {'lwip-2.2.1.tar.xz': sha_file(self.bundle / 'lwip.tar.xz')},
            'host_sdk_archive_sha256': candidate.load(candidate.LOCK)['base_sha256'],
            'cmake_archive_sha256': candidate.CMAKE_SHA256})
        self.refresh_sums()

    def pack_port(self, port, embedded_change=None):
        lock = self.locks[port]
        receipt = {'format_version': 1, 'package_id': 'thirdparty.' + port,
            'upstream_version': lock['version'], 'revision': self.revision,
            'status': 'cross_built_guest_not_run',
            'recipe_sha256': sha_file(self.repository / 'src/ports' / port / 'build.py'),
            'input': {'archive': lock['archive'], 'sha256': lock['sha256']},
            'sdk': {'runtime_family': 'glibc', 'target_profile': candidate.PROFILE,
                    'sdk_manifest_sha256': self.profile['sdk_binding']['sdk_manifest_sha256'],
                    'sdk_tree_sha256': self.profile['sdk_binding']['sdk_tree_sha256']}}
        embedded = copy.deepcopy(receipt)
        if embedded_change:
            embedded_change(embedded)
        tree = self.directory / ('payload-' + port)
        relative = 'usr/share/' + port
        receipt_name = relative + '/build_receipt.json'
        contents = {receipt_name: canonical(embedded), relative + '/LICENSE': b'fixture license\n'}
        files = []
        for name, data in contents.items():
            destination = tree / name
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(data)
            files.append({'path': name, 'type': 'file', 'role': 'data', 'size': len(data), 'sha256': digest(data)})
        manifest = {'format_version': 1, 'id': receipt['package_id'], 'upstream_version': lock['version'],
                    'revision': self.revision, 'target_profile': candidate.PROFILE,
                    'required_features': [], 'runtime_dependencies': [], 'files': files,
                    'licenses': [relative + '/LICENSE'],
                    'build_receipt': {'path': receipt_name, 'sha256': digest(contents[receipt_name])},
                    'source': 'synthetic receipt fixture; no target execution'}
        package = self.bundle / (port + '.xpk')
        package.unlink(missing_ok=True)
        result = pack_package(tree, manifest, package)
        final = {**receipt, 'status': 'packed_guest_not_run',
                 'outputs': {'xpk': 'thirdparty.' + port + '-1.0.xpk', 'sha256': result['sha256']}}
        write_json(self.bundle / (port + '-receipt.json'), final)

    def refresh_sums(self):
        names = sorted(candidate.BUNDLE_MEMBERS - {'SHA256SUMS'})
        (self.bundle / 'SHA256SUMS').write_text(''.join(f'{sha_file(self.bundle / name)}  {name}\n' for name in names))

    def catalog(self, *, channel=False):
        return {'registry_ip': '192.0.2.1', 'blob_ip': '192.0.2.2', 'ca_generation': 1,
                'ca_sha256': sha_file(self.bundle / 'ca.bin'),
                'packages': {port: {'repository': 'owner/xypm-' + port,
                    **({'channel': 'stable-glibc-four-ports-v1'} if channel else
                       {'manifest_sha256': digest(('manifest ' + port).encode()),
                        'xpk_sha256': sha_file(self.bundle / (port + '.xpk'))})} for port in candidate.PORTS}}

    def make_system(self, path, catalog=None):
        path = Path(path)
        path.mkdir(parents=True)
        catalog = self.catalog() if catalog is None else catalog
        contents = {'xos-install.iso': b'synthetic ISO ' + canonical(catalog), 'kernel.elf': b'synthetic kernel',
                    'xypm_ghcr_catalog.hpp': header(catalog).encode()}
        for name, data in contents.items():
            (path / name).write_bytes(data)
        manifest = {'sources': candidate.system_inputs(), 'build_id': digest(canonical(catalog))[:16],
                    'xypm_ghcr_catalog': catalog, 'xypm_ghcr_catalog_sha256': digest(canonical(catalog)),
                    'xypm_ghcr_catalog_header': 'xypm_ghcr_catalog.hpp',
                    'artifacts': {name: {'bytes': len(data), 'sha256': digest(data)} for name, data in contents.items()}}
        write_json(path / 'manifest.json', manifest)
        return path

    def make_report(self, system, catalog=None, *, expected_catalog=None, full_lifecycle=True, names=None):
        catalog = self.catalog() if catalog is None else catalog
        expected_catalog = catalog if expected_catalog is None else expected_catalog
        identity = candidate.verify_bundle(self.bundle, self.source_commit)
        system_identity = candidate.verify_system(system)
        sdk_binding = {'status': 'candidate_binding_verified', 'runtime_family': 'glibc',
                       'profile_id': self.profile['id'], 'profile_sha256': digest(canonical(self.profile)),
                       'sdk_tree_sha256': self.profile['sdk_binding']['sdk_tree_sha256'], 'guest_qualification': 'not_run'}
        before = {'schema': 1, 'source_commit': self.source_commit, 'candidate': identity,
                  'system': system_identity, 'sdk_binding': sdk_binding,
                  'catalog_sha256': digest(canonical(catalog)),
                  'expected_catalog_sha256': digest(canonical(expected_catalog))}
        context = {'profile': candidate.PROFILE, 'profile_sha256': identity['files']['profile.json'],
                   'image_sha256': system_identity['image_sha256'], 'xypm_sha256': identity['files']['xypm.elf']}
        names = list(candidate.PORTS) if names is None else names
        packages = {name: {**expected_catalog['packages'][name], 'installed': True, 'cold_boot_verified': True} for name in names}
        lifecycle = {name: {'status': 'passed', 'package': 'thirdparty.' + name,
                           'checks': ['install', 'recover', 'removed'],
                           'xpk_sha256': packages[name]['xpk_sha256'], **context} for name in names} if full_lifecycle else {}
        return {'status': 'passed', 'scope': 'synthetic metadata fixture only; never executed',
                'qualification_scope': 'full_lifecycle_and_named_install' if full_lifecycle else 'named_install_and_cold_read',
                'inputs_before': before, 'inputs_after': copy.deepcopy(before), **context,
                'ca_sha256': identity['files']['ca.bin'], 'catalog_sha256': before['catalog_sha256'],
                'packages': packages, 'full_lifecycle': full_lifecycle, 'lifecycle': lifecycle}


@contextmanager
def candidate_fixture(directory):
    fixture = synthetic_candidate(directory)
    with patch.object(candidate, 'ROOT', fixture.repository), \
         patch.object(candidate, 'glibc_inputs', return_value=fixture.sdk_inputs):
        fixture.populate()
        yield fixture


class capsule_tests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='xos-capsule-host-')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.archive = self.root / 'capsule.tar'

    def write_tar(self, entries):
        with tarfile.open(self.archive, 'w', format=tarfile.USTAR_FORMAT) as output:
            for info, data in entries:
                if isinstance(info, str):
                    info = tarfile.TarInfo(info)
                    info.size = len(data)
                output.addfile(info, io.BytesIO(data))

    def test_regular_roundtrip_and_failed_extraction_cleanup(self):
        candidate.write_capsule(self.archive, {'manifest.json': b'{}', 'nested/data': b'payload'})
        output = self.root / 'unpacked'
        result = candidate.capsule_inventory(self.archive, candidate.SDK_LIMIT, output)
        self.assertEqual(result['sha256'], sha_file(self.archive))
        self.assertEqual((output / 'nested/data').read_bytes(), b'payload')
        self.write_tar([('good', b'ok'), ('../escape', b'bad')])
        failed = self.root / 'failed'
        with self.assertRaises(PackageError):
            candidate.capsule_inventory(self.archive, candidate.SDK_LIMIT, failed)
        self.assertFalse(failed.exists())
        self.assertFalse((self.root / 'escape').exists())

    def test_unsafe_paths_and_duplicate_members(self):
        for name in ('../escape', '/escape', 'nested/../escape', './file', 'nested//file', 'a\\b'):
            with self.subTest(path=name):
                self.write_tar([(name, b'bad')])
                with self.assertRaises(PackageError):
                    candidate.capsule_inventory(self.archive, candidate.SDK_LIMIT)
        self.write_tar([('same', b'a'), ('same', b'b')])
        with self.assertRaises(PackageError):
            candidate.capsule_inventory(self.archive, candidate.SDK_LIMIT)

    def test_nonregular_and_extension_headers_rejected(self):
        for kind in (tarfile.DIRTYPE, tarfile.SYMTYPE, tarfile.LNKTYPE, tarfile.FIFOTYPE,
                     tarfile.CHRTYPE, tarfile.XHDTYPE, tarfile.GNUTYPE_LONGNAME, tarfile.GNUTYPE_SPARSE):
            with self.subTest(kind=kind):
                info = tarfile.TarInfo('entry'); info.type = kind
                self.write_tar([(info, b'')])
                with self.assertRaises(PackageError):
                    candidate.capsule_inventory(self.archive, candidate.SDK_LIMIT)

    def test_size_metadata_and_count_budgets(self):
        self.write_tar([('entry', b'a')])
        with self.assertRaises(PackageError):
            candidate.capsule_inventory(self.archive, self.archive.stat().st_size - 512)
        self.write_tar([('manifest.json', b' ' * (candidate.MAX_MANIFEST + 1))])
        with self.assertRaises(PackageError):
            candidate.capsule_inventory(self.archive, candidate.SDK_LIMIT)
        self.write_tar([('one', b'a'), ('two', b'b')])
        with patch.object(candidate, 'MEMBER_LIMIT', 1), self.assertRaises(PackageError):
            candidate.capsule_inventory(self.archive, candidate.SDK_LIMIT)

    def test_nonzero_padding_trailer_and_truncation(self):
        self.write_tar([('entry', b'a')]); original = self.archive.read_bytes()
        for data in (original[:513] + b'x' + original[514:], original[:-1] + b'x', original[:1024]):
            with self.subTest(size=len(data)):
                self.archive.write_bytes(data)
                with self.assertRaises(PackageError):
                    candidate.capsule_inventory(self.archive, candidate.SDK_LIMIT)

    def test_symlink_input_and_existing_output_rejected(self):
        self.write_tar([('entry', b'a')])
        link = self.root / 'link.tar'; link.symlink_to(self.archive)
        with self.assertRaises(OSError):
            candidate.capsule_inventory(link, candidate.SDK_LIMIT)
        output = self.root / 'existing'; output.mkdir(); (output / 'keep').write_bytes(b'keep')
        with self.assertRaises(FileExistsError):
            candidate.capsule_inventory(self.archive, candidate.SDK_LIMIT, output)
        self.assertEqual((output / 'keep').read_bytes(), b'keep')

    def test_same_size_source_change_during_inspection_rejected(self):
        self.write_tar([('entry', b'a')]); original = self.archive.read_bytes()
        parse = tarfile.TarInfo.frombuf
        def mutate(*args, **kwargs):
            self.archive.write_bytes(original)
            stamp = self.archive.stat()
            os.utime(self.archive, ns=(stamp.st_atime_ns, stamp.st_mtime_ns + 1_000_000_000))
            return parse(*args, **kwargs)
        with patch.object(tarfile.TarInfo, 'frombuf', side_effect=mutate), self.assertRaisesRegex(PackageError, 'changed during'):
            candidate.capsule_inventory(self.archive, candidate.SDK_LIMIT)


class provenance_tests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='xos-provenance-host-')
        self.addCleanup(self.temporary.cleanup)
        self.context = candidate_fixture(Path(self.temporary.name))
        self.fixture = self.context.__enter__()
        self.addCleanup(self.context.__exit__, None, None, None)

    def verify(self):
        return candidate.verify_bundle(self.fixture.bundle, self.fixture.source_commit)

    def test_complete_candidate_and_renamed_xpks(self):
        result = self.verify()
        self.assertEqual(result['source_commit'], self.fixture.source_commit)
        for port in candidate.PORTS:
            receipt = json.loads((self.fixture.bundle / (port + '-receipt.json')).read_bytes())
            self.assertNotEqual(receipt['outputs']['xpk'], port + '.xpk')

    def test_added_and_changed_source_inputs_rejected(self):
        path = self.fixture.repository / '.github/workflows/extra.yml'
        path.write_text('new input')
        with self.assertRaisesRegex(PackageError, 'source identity'):
            self.verify()
        path.unlink()
        (self.fixture.repository / 'src/ports/glibc/fixture.c').write_text('changed input')
        with self.assertRaisesRegex(PackageError, 'source identity'):
            self.verify()

    def test_sdk_missing_extra_and_stale_inputs_rejected(self):
        for mode in ('missing', 'extra', 'stale'):
            with self.subTest(mode=mode):
                files = dict(self.fixture.sdk_files)
                profile = copy.deepcopy(self.fixture.profile)
                if mode == 'missing': files.pop('sysroot/usr/lib/libc.a')
                if mode == 'extra': files['sysroot/unbound.h'] = b'extra'
                if mode == 'stale':
                    metadata = copy.deepcopy(self.fixture.sdk_manifest); metadata['inputs'] = {}
                    files['manifest.json'] = canonical(metadata)
                    profile['sdk_binding']['sdk_manifest_sha256'] = digest(files['manifest.json'])
                archive = self.fixture.directory / (mode + '.tar')
                candidate.write_capsule(archive, files)
                with self.assertRaises(PackageError):
                    candidate.verify_sdk_capsule(archive, profile)

    def test_installer_wrong_elf_and_source_receipt_rejected(self):
        for key, value in [('elf_sha256', '0' * 64), ('inputs', {'src/ports/glibc/fixture.c': '0' * 64})]:
            with self.subTest(field=key):
                receipt = {**self.fixture.installer_receipt, key: value}
                write_json(self.fixture.bundle / 'installer-receipt.json', receipt)
                self.fixture.refresh_sums()
                with self.assertRaises(PackageError): self.verify()

    def test_authentic_xpk_with_conflicting_embedded_receipt_rejected(self):
        self.fixture.pack_port('zstd', lambda receipt: receipt.update(revision=99))
        self.fixture.refresh_sums()
        with self.assertRaisesRegex(PackageError, 'embedded and final'):
            self.verify()

    def test_system_pack_unpack_and_qualified_report_binding(self):
        system = self.fixture.make_system(self.fixture.directory / 'system')
        archive = self.fixture.directory / 'system.tar'
        candidate.pack_system(system, archive, self.fixture.source_commit)
        unpacked = self.fixture.directory / 'unpacked-system'
        candidate.unpack_system(archive, unpacked, self.fixture.source_commit)
        self.assertEqual(candidate.verify_system(system), candidate.verify_system(unpacked))
        report = self.fixture.make_report(system)
        path = self.fixture.directory / 'report.json'; write_json(path, report)
        self.assertEqual(candidate.verify_guest_report(path, self.fixture.bundle, system / 'manifest.json',
                                                     self.fixture.source_commit), report)

    def test_system_reserved_artifacts_and_false_byte_size_rejected(self):
        system = self.fixture.make_system(self.fixture.directory / 'system')
        path = system / 'manifest.json'; original = json.loads(path.read_bytes())
        for name in ('manifest.json', 'system-binding.json'):
            with self.subTest(reserved=name):
                manifest = copy.deepcopy(original)
                manifest['artifacts'][name] = {'bytes': 0, 'sha256': '0' * 64}
                write_json(path, manifest)
                with self.assertRaisesRegex(PackageError, 'reserved'):
                    candidate.verify_system(system)
                raw = canonical(manifest)
                artifacts = {key: item['sha256'] for key, item in manifest['artifacts'].items()}
                binding = {'schema': 1, 'source_commit': self.fixture.source_commit,
                           'manifest_sha256': digest(raw), 'build_id': manifest['build_id'],
                           'image_sha256': artifacts['xos-install.iso'], 'artifacts': artifacts}
                members = {key: (system / key).read_bytes() for key in original['artifacts']}
                members.update({'manifest.json': raw, 'system-binding.json': canonical(binding)})
                archive = self.fixture.directory / (name + '.tar')
                candidate.write_capsule(archive, members)
                with self.assertRaisesRegex(PackageError, 'reserved'):
                    candidate.verify_system_archive(archive, self.fixture.source_commit)
        original['artifacts']['xos-install.iso']['bytes'] += 1
        write_json(path, original)
        with self.assertRaisesRegex(PackageError, 'artifact differs'):
            candidate.verify_system(system)

    def test_system_artifact_change_during_pack_rejected(self):
        system = self.fixture.make_system(self.fixture.directory / 'system')
        original = candidate.write_capsule
        def change_then_pack(output, files):
            image = system / 'xos-install.iso'
            image.write_bytes(image.read_bytes() + b'changed')
            return original(output, files)
        with patch.object(candidate, 'write_capsule', side_effect=change_then_pack), \
             self.assertRaisesRegex(PackageError, 'capsule artifacts differ'):
            candidate.pack_system(system, self.fixture.directory / 'changed-system.tar', self.fixture.source_commit)


if __name__ == '__main__':
    unittest.main()
