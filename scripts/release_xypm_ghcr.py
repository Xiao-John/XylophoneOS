# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Stage digest-pinned XPKs and promote only a matching named-install QEMU result."""
import argparse
import hashlib
import ipaddress
import json
from pathlib import Path
import re
import socket
import subprocess
import tempfile
import time

from xypm_format import canonical, load_json, require, sha_file, verify_package
from xypm_ghcr_catalog import load_catalog

PORTS = ('jq', 'lua', 'lz4', 'zstd')
AVAILABLE_PORTS = PORTS + ('vim',)
PROFILE = 'xos-x86_64-glibc-four-ports-v1'
CHANNEL = 'stable-glibc-four-ports-v1'
XPK = 'application/vnd.xos.xpk.v1'
MANIFEST = 'application/vnd.oci.image.manifest.v1+json'


def network(ca, generation):
    def resolve(name):
        records = socket.getaddrinfo(name, 443, socket.AF_INET, socket.SOCK_STREAM)
        return str(ipaddress.IPv4Address(records[0][4][0]))
    return {'registry_ip': resolve('ghcr.io'),
            'blob_ip': resolve('pkg-containers.githubusercontent.com'),
            'ca_generation': generation, 'ca_sha256': sha_file(ca), 'packages': {}}


def layout(directory, file, release_repository, source=None):
    blobs = directory / 'blobs/sha256'
    blobs.mkdir(parents=True)

    def descriptor(payload, media_type, **fields):
        digest = hashlib.sha256(payload).hexdigest()
        (blobs / digest).write_bytes(payload)
        return {'mediaType': media_type, 'digest': 'sha256:' + digest, 'size': len(payload), **fields}

    config = descriptor(b'{}', 'application/vnd.oci.empty.v1+json', data='e30=')
    layer = descriptor(file.read_bytes(), XPK, annotations={'org.opencontainers.image.title': file.name})
    annotations = {'org.opencontainers.image.source': release_repository}
    if source:
        annotations['org.opencontainers.image.documentation'] = source
    manifest = {'schemaVersion': 2, 'mediaType': MANIFEST, 'artifactType': XPK, 'config': config,
                'layers': [layer], 'annotations': annotations}
    entry = descriptor(canonical(manifest), MANIFEST, artifactType=XPK,
                       annotations={'org.opencontainers.image.ref.name': 'xpk'})
    (directory / 'index.json').write_bytes(canonical({'schemaVersion': 2, 'manifests': [entry]}))
    (directory / 'oci-layout').write_bytes(canonical({'imageLayoutVersion': '1.0.0'}))
    return entry['digest']


def oras(*args, capture=False, cwd=None, registry_config=None):
    command = ['oras', *args]
    if registry_config is not None:
        require('--registry-config' not in args, 'duplicate registry configuration')
        command += ['--registry-config', str(registry_config)]
    for attempt in range(5):
        result = subprocess.run(command, cwd=cwd,
                                stdout=subprocess.PIPE if capture else None)
        if result.returncode == 0:
            return result.stdout
        if attempt == 4:
            result.check_returncode()
        time.sleep(2 ** attempt)


def anonymous(*args):
    with tempfile.NamedTemporaryFile() as configuration:
        configuration.write(b'{"auths":{}}')
        configuration.flush()
        return oras(*args, '--registry-config', configuration.name, capture=True)


def anonymous_manifest(ref):
    return anonymous('manifest', 'fetch', ref)


def selected_ports(args):
    ports = tuple(getattr(args, 'port', None) or PORTS)
    require(ports and len(set(ports)) == len(ports) and all(p in AVAILABLE_PORTS for p in ports),
            'invalid or duplicate release ports')
    require(ports == PORTS or ports == ('vim',), 'select the complete four-port release or Vim alone')
    return ports


def require_distribution_review(ports, bundle):
    # Candidate construction and local tests can proceed while the tracked
    # distribution review remains open; publishing must not bypass it.
    if 'vim' in ports:
        ledger = load_json(Path(__file__).resolve().parents[1] / 'licenses/open_items.json')
        vim_review = [item for item in ledger['items'] if item['id'] == 'vim_runtime_ncurses_release_review']
        require(len(vim_review) == 1 and vim_review[0]['status'] == 'not_applicable'
                and bool(vim_review[0].get('reason')), 'Vim runtime/ncurses distribution review is incomplete')
        approved_sha = vim_review[0].get('qualified_xpk_sha256', '')
        require(isinstance(approved_sha, str) and re.fullmatch(r'[0-9a-f]{64}', approved_sha)
                and sha_file(bundle / 'vim.xpk') == approved_sha,
                'Vim XPK differs from distribution review')
        source_sha = vim_review[0].get('qualified_sources_sha256', '')
        require(isinstance(source_sha, str) and re.fullmatch(r'[0-9a-f]{64}', source_sha)
                and sha_file(bundle / 'sources.tar.gz') == source_sha,
                'Vim source bundle differs from distribution review')
        sums = bundle / 'SHA256SUMS'
        bundle_sha = vim_review[0].get('qualified_bundle_sha256', '')
        require(isinstance(bundle_sha, str) and re.fullmatch(r'[0-9a-f]{64}', bundle_sha)
                and sums.is_file() and not sums.is_symlink() and sha_file(sums) == bundle_sha,
                'Vim bundle checksums differ from distribution review')
        entries = {}
        for line in sums.read_text().splitlines():
            match = re.fullmatch(r'([0-9a-f]{64})  ([A-Za-z0-9_.-]+)', line)
            require(match and match.group(2) not in ('.', '..', 'SHA256SUMS')
                    and match.group(2) not in entries, 'invalid Vim bundle checksum list')
            entries[match.group(2)] = match.group(1)
        required = {'vim.xpk', 'sources.tar.gz', 'profile.json', 'xypm.elf', 'ca.bin', 'lwip.tar.xz'}
        require(required <= entries.keys(), 'incomplete Vim bundle checksum list')
        for name, expected in entries.items():
            file = bundle / name
            require(file.is_file() and not file.is_symlink() and sha_file(file) == expected,
                    'Vim bundle file differs from checksums: ' + name)


def stage(args):
    ports = selected_ports(args)
    require_distribution_review(ports, args.bundle)
    registry_config = getattr(args, 'registry_config', None)
    profile = load_json(args.bundle / 'profile.json')
    require(profile['id'] == PROFILE and profile['runtime_family'] == 'glibc', 'unexpected release profile')
    args.output.mkdir()
    catalog = network(args.bundle / 'ca.bin', args.ca_generation)
    versions = {}
    sources = args.bundle / 'sources.tar.gz'
    source_sha = sha_file(sources)
    source_tag = 'sources-' + source_sha
    source_type = 'application/vnd.xos.sources.v1+tar+gzip'
    candidates = {}
    for port in ports:
        file = args.bundle / (port + '.xpk')
        checked = verify_package(file, profile)
        item = checked['manifest']
        require(item['id'] == 'thirdparty.' + port and not item['runtime_dependencies'],
                'unexpected package ID or dependencies')
        require(re.fullmatch(r'[0-9][0-9A-Za-z.-]{0,58}', item['upstream_version']), 'unsupported GHCR version')
        ref = f'{item["upstream_version"]}-r{item["revision"]}-glibc-four-ports-v1'
        candidates[port] = (file, checked['sha256'], ref)
        anonymous('repo', 'tags', f'ghcr.io/{args.owner}/xypm-{port}')

    for port, (file, xpk_sha, ref) in candidates.items():
        directory = args.output / (port + '.oci')
        repository = f'{args.owner}/xypm-{port}'
        source_repository = 'ghcr.io/' + repository
        source_ref = source_repository + ':' + source_tag
        oras('push', '--artifact-type', source_type,
             '--annotation', 'org.opencontainers.image.created=1970-01-01T00:00:00Z',
             source_ref, sources.name + ':' + source_type, cwd=sources.parent,
             registry_config=registry_config)
        source_layer, = json.loads(anonymous_manifest(source_ref))['layers']
        require(source_layer['digest'] == 'sha256:' + source_sha, 'public source archive differs')
        digest = layout(directory, file, args.source_url, 'oci://' + source_ref)
        candidate = 'ghcr.io/' + repository + ':candidate-' + digest[7:]
        oras('cp', '--from-oci-layout', str(directory) + ':xpk', candidate,
             registry_config=registry_config)
        raw = anonymous_manifest('ghcr.io/' + repository + '@' + digest)
        require(hashlib.sha256(raw).hexdigest() == digest[7:], 'anonymous OCI digest differs')
        versions[port] = ref
        catalog['packages'][port] = {'repository': repository, 'manifest_sha256': digest[7:],
                                     'xpk_sha256': xpk_sha}
    (args.output / 'catalog.json').write_bytes(canonical(catalog))
    (args.output / 'versions.json').write_bytes(canonical(versions))
    (args.output / 'stable.json').write_bytes(canonical(catalog))
    rules = [{'cidr': address + '/32', 'protocol': 'tcp', 'ports': [443, 443]}
             for address in sorted({catalog['registry_ip'], catalog['blob_ip']})]
    (args.output / 'network.json').write_bytes(canonical(
        {'revision': 2, 'pci_instance': 41, 'resolver': '10.0.2.2', 'egress': rules}))


def promote(args):
    ports = selected_ports(args)
    require_distribution_review(ports, args.bundle)
    registry_config = getattr(args, 'registry_config', None)
    catalog_path = args.output / 'catalog.json'
    catalog = load_catalog(catalog_path)
    versions = load_json(args.output / 'versions.json')
    report = load_json(args.report)
    require(report['status'] == 'passed' and report['catalog_sha256'] == sha_file(catalog_path)
            and set(report['packages']) == set(catalog['packages']) == set(ports),
            'report does not qualify the staged catalog')
    for label, file in (('profile', args.bundle / 'profile.json'), ('xypm', args.bundle / 'xypm.elf'),
                        ('image', args.image)):
        require(report[label + '_sha256'] == sha_file(file), 'acceptance input differs: ' + label)
    for name, pins in catalog['packages'].items():
        tested = report['packages'][name]
        require(tested == {**pins, 'installed': True, 'cold_boot_verified': True}, 'unqualified package: ' + name)
        ref = 'ghcr.io/' + pins['repository']
        tag = versions[name]
        tags = oras('repo', 'tags', ref, capture=True,
                    registry_config=registry_config).decode().splitlines()
        if tag in tags:
            data = anonymous_manifest(ref + ':' + tag)
            require(hashlib.sha256(data).hexdigest() == pins['manifest_sha256'], 'version tag already differs')
    for name, pins in catalog['packages'].items():
        ref = 'ghcr.io/' + pins['repository']
        tag = versions[name]
        oras('tag', ref + '@sha256:' + pins['manifest_sha256'], tag,
             registry_config=registry_config)
        require(hashlib.sha256(anonymous_manifest(ref + ':' + tag)).hexdigest() == pins['manifest_sha256'],
                'promoted public tag failed verification')
    for pins in catalog['packages'].values():
        ref = 'ghcr.io/' + pins['repository']
        oras('tag', ref + '@sha256:' + pins['manifest_sha256'], CHANNEL,
             registry_config=registry_config)
        require(hashlib.sha256(anonymous_manifest(ref + ':' + CHANNEL)).hexdigest() == pins['manifest_sha256'],
                'promoted public channel failed verification')



def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='command', required=True)
    for name in ('stage', 'promote'):
        cmd = sub.add_parser(name)
        cmd.add_argument('--port', action='append', choices=AVAILABLE_PORTS, help='release only these ports')
        for parameter in ('bundle', 'output'):
            cmd.add_argument('--' + parameter, type=Path, required=True)
        cmd.add_argument('--registry-config', type=Path,
                         help='explicit credential store for this publication role')
        if name == 'stage':
            cmd.add_argument('--owner', required=True)
            cmd.add_argument('--source-url', required=True)
            cmd.add_argument('--ca-generation', type=int, required=True)
        else:
            cmd.add_argument('--report', type=Path, required=True)
            cmd.add_argument('--image', type=Path, required=True)
    args = parser.parse_args()
    if args.command == 'stage':
        require(re.fullmatch(r'[a-z0-9][a-z0-9-]*', args.owner) and 0 < args.ca_generation < 2**64,
                'invalid GHCR owner or CA generation')
        stage(args)
    else:
        promote(args)


if __name__ == '__main__':
    main()
