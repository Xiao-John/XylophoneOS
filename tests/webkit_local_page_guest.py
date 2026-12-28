#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check DOM, CSS geometry and rendered pixels using a full WebCore page in XOS."""

import argparse
from contextlib import closing
from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from boot_smoke import Guest
from make_work_disk import create_fat32
from process_smoke import command, resources
from task_smoke import send_bytes
import webkit_guest_disk as guest_disk
from webkit_software_recording_guest import digest
from work_disk import transfer

FIXTURES = ROOT / 'tests/fixtures/webkit'
PORT = ROOT / 'src/ports/webkit'
sys.path.insert(0, str(PORT / 'page'))
import link_local_page as link
import build_platform
from xypm_sdk_profile import digest_value, metadata_snapshot
ARCHIVE_RECEIPT = ROOT / 'docs/reports/clarke_webcore_full_archive_20261127/archive.json'
MARKER = b'XOS_WEBCORE_LOCAL_PAGE_PASS 120x90 DOM CSS red blue white'
SCRIPT_MARKER = b'XOS_WEBCORE_SCRIPT_PAGE_PASS 120x90 event promise timer cookies-off green'


def verify_offline_engine(target, archive, probe, sdk_kit, link_recipe):
    if target['program_headers'] != link.verify_elf(probe):
        raise ValueError('Local page ELF layout differs')
    for key in ('sdk_manifest_sha256', 'sdk_profile_sha256', 'sdk_tree_sha256',
                'prepared_source_manifest_sha256', 'source_archive_sha256', 'cmake_config_header_sha256',
                'configure_receipt_sha256', *link.graph_files.values()):
        if digest_value(target[key], key) != archive[key]:
            raise ValueError('Local page engine graph differs: ' + key)
    if (target['archive_reader_sha256'] != digest(PORT / 'page/record_archive.py')
            or target['archive_reader_sha256'] != archive['builder_sha256']
            or target['configure_recipe_sha256'] != digest(PORT / 'page/configure_software.py')
            or link_recipe != archive['link_recipe_sha256']
            or target['software_lock_sha256'] != archive['software_source_lock_sha256']):
        raise ValueError('Local page archive or configuration recipe differs')
    profile, _ = metadata_snapshot(sdk_kit / 'profile.json', target['sdk_profile_sha256'])
    binding = link.verify_profile(profile, 'glibc', sdk_kit / 'sdk')
    if binding['sdk_tree_sha256'] != target['sdk_tree_sha256']:
        raise ValueError('Local page SDK tree differs')
    for name in ('g++', 'as', 'ld', 'ar', 'nm'):
        tool = 'x86_64-elf-' + name
        if archive['target_tools'][tool] != target['target_tools'][tool]:
            raise ValueError('Local page toolchain differs: ' + name)
    for name, info in archive['archives'].items():
        fields = {key: item for key, item in info.items()
                  if key in ('bytes', 'sha256', 'members', 'thin_members_sha256')}
        if target['archives'][name] != fields:
            raise ValueError('Local page engine archive differs: ' + name)
    start = ['xos_start.o', 'crti.o', 'crtbegin.o', 'xos_start_c.o']
    artifacts = profile['sdk_binding']['link_artifacts']
    runtime = [name for name in link.runtime_names if 'usr/lib/' + name in artifacts]
    end = [*runtime, 'crtend.o', 'crtn.o']
    keys = ['user.ld', *('usr/lib/' + name for name in start + end)]
    if target['sdk_link_artifacts'] != {key: artifacts[key] for key in keys}:
        raise ValueError('Local page runtime differs')
    digest_value(target['dependencies_sha256'], 'local page dependency list')
    digest_value(target['test_page_sha256'], 'upstream TestPage.cpp')
    for name, info in target['objects'].items():
        if (type(info['exit']) is not int or info['exit'] != 0
                or type(info['dependency_count']) is not int or info['dependency_count'] <= 0):
            raise ValueError('Invalid page object: ' + name)
        digest_value(info['sha256'], name)
        digest_value(info['dependency_sha256'], name + ' dependency list')
    return start, runtime, end


def verify_offline_page(target, archive, probe, sdk_kit):
    start, _, end = verify_offline_engine(target, archive, probe, sdk_kit, target['builder_sha256'])
    objects = ['local_page.cpp.o', 'TestPage.cpp.o']
    begin = [*start, *objects, *link.engine_names, build_platform.library_name]
    order = target['link_order']
    if (order[:len(begin)] != begin or order[-len(end):] != end
            or sorted(order[len(begin):-len(end)]) != sorted(archive['libraries'])
            or set(target['objects']) != set(objects)):
        raise ValueError('Local page link order differs')


def verify_link(target, probe, sdk_kit, archive_receipt, platform_target=None):
    if (target.get('status') != 'linked' or type(target.get('link_exit')) is not int
            or target.get('link_exit') != 0):
        raise ValueError('Local page link did not complete')
    inputs = {
        'elf_sha256': digest(probe),
        'fixture_sha256': digest(FIXTURES / 'local_page.cpp'),
        'page_owner_sha256': digest(PORT / 'threading/page_owner.hpp'),
        'offline_page_strategy_sha256': digest(PORT / 'page/offline_page_strategy.hpp'),
        'html_sha256': digest(FIXTURES / 'local_page.html'),
        'sdk_manifest_sha256': digest(sdk_kit / 'sdk/manifest.json'),
        'sdk_profile_sha256': digest(sdk_kit / 'profile.json'),
        'source_lock_sha256': digest(PORT / 'source_lock.json'),
        'software_lock_sha256': digest(PORT / 'page/source_lock.json'),
        'builder_sha256': digest(PORT / 'page/link_local_page.py'),
        'compiler_recipe_sha256': digest(PORT / 'page/compile_webcore.py'),
        'compiler_wrapper_sha256': digest(PORT / 'icu/xos-compiler'),
        'archive_receipt_sha256': digest(archive_receipt),
    }
    for name, expected in inputs.items():
        if target.get(name) != expected:
            raise ValueError(f'Local page link receipt differs for {name}')
    archive = json.loads(archive_receipt.read_bytes())
    platform = build_platform.verify_linked(platform_target, target, archive)
    if platform:
        inputs['offline_platform'] = platform
        verify_offline_page(target, archive, probe, sdk_kit)
    if 'libraries' in archive or archive['configuration'].get('skia_encoders'):
        link.check_configuration(archive)
        required = link.target_dependencies(archive['configuration'].get('skia_encoders', False))
        if (set(archive['libraries']) != required or set(target['archives']) != required | set(link.engine_names)
                or any(target['archives'][name] != info for name, info in archive['libraries'].items())):
            raise ValueError('Page libraries differ from the configured archive inputs')
    verify_locked_sources(inputs)
    return inputs


def verify_locked_sources(inputs):
    software = json.loads((PORT / 'page/source_lock.json').read_bytes())
    upstream = json.loads((PORT / 'source_lock.json').read_bytes())
    if software['base_lock_sha256'] != inputs['source_lock_sha256']:
        raise ValueError('WebCore base lock changed')
    locked_files = list(upstream['patches'].items()) + list(upstream['platform_sources'].items())
    locked_files.extend((entry['path'], entry['sha256']) for entry in software['patches'])
    for name, expected in locked_files:
        if digest(PORT / name) != expected:
            raise ValueError(f'WebCore source input changed: {name}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ('system', 'target', 'sdk-kit', 'output'):
        parser.add_argument('--' + flag, type=Path, required=True)
    parser.add_argument('--archive-receipt', type=Path, default=ARCHIVE_RECEIPT)
    parser.add_argument('--platform-target', type=Path, help='offline platform used by the linker')
    parser.add_argument('--timeout', type=int, default=120,
                        help='seconds per exec-file, including loading (120 to 600, default 120)')
    args = parser.parse_args()
    if not 120 <= args.timeout <= 600:
        parser.error('--timeout must be between 120 and 600 seconds')

    system_path = args.system / 'manifest.json'
    target_path = args.target / 'local_page_link.json'
    system = json.loads(system_path.read_bytes())
    target = json.loads(target_path.read_bytes())
    image = args.system / 'xos-install.iso'
    probe = args.target / 'local_page.elf'
    html = FIXTURES / 'local_page.html'
    inputs = verify_link(target, probe, args.sdk_kit, args.archive_receipt, args.platform_target)
    iso_sha256 = digest(image)
    if iso_sha256 != system['artifacts'][image.name]['sha256']:
        raise ValueError('System ISO differs from its build manifest')

    data = html.read_bytes()
    old = b'background: blue;'
    if data.count(old) != 1:
        raise ValueError('Expected one CSS rule for the negative paint check')
    args.output.mkdir(parents=True, exist_ok=False)
    report = {
        'status': 'failed',
        'build_id': system['build_id'],
        'iso_sha256': iso_sha256,
        'system_manifest_sha256': digest(system_path),
        'target_manifest_sha256': digest(target_path),
        'runner_sha256': digest(Path(__file__)),
        'disk_reader_sha256': digest(Path(guest_disk.__file__)),
        'timeout_seconds': args.timeout,
        'inputs': inputs,
        'checks': [],
    }
    guest = None
    try:
        with tempfile.TemporaryDirectory(prefix='xos_webcore_page_', dir=args.output) as temporary:
            work = Path(temporary)
            disk = work / 'page.img'
            bad = work / 'wrong.html'
            negative = data.replace(old, b'background: yellow;')
            bad.write_bytes(negative)
            create_fat32(disk, 512)
            program, positive_path, negative_path = guest_disk.page_paths
            expected = {
                program: (probe.stat().st_size, inputs['elf_sha256']),
                positive_path: (len(data), inputs['html_sha256']),
                negative_path: (len(negative), sha256(negative).hexdigest()),
            }
            for path, local in ((program, probe), (positive_path, html), (negative_path, bad)):
                transfer(disk, 'import', path, local)
            cases = [(positive_path, '', 0, [MARKER]), (negative_path, '', 11, [])]
            if args.platform_target:
                font = args.platform_target / build_platform.font_name
                transfer(disk, 'import', guest_disk.font_path, font)
                expected[guest_disk.font_path] = (font.stat().st_size, inputs['offline_platform']['font_sha256'])
                cases.append((positive_path, '--script', 0, [SCRIPT_MARKER]))
            report['fat_readback_sha256'] = guest_disk.fat_readback(disk, expected)

            with closing(Guest(image, 'webkit_local_page', work_disk=disk, log_dir=args.output)) as guest:
                report['qemu_version'] = subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0]
                guest.expect(b'xos64> ', timeout=30)
                send_bytes(guest, b'run\r')
                guest.expect_supervisor(trace=True, timeout=30)
                command(guest, 'demo quiet', b'demo tasks')
                baseline = resources(guest)
                report['resources_before'] = baseline

                for fixture, option, expected_exit, expected_markers in cases:
                    launch = f'exec-file {program} {fixture} {option}'.rstrip()
                    output = command(guest, launch, b'[wait] pid=', timeout=args.timeout)
                    exits = [int(code) for code in re.findall(rb'\[wait\] pid=\d+ kind=exited code=(\d+)(?=\s|$)', output)]
                    markers = re.findall(rb'^XOS_WEBCORE_[A-Z_0-9]+_PASS[^\r\n]*', output, re.M)
                    after = resources(guest)
                    report['checks'].append({
                        'fixture': fixture, 'argument': option, 'exit_codes': exits, 'marker_count': len(markers),
                        'markers': [value.decode() for value in markers], 'resources_after': after,
                    })
                    if (exits != [expected_exit] or output.count(b'[wait] pid=') != 1
                            or markers != expected_markers or after != baseline):
                        raise AssertionError(f'Unexpected WebCore page result: {output[-1600:]!r}')

            if (verify_link(target, probe, args.sdk_kit, args.archive_receipt, args.platform_target) != inputs
                    or digest(target_path) != report['target_manifest_sha256']
                    or digest(system_path) != report['system_manifest_sha256'] or digest(image) != iso_sha256
                    or digest(Path(__file__)) != report['runner_sha256']
                    or digest(Path(guest_disk.__file__)) != report['disk_reader_sha256']):
                raise ValueError('Local page inputs changed during execution')
            report['status'] = 'passed_subset'
    finally:
        if guest:
            (args.output / 'guest.serial.log').write_bytes(guest.output)
        (args.output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(report['status'])


if __name__ == '__main__':
    main()
