#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise a digest-pinned Vim install using a loopback TLS fixture and test-only installer."""
import argparse
import hashlib
from pathlib import Path
import socket
import ssl
import struct
import sys
import tempfile
import threading
from types import SimpleNamespace

import xypm_ghcr_named_guest as named

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from build_glibc_sdk import inputs as glibc_inputs
from build_xypm_ghcr_candidate import verify_system
from lwip_service_build import load_static_profile, write_egress_header
from xypm_format import MAX_MANIFEST, load_json, require, sha_file, strict_json, verify_package
from xypm_ghcr import xpk_layer
from xypm_ghcr_catalog import header, load_catalog
from xypm_sdk_profile import verify_profile


def registry_inputs(args):
    require(1024 <= args.port <= 65535, 'fixture requires an unprivileged TCP port')
    catalog = load_catalog(args.catalog)
    require(catalog['registry_ip'] == catalog['blob_ip'] == '10.0.2.2'
            and set(catalog['packages']) == {'vim'}
            and catalog['packages']['vim']['repository'] == 'xos/fixture',
            'fixture requires only Vim at the QEMU loopback gateway')
    with args.ca.open('rb') as stream:
        prefix = stream.read(32)
    require(len(prefix) == 32 and sha_file(args.ca) == catalog['ca_sha256'], 'fixture CA digest differs')
    magic, version, count, generation, reserved = struct.unpack('<8sIIQQ', prefix)
    require(magic == b'XOSTRUST' and version == 1 and 0 < count <= 256 and reserved == 0
            and generation == catalog['ca_generation'], 'fixture CA header or generation differs')
    item = catalog['packages']['vim']
    path = args.fixture / 'vim.oci/blobs/sha256' / item['manifest_sha256']
    with path.open('rb') as stream:
        manifest = stream.read(MAX_MANIFEST + 1)
    require(hashlib.sha256(manifest).hexdigest() == item['manifest_sha256'], 'OCI manifest digest differs')
    require(xpk_layer(manifest) == ('sha256:' + item['xpk_sha256'], args.xpk.stat().st_size),
            'OCI layer differs from pinned Vim package or size')
    return catalog, manifest


def fixture_identity(args):
    catalog, _ = registry_inputs(args)
    item = catalog['packages']['vim']
    network = load_static_profile(args.fixture / 'network.json')
    require(network.get('egress') == [{'cidr': '10.0.2.2/32', 'protocol': 'tcp', 'ports': [args.port, args.port]}],
            'fixture egress must allow only the selected loopback port')
    system = verify_system(args.system)
    manifest = load_json(args.system / 'manifest.json')
    require(args.image.resolve() == (args.system / 'xos-install.iso').resolve()
            and manifest.get('xypm_ghcr_catalog') == catalog
            and manifest.get('xypm_ghcr_catalog_sha256') == sha_file(args.catalog)
            and manifest.get('xypm_ghcr_catalog_header') == 'xypm_ghcr_catalog.hpp'
            and 'xypm_ghcr_catalog.hpp' in system['artifacts']
            and (args.system / 'xypm_ghcr_catalog.hpp').read_bytes() == header(catalog).encode(),
            'system image or catalog differs from the fixture')
    require('net_lwip_inputs.json' in system['artifacts']
            and load_json(args.system / 'net_lwip_inputs.json').get('static_profile') == network,
            'system network profile differs from the fixture')
    with tempfile.TemporaryDirectory(prefix='xos-fixture-profile-') as folder:
        write_egress_header(network['egress'], Path(folder))
        require((Path(folder) / 'xos_net_egress_profile.hpp').read_bytes() ==
                (args.system / 'net_lwip/include/xos_net_egress_profile.hpp').read_bytes(),
                'system egress header differs from the fixture')

    profile = load_json(args.profile)
    require(profile.get('id') == named.PROFILE, 'fixture profile differs')
    binding = verify_profile(profile, 'glibc', args.sdk)
    sdk = load_json(args.sdk / 'manifest.json')
    sdk_hash = sha_file(args.sdk / 'manifest.json')
    require(sdk['inputs'] == glibc_inputs() and sdk_hash == profile['sdk_binding']['sdk_manifest_sha256'],
            'fixture SDK differs from current sources or profile')
    receipt = load_json(args.xypm_receipt)
    inputs = receipt.get('inputs')
    require(receipt.get('status') == 'linked' and receipt.get('profile') == profile['id']
            and receipt.get('xypm_installer') is True and receipt.get('network_wire_version') == 2
            and receipt.get('xypm_fixture_port') == args.port and receipt.get('elf_sha256') == sha_file(args.xypm)
            and receipt.get('sdk_manifest_sha256') == sdk_hash
            and receipt.get('glibc_source_sha256') == sdk['source_sha256']
            and receipt.get('glibc_verification_sha256') == sdk['source_verification_report_sha256']
            and receipt.get('archive_sha256') == load_json(ROOT / 'src/ports/native_tls/source_lock.json')['archive_sha256']
            and receipt.get('test_root_header_sha256') is None and 'trust_fixture_sha256' not in receipt
            and isinstance(inputs, dict) and {'src/user/programs/xypm.cpp', 'src/user/programs/xypm_ghcr.cpp',
                'src/ports/native_tls/build_probe.py'} <= inputs.keys()
            and all(manifest['sources'].get(key) == value for key, value in inputs.items()),
            'fixture installer receipt differs from port, binary, SDK or sources')

    embedded = bytearray()

    def capture(event, entry, chunk):
        if entry['path'] == 'usr/share/vim/build_receipt.json' and event == 'data':
            require(len(embedded) + len(chunk) <= MAX_MANIFEST, 'Vim receipt exceeds budget')
            embedded.extend(chunk)

    package = verify_package(args.xpk, profile, item['xpk_sha256'], sink=capture)['manifest']
    provenance = strict_json(bytes(embedded))
    require(package['id'] == provenance.get('package') == 'thirdparty.vim'
            and package['build_receipt']['path'] == 'usr/share/vim/build_receipt.json'
            and provenance.get('profile_sha256') == sha_file(args.profile)
            and provenance.get('vim_build', {}).get('sdk_manifest_sha256') == sdk_hash,
            'fixture Vim package or embedded profile differs')
    return {'schema': 1, 'system': system, 'sdk_binding': binding, 'sdk_manifest_sha256': sdk_hash,
            'profile_sha256': sha_file(args.profile), 'catalog_sha256': sha_file(args.catalog),
            'network_sha256': network['source_sha256'], 'ca_sha256': catalog['ca_sha256'],
            'xypm_sha256': receipt['elf_sha256'], 'installer_receipt_sha256': sha_file(args.xypm_receipt),
            'port': args.port, **item}


def requests_for(item):
    return {
        'token': b'GET /token?service=ghcr.io&scope=repository:xos/fixture:pull HTTP/1.0',
        'manifest': f"GET /v2/xos/fixture/manifests/sha256:{item['manifest_sha256']} HTTP/1.0".encode(),
        'blob': f"GET /v2/xos/fixture/blobs/sha256:{item['xpk_sha256']} HTTP/1.0".encode(),
    }


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('fixture', 'system', 'sdk', 'xypm', 'profile', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--package', dest='xpk', type=Path, required=True)
    parser.add_argument('--xypm-receipt', type=Path, help='defaults to receipt.json beside the fixture installer')
    parser.add_argument('--port', type=int, required=True)
    options = parser.parse_args(argv)
    if options.xypm_receipt is None:
        options.xypm_receipt = options.xypm.with_name('receipt.json')
    fixture = options.fixture
    args = SimpleNamespace(**vars(options), package=['vim'], full_lifecycle=False, offline_lifecycle_only=False,
                           image=options.system / 'xos-install.iso', ca=fixture / 'ca.bin',
                           catalog=fixture / 'catalog.json', expected=None)
    catalog, manifest = registry_inputs(args)
    requests = requests_for(catalog['packages']['vim'])
    served, failures = [], []
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_3
    context.load_cert_chain(fixture / 'leaf.pem', fixture / 'leaf.key')
    with socket.socket() as listener:
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        listener.bind(('127.0.0.1', args.port))
        listener.listen(4)
        listener.settimeout(7200)

        def serve():
            try:
                for phase, expected in requests.items():
                    peer, _ = listener.accept()
                    peer.settimeout(7200)
                    with peer, context.wrap_socket(peer, server_side=True) as tls:
                        request = bytearray()
                        while b'\r\n\r\n' not in request:
                            part = tls.recv(4096)
                            require(part and len(request) + len(part) <= 16384, 'invalid fixture HTTP request')
                            request.extend(part)
                        require(request.split(b'\r\n', 1)[0] == expected, 'unexpected fixture request: ' + phase)
                        body = (b'{"token":"fixture"}' if phase == 'token' else
                                manifest if phase == 'manifest' else args.xpk.read_bytes())
                        tls.sendall(f'HTTP/1.0 200 OK\r\nContent-Length: {len(body)}\r\nConnection: close\r\n\r\n'.encode())
                        for offset in range(0, len(body), 32768):
                            tls.sendall(body[offset:offset + 32768])
                        tls.unwrap().close()
                        served.append(phase)
            except Exception as error:
                failures.append(repr(error))

        worker = threading.Thread(target=serve, daemon=True)

        def session_identity(selected):
            identity = fixture_identity(selected)
            require(requests_for(identity) == requests, 'fixture request pins changed')
            if worker.ident is None:
                worker.start()
            else:
                # Finish the server check before run_guest records a successful result.
                worker.join(timeout=10)
                require(not worker.is_alive() and not failures and served == list(requests),
                        'controlled named install failed: ' + repr((served, failures)))
            return identity

        named.run_guest(args, identity=session_identity, loopback_fixture=True)
    print('PASS controlled TLS registry named Vim installation and cold readback')


if __name__ == '__main__':
    main()
