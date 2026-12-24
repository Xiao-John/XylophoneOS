# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Host checks for the isolated loopback Vim guest admission and request pins."""
import copy
from pathlib import Path
import struct
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import vim_ghcr_fixture_guest as fixture
from release_xypm_ghcr import layout
from xypm_format import PackageError, canonical, load_json, pack_package, sha_file
from xypm_ghcr_provenance_host import digest, write_json


class vim_fixture_tests(unittest.TestCase):
    def setUp(self):
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        system = root / 'system'
        system.mkdir()
        args = self.args = SimpleNamespace(
            fixture=root, system=system, sdk=root / 'sdk', profile=root / 'profile.json',
            xypm=root / 'xypm.elf', xypm_receipt=root / 'receipt.json', xpk=root / 'vim.xpk',
            image=system / 'xos-install.iso', catalog=root / 'catalog.json', ca=root / 'ca.bin',
            output=root / 'output', port=8443, package=['vim'], expected=None,
            offline_lifecycle_only=False, full_lifecycle=False)
        args.image.write_bytes(b'synthetic ISO')
        args.xypm.write_bytes(b'synthetic installer')
        args.ca.write_bytes(struct.pack('<8sIIQQ', b'XOSTRUST', 1, 1, 7, 0) + b'synthetic CA')
        sdk = {'inputs': {'source': 'a' * 64}, 'source_sha256': 'b' * 64,
               'source_verification_report_sha256': 'c' * 64}
        write_json(args.sdk / 'manifest.json', sdk)
        sdk_hash = sha_file(args.sdk / 'manifest.json')
        write_json(args.profile, {'id': fixture.named.PROFILE, 'features': [],
                                  'sdk_binding': {'sdk_manifest_sha256': sdk_hash}})
        self.enterContext(patch.object(fixture, 'verify_profile', return_value={'status': 'synthetic'}))
        self.enterContext(patch.object(fixture, 'glibc_inputs', return_value=sdk['inputs']))
        sources = {name: digest(name.encode()) for name in (
            'src/user/programs/xypm.cpp', 'src/user/programs/xypm_ghcr.cpp', 'src/ports/native_tls/build_probe.py')}
        self.enterContext(patch('build_xypm_ghcr_candidate.system_inputs', return_value=sources))
        write_json(args.xypm_receipt, {
            'status': 'linked', 'profile': fixture.named.PROFILE, 'xypm_installer': True,
            'network_wire_version': 2, 'xypm_fixture_port': args.port, 'elf_sha256': sha_file(args.xypm),
            'sdk_manifest_sha256': sdk_hash, 'glibc_source_sha256': sdk['source_sha256'],
            'glibc_verification_sha256': sdk['source_verification_report_sha256'], 'inputs': sources,
            'archive_sha256': load_json(fixture.ROOT / 'src/ports/native_tls/source_lock.json')['archive_sha256']})
        receipt = 'usr/share/vim/build_receipt.json'
        license_path = 'usr/share/vim/LICENSE'
        data = {receipt: canonical({'package': 'thirdparty.vim', 'profile_sha256': sha_file(args.profile),
                                   'vim_build': {'sdk_manifest_sha256': sdk_hash}}), license_path: b'fixture'}
        entries = []
        for name, content in data.items():
            path = root / 'payload' / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
            entries.append({'path': name, 'type': 'file', 'role': 'data', 'size': len(content),
                            'sha256': digest(content)})
        pack_package(root / 'payload', {
            'format_version': 1, 'id': 'thirdparty.vim', 'upstream_version': '9.1', 'revision': 1,
            'target_profile': fixture.named.PROFILE, 'required_features': [], 'runtime_dependencies': [],
            'files': entries, 'licenses': [license_path], 'source': 'host fixture',
            'build_receipt': {'path': receipt, 'sha256': digest(data[receipt])}}, args.xpk)
        pin = layout(root / 'vim.oci', args.xpk, 'xos/fixture')[7:]
        self.catalog = {'registry_ip': '10.0.2.2', 'blob_ip': '10.0.2.2', 'ca_generation': 7,
                        'ca_sha256': sha_file(args.ca), 'packages': {'vim': {'repository': 'xos/fixture',
                        'manifest_sha256': pin, 'xpk_sha256': sha_file(args.xpk)}}}
        write_json(args.catalog, self.catalog)
        write_json(root / 'network.json', {'revision': 2, 'pci_instance': 3, 'resolver': '10.0.2.3',
                   'egress': [{'cidr': '10.0.2.2/32', 'protocol': 'tcp', 'ports': [args.port, args.port]}]})
        network = fixture.load_static_profile(root / 'network.json')
        fixture.write_egress_header(network['egress'], system / 'net_lwip/include')
        write_json(system / 'net_lwip_inputs.json', {'static_profile': network})
        (system / 'xypm_ghcr_catalog.hpp').write_text(fixture.header(self.catalog))
        artifacts = {p.name: {'sha256': sha_file(p), 'bytes': p.stat().st_size} for p in system.iterdir() if p.is_file()}
        write_json(system / 'manifest.json', {'sources': sources, 'artifacts': artifacts, 'build_id': 'synthetic',
                   'xypm_ghcr_catalog': self.catalog, 'xypm_ghcr_catalog_sha256': sha_file(args.catalog),
                   'xypm_ghcr_catalog_header': 'xypm_ghcr_catalog.hpp'})

    def test_identity_and_exact_request_targets(self):
        receipt = fixture.fixture_identity(self.args)
        self.assertEqual(receipt['port'], self.args.port)
        self.assertEqual(receipt['xpk_sha256'], sha_file(self.args.xpk))
        self.assertNotIn('candidate', receipt)
        requests = fixture.requests_for(receipt)
        self.assertEqual(list(requests), ['token', 'manifest', 'blob'])
        self.assertEqual(requests['token'], b'GET /token?service=ghcr.io&scope=repository:xos/fixture:pull HTTP/1.0')
        for phase, key in (('manifest', 'manifest_sha256'), ('blob', 'xpk_sha256')):
            self.assertEqual(requests[phase], f'GET /v2/xos/fixture/{phase}s/sha256:{receipt[key]} HTTP/1.0'.encode())

    def test_catalog_and_ca_require_loopback_and_immutable_pins(self):
        for key, value in (('registry_ip', '10.0.2.3'), ('blob_ip', '192.0.2.1'), ('ca_generation', 8),
                           ('ca_sha256', 'a' * 64), ('repository', 'other/fixture'), ('channel', 'stable'),
                           ('xpk_sha256', 'f' * 64), ('packages', {})):
            catalog = copy.deepcopy(self.catalog)
            target = catalog if key in catalog else catalog['packages']['vim']
            target[key] = value
            write_json(self.args.catalog, catalog)
            with self.subTest(key=key), self.assertRaises(PackageError):
                fixture.registry_inputs(self.args)

    def test_rehashed_oci_layer_must_match_selected_package_and_length(self):
        item = self.catalog['packages']['vim']
        blobs = self.args.fixture / 'vim.oci/blobs/sha256'
        original = load_json(blobs / item['manifest_sha256'])
        for key, value in (('size', self.args.xpk.stat().st_size + 512), ('digest', 'sha256:' + '1' * 64)):
            manifest = copy.deepcopy(original)
            manifest['layers'][0][key] = value
            item['manifest_sha256'] = digest(canonical(manifest))
            write_json(blobs / item['manifest_sha256'], manifest)
            write_json(self.args.catalog, self.catalog)
            with self.subTest(key=key), self.assertRaisesRegex(PackageError, 'OCI layer'):
                fixture.registry_inputs(self.args)

    def test_installer_receipt_requires_matching_fixture_port_binary_and_sdk(self):
        receipt = load_json(self.args.xypm_receipt)
        for key, value in (('xypm_fixture_port', 443), ('xypm_fixture_port', None), ('xypm_installer', False),
                           ('elf_sha256', 'd' * 64), ('sdk_manifest_sha256', 'e' * 64), ('inputs', {}),
                           ('profile', 'other'), ('trust_fixture_sha256', 'a' * 64)):
            write_json(self.args.xypm_receipt, {**receipt, key: value})
            with self.subTest(key=key, value=value), self.assertRaisesRegex(PackageError, 'installer receipt'):
                fixture.fixture_identity(self.args)

    def test_file_substitution_and_wider_egress_are_rejected(self):
        args = self.args
        for path in (args.xpk, args.image, args.ca, args.profile, args.system / 'xypm_ghcr_catalog.hpp',
                     args.system / 'net_lwip/include/xos_net_egress_profile.hpp'):
            original = path.read_bytes()
            path.write_bytes(original + b' ')
            with self.subTest(path=path.name), self.assertRaises(PackageError):
                fixture.fixture_identity(args)
            path.write_bytes(original)
        network = load_json(args.fixture / 'network.json')
        network['egress'][0]['ports'][1] += 1
        write_json(args.fixture / 'network.json', network)
        with self.assertRaisesRegex(PackageError, 'egress'):
            fixture.fixture_identity(args)

    def test_fixture_cli_reuses_named_guest_with_isolated_identity(self):
        args = self.args
        argv = [part for name in ('fixture', 'system', 'sdk', 'profile', 'xypm', 'output', 'port')
                for part in ('--' + name, str(getattr(args, name)))]
        argv.extend(['--package', str(args.xpk)])
        with patch.object(fixture.ssl, 'SSLContext'), patch.object(fixture.socket, 'socket') as listener, \
                patch.object(fixture.threading, 'Thread') as thread, patch.object(fixture.named, 'run_guest') as run:
            worker = thread.return_value
            worker.ident = None

            def guest(selected, *, identity, loopback_fixture):
                self.assertEqual(selected, args)
                self.assertTrue(loopback_fixture)
                self.assertEqual(identity(selected), fixture.fixture_identity(args))
                worker.start.assert_called_once_with()
                worker.ident = 1
                worker.is_alive.return_value = False
                identity(selected)

            run.side_effect = guest
            with self.assertRaisesRegex(PackageError, 'controlled named install failed'):
                fixture.main(argv)
        listener.return_value.__enter__.return_value.bind.assert_called_once_with(('127.0.0.1', args.port))
        run.assert_called_once()

    def test_named_guest_rejects_non_vim_fixture_and_separates_the_report(self):
        args = self.args
        args.package = ['jq']
        with self.assertRaisesRegex(PackageError, 'Vim-only'):
            fixture.named.run_guest(args, identity=fixture.fixture_identity, loopback_fixture=True)
        args.package = ['vim']
        with patch.object(fixture.named, 'create_fat32', side_effect=RuntimeError('stop before boot')), \
                self.assertRaisesRegex(RuntimeError, 'stop before boot'):
            fixture.named.run_guest(args, identity=fixture.fixture_identity, loopback_fixture=True)
        report = load_json(args.output / 'report.json')
        self.assertEqual(report['qualification_scope'], 'vim_loopback_fixture')
        self.assertEqual(report['status'], 'failed')
        self.assertEqual(report['inputs_before'], fixture.fixture_identity(args))


if __name__ == '__main__':
    unittest.main()
