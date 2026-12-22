#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Run the named Vim install against an explicit loopback-only TLS registry fixture."""
import argparse
import json
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import tempfile
import threading

from native_tls_guest import sha

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from lwip_service_build import load_static_profile, write_egress_header
from xypm_ghcr_catalog import header, load_catalog


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('fixture', 'system', 'xypm', 'profile', 'package', 'output'):
        p.add_argument('--' + name, type=Path, required=True)
    p.add_argument('--port', type=int, required=True)
    p.add_argument('--expected', type=Path, help='immutable pins for channel discovery')
    args = p.parse_args()
    fixture = args.fixture.resolve()
    catalog = json.loads((fixture / 'catalog.json').read_text())
    network = load_static_profile(fixture / 'network.json')
    if not any(rule['cidr'] == '10.0.2.2/32' and rule['protocol'] == 'tcp'
               and rule['ports'][0] <= args.port <= rule['ports'][1] for rule in network['egress']):
        raise ValueError('fixture port is not allowed by its network profile')
    if (args.system / 'xypm_ghcr_catalog.hpp').read_text() != header(load_catalog(fixture / 'catalog.json')):
        raise ValueError('system catalog header differs from fixture catalog')
    with tempfile.TemporaryDirectory(prefix='xos-fixture-profile-') as folder:
        write_egress_header(network['egress'], Path(folder))
        if ((Path(folder) / 'xos_net_egress_profile.hpp').read_bytes() !=
                (args.system / 'net_lwip/include/xos_net_egress_profile.hpp').read_bytes()):
            raise ValueError('system egress header differs from fixture profile')
    expected_catalog = json.loads(args.expected.read_text()) if args.expected else catalog
    item = expected_catalog['packages']['vim']
    channel = 'channel' in catalog['packages']['vim']
    if channel and not args.expected:
        raise ValueError('channel fixture requires immutable expected pins')
    if catalog['registry_ip'] != '10.0.2.2' or catalog['blob_ip'] != '10.0.2.2':
        raise ValueError('fixture must use QEMU loopback gateway')
    if item['xpk_sha256'] != sha(args.package) or catalog['ca_sha256'] != sha(fixture / 'ca.bin'):
        raise ValueError('fixture catalog differs from package or CA')
    manifest = (fixture / 'vim.oci/blobs/sha256' / item['manifest_sha256']).read_bytes()
    import hashlib
    if hashlib.sha256(manifest).hexdigest() != item['manifest_sha256']:
        raise ValueError('OCI manifest digest differs')
    served, failures = [], []
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_3
    context.load_cert_chain(fixture / 'leaf.pem', fixture / 'leaf.key')
    with socket.socket() as listener:
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        listener.bind(('127.0.0.1', args.port)); listener.listen(4); listener.settimeout(7200)
        def serve():
            try:
                phases = ('token', 'channel', 'manifest', 'blob') if channel else ('token', 'manifest', 'blob')
                for phase in phases:
                    peer, _ = listener.accept()
                    peer.settimeout(7200)
                    with peer, context.wrap_socket(peer, server_side=True) as tls:
                        request = bytearray()
                        while b'\r\n\r\n' not in request and len(request) < 16384:
                            part = tls.recv(4096)
                            if not part: raise RuntimeError('truncated HTTP request')
                            request.extend(part)
                        line = bytes(request).split(b'\r\n', 1)[0]
                        expected = {'token': b'GET /token?',
                                    'channel': b'GET /v2/xos/fixture/manifests/stable-glibc-four-ports-v1',
                                    'manifest': b'GET /v2/xos/fixture/manifests/sha256:',
                                    'blob': b'GET /v2/xos/fixture/blobs/sha256:'}[phase]
                        if not line.startswith(expected): raise RuntimeError('unexpected request: ' + repr(line))
                        served.append(phase)
                        if phase == 'token': body = b'{"token":"fixture"}'
                        elif phase in ('channel', 'manifest'): body = manifest
                        else: body = args.package.read_bytes()
                        tls.sendall(f'HTTP/1.0 200 OK\r\nContent-Length: {len(body)}\r\nConnection: close\r\n\r\n'.encode())
                        for offset in range(0, len(body), 32768): tls.sendall(body[offset:offset + 32768])
                        tls.unwrap().close()
            except Exception as error:
                failures.append(repr(error))
        worker = threading.Thread(target=serve, daemon=True); worker.start()
        command = [sys.executable, 'tests/xypm_ghcr_named_guest.py',
            '--image', str(args.system / 'xos-install.iso'), '--catalog', str(fixture / 'catalog.json'),
            '--profile', str(args.profile), '--xypm', str(args.xypm), '--ca', str(fixture / 'ca.bin'),
            '--output', str(args.output)]
        if args.expected:
            command.extend(['--expected', str(args.expected)])
        result = subprocess.run(command)
        worker.join(timeout=10)
        expected_phases = ['token', 'channel', 'manifest', 'blob'] if channel else ['token', 'manifest', 'blob']
        if result.returncode or worker.is_alive() or failures or served != expected_phases:
            raise RuntimeError('controlled named install failed: ' + repr((result.returncode, served, failures)))
    print('PASS controlled TLS registry named Vim installation and cold readback')


if __name__ == '__main__':
    main()
