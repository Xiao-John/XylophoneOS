#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run one fully linked ClarkE component on a private XOS work disk."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

from webkit_guest_disk import fat_readback, font_path, viewport_path
from webkit_local_page_guest import FIXTURES, PORT, digest
sys.path.insert(0, str(PORT / 'page'))
import link_component
import link_local_page as link
import build_platform
from boot_smoke import Guest
from make_work_disk import create_fat32
from process_smoke import command, resources
from task_smoke import send_bytes
from work_disk import transfer
from xypm_format import require
from xypm_sdk_profile import digest_value, metadata_snapshot, relative_file, verify_profile

cases = {
    'keyed_coding': (('', 'XOS_WEBCORE_KEYED_CODING_PASS'),),
    'system_fonts': (('', 'XOS_WEBCORE_SYSTEM_FONTS_PASS'),),
    'offline_page_strategy': (('', 'XOS_WEBCORE_OFFLINE_STRATEGY_PASS'),
                              ('--foreign', 'XOS_WEBCORE_OFFLINE_FOREIGN_PASS')),
    'pal_services': (('', 'XOS_WEBCORE_PAL_SERVICES_PASS'),),
    'keyboard_events': (('', 'XOS_WEBCORE_KEYBOARD_EVENTS_PASS'),),
    'mime_registry': (('', 'XOS_WEBCORE_MIME_REGISTRY_PASS'),),
    'screen_properties': (('', 'XOS_WEBCORE_SCREEN_PROPERTIES_PASS'),),
    'text_breaks': (('', 'XOS_WEBCORE_TEXT_BREAKS_PASS'),),
    'local_accessibility': (('', 'XOS_WEBCORE_LOCAL_ACCESSIBILITY_PASS'),),
    'image_resources': (('', 'XOS_WEBCORE_IMAGE_RESOURCES_PASS'),),
    'network_state': (('', 'XOS_WEBCORE_NETWORK_STATE_PASS'),),
    'font_features': (('', 'XOS_WEBCORE_FONT_FEATURES_PASS'),),
    'local_pasteboard': (('', 'XOS_WEBCORE_LOCAL_PASTEBOARD_PASS'),),
    'clip_reset': (('', 'XOS_WEBCORE_CLIP_RESET_PASS'),),
    'offline_services': (('', 'XOS_WEBCORE_OFFLINE_SERVICES_PASS certificate suffix challenge layer'),),
    'offline_viewport': ((viewport_path, 'XOS_WEBCORE_VIEWPORT_PASS flex text png webp jpeg click key focus resize scroll'),),
}
guest_path = '/PROBE.ELF'


def compare(record, wanted, label):
    for key, value in wanted.items():
        require(type(record.get(key)) is type(value) and record[key] == value, f'{label} differs for {key}')


def verify_graph(args, target, expected):
    config, expected['configure_receipt_sha256'] = metadata_snapshot(args.configure_receipt)
    archive, expected['archive_receipt_sha256'] = metadata_snapshot(args.archive_receipt)
    compare(config, {'status': 'software_webcore_configured', 'builder_sha256': expected['configure_recipe_sha256']},
            'configuration')
    compare(config['configure'], {'exit': 0}, 'CMake')
    link.check_configuration(archive)
    compare(archive, {'archive_build_exit': 0, 'builder_sha256': expected['archive_reader_sha256'],
                      'link_recipe_sha256': expected['link_recipe_sha256'],
                      'compiler_wrapper_sha256': expected['compiler_wrapper_sha256'],
                      'software_source_lock_sha256': expected['software_lock_sha256']}, 'archive')
    compare(config, {'software_lock_sha256': expected['software_lock_sha256']}, 'configuration')
    expected['prepared_source_manifest_sha256'] = digest_value(config['prepared_source_manifest_sha256'], 'source')
    common = {key: expected[key] for key in ('sdk_profile_sha256', 'sdk_manifest_sha256', 'sdk_tree_sha256',
                                              'prepared_source_manifest_sha256', 'source_archive_sha256')}
    compare(config, common, 'configuration')
    compare(archive, common, 'archive')
    graph = {**link.graph_files, 'cmakeconfig.h': 'cmake_config_header_sha256'}
    for name, field in graph.items():
        expected[field] = digest_value(config['graph'][name], name)
        compare(archive, {field: expected[field]}, 'archive')

    active = archive['configuration'].get('skia_encoders', False)
    require(config.get('skia_encoders', False) is active, 'inconsistent Skia encoder mode')
    require(set(config['libraries']) == link.target_dependencies(active), 'incomplete configured dependencies')
    if 'libraries' in archive:
        compare(archive, {'libraries': config['libraries'],
                          'configure_receipt_sha256': expected['configure_receipt_sha256']}, 'archive')
    libraries = {**config['libraries'], **archive['archives']}
    require(set(target['archives']) == set(libraries), 'unexpected component archives')
    for name, recorded in libraries.items():
        info = {key: recorded[key] for key in ('bytes', 'members', 'sha256')}
        digest_value(info['sha256'], name)
        require(all(type(info[key]) is int and info[key] > 0 for key in ('bytes', 'members')),
                'empty archive: ' + name)
        if 'thin_members_sha256' in recorded:
            info['thin_members_sha256'] = digest_value(recorded['thin_members_sha256'], name)
        require(target['archives'][name] == info, 'component archive differs: ' + name)
    compare(archive['target_tools'], target['target_tools'], 'archive toolchain')
    platform = build_platform.verify_linked(getattr(args, 'platform_target', None), target, archive)
    if platform:
        expected['offline_platform'] = platform
    return link.target_dependencies(active)


def verify_sdk(kit, target, expected):
    profile, expected['sdk_profile_sha256'] = metadata_snapshot(kit / 'profile.json')
    sdk = kit / 'sdk'
    binding = verify_profile(profile, 'glibc', sdk)
    require('cxx_runtime' in profile['features'], 'expected the glibc C++ SDK')
    expected['sdk_tree_sha256'] = binding['sdk_tree_sha256']
    manifest, expected['sdk_manifest_sha256'] = metadata_snapshot(
        sdk / 'manifest.json', profile['sdk_binding']['sdk_manifest_sha256'])
    expected['target_tools'] = {'x86_64-elf-' + name: manifest['tools']['x86_64-elf-' + name]['sha256']
                                for name in ('g++', 'as', 'ld', 'ar', 'nm')}
    artifacts = profile['sdk_binding']['link_artifacts']
    names = ['xos_start.o', 'crti.o', 'crtbegin.o', 'xos_start_c.o', 'crtend.o', 'crtn.o']
    names.extend(name for name in link.runtime_names if 'usr/lib/' + name in artifacts)
    expected['sdk_link_artifacts'] = {key: artifacts[key] for key in ['user.ld', *('usr/lib/' + n for n in names)]}
    compare(target, {'target_tools': expected['target_tools']}, 'SDK tools')


def verify_order(target, objects, required):
    order = target['link_order']
    before = ['xos_start.o', 'crti.o', 'crtbegin.o', 'xos_start_c.o', *objects, *link.engine_names]
    if 'offline_platform' in target:
        before.append(build_platform.library_name)
    runtime = [name for name in link.runtime_names if 'usr/lib/' + name in target['sdk_link_artifacts']]
    after = [*runtime, 'crtend.o', 'crtn.o']
    require(order[:len(before)] == before and order[-len(after):] == after
            and sorted(order[len(before):-len(after)]) == sorted(required), 'wrong link input order')
    digest_value(target['dependencies_sha256'], 'link dependencies')


def verify_link(args, target, probe):
    name = args.component
    require(name in cases and name in link_component.components, 'unknown component')
    compare(target, {'status': 'component_linked', 'component': name, 'compile_only': False, 'link_exit': 0,
                     'local_page': 'not_run', 'guest': 'not_run'}, 'component link')
    base, base_hash = metadata_snapshot(PORT / 'source_lock.json')
    software, software_hash = metadata_snapshot(PORT / 'page/source_lock.json')
    compare(software, {'base_lock_sha256': base_hash}, 'software graph')
    files = list(base['patches'].items()) + list(base['platform_sources'].items())
    files.extend((entry['path'], entry['sha256']) for entry in software['patches'])
    for path, checksum in files:
        require(digest(relative_file(PORT, path)) == checksum, 'WebCore source input changed: ' + path)
    patch, sources = link_component.components[name]
    patches = [entry for entry in software['patches'] if entry['path'] == 'page/' + patch]
    require(len(patches) == 1, 'missing or repeated component patch')
    require(set(target['component_sources']) == set(sources), 'unexpected component source list')
    for path in sources:
        digest_value(target['component_sources'][path], path)
    expected = {
        'elf_sha256': digest(probe), 'fixture_sha256': digest(FIXTURES / (name + '.cpp')),
        'source_lock_sha256': base_hash, 'software_lock_sha256': software_hash,
        'source_archive_sha256': base['sha256'], 'component_patch': patches[0],
        'page_owner_sha256': digest(PORT / 'threading/page_owner.hpp'),
        'builder_sha256': digest(PORT / 'page/link_component.py'),
        'link_recipe_sha256': digest(PORT / 'page/link_local_page.py'),
        'configure_recipe_sha256': digest(PORT / 'page/configure_software.py'),
        'archive_reader_sha256': digest(PORT / 'page/record_archive.py'),
        'compiler_recipe_sha256': digest(PORT / 'page/compile_webcore.py'),
        'compiler_wrapper_sha256': digest(PORT / 'icu/xos-compiler'),
    }
    for patch_name in ('software_context', 'software_buffers', 'software_graph'):
        expected[patch_name + '_sha256'] = digest(PORT / 'page' / (patch_name + '.patch'))
    objects = [name + '.cpp.o']
    if name == 'offline_viewport':
        expected['viewport_html_sha256'] = digest(FIXTURES / 'viewport.html')
        expected['viewport_header_sha256'] = digest(PORT / 'page/offline_viewport.hpp')
    if name in link_component.test_page_components:
        expected['offline_page_strategy_sha256'] = digest(PORT / 'page/offline_page_strategy.hpp')
        digest_value(target['test_page_sha256'], 'TestPage.cpp')
        objects.append('TestPage.cpp.o')
    else:
        require('test_page_sha256' not in target and 'offline_page_strategy_sha256' not in target,
                'unexpected offline strategy inputs')
    require(set(target['objects']) == set(objects), 'wrong component object list')
    for obj, info in target['objects'].items():
        compare(info, {'exit': 0}, obj)
        digest_value(info['sha256'], obj)
        digest_value(info['dependency_sha256'], obj + ' dependencies')
    compare(target, expected, 'component')
    verify_sdk(args.sdk_kit, target, expected)
    required = verify_graph(args, target, expected)
    compare(target, expected, 'component')
    verify_order(target, objects, required)
    if args.prepared is not None:
        prepared, _ = metadata_snapshot(args.prepared / 'manifest.json', expected['prepared_source_manifest_sha256'])
        compare(prepared, {'status': 'source_prepared', 'source': 'source/' + base['archive_root'],
                           'archive_sha256': base['sha256'], 'software_lock_sha256': software_hash,
                           'base_lock_sha256': base_hash, 'recipe_sha256': digest(PORT / 'page/prepare_source.py')},
                'prepared source')
        component = {'software_lock_sha256': software_hash}
        link_component.bind_component(name, args.prepared / prepared['source'], link.input_set(), component)
        compare(target, component, 'prepared component')
        expected.update(component)
    compare(target, {'program_headers': link.verify_elf(probe)}, 'ELF')
    return expected


def run_checks(guest, name, report):
    guest.expect(b'xos64> ', timeout=30)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=30)
    command(guest, 'demo quiet', b'demo tasks')
    baseline = report['resources_before'] = resources(guest)
    for argument, marker in cases[name]:
        line = ('exec-file ' + guest_path + ' ' + argument).rstrip()
        output = command(guest, line, b'[wait] pid=', timeout=report['timeout_seconds'])
        waits = re.findall(rb'\[wait\] pid=\d+ kind=(\w+) code=(-?\d+)(?=\s|$)', output)
        markers = re.findall(rb'^XOS_WEBCORE_[A-Z_0-9]+_PASS[^\r\n]*', output, re.M)
        after = resources(guest)
        report['checks'].append({'argument': argument, 'marker': marker, 'marker_count': len(markers),
                                 'waits': [[kind.decode(), int(code)] for kind, code in waits],
                                 'resources_after': after})
        if (waits != [(b'exited', b'0')] or output.count(b'[wait] pid=') != 1
                or markers != [marker.encode()] or after != baseline):
            raise AssertionError(f'Unexpected {name} result: {output[-1200:]!r}')


def run(args):
    require(type(args.timeout) is int and 120 <= args.timeout <= 600, 'timeout must be between 120 and 600 seconds')
    probe = relative_file(args.target, args.component + '.elf')
    target_path = relative_file(args.target, args.component + '_link.json')
    target, target_hash = metadata_snapshot(target_path)
    size = probe.stat().st_size
    disk_mib = max(512, (size + (1 << 20) - 1) // (1 << 20) + 6)
    require(0 < size and disk_mib <= 2048, 'component does not fit the work disk')
    inputs = verify_link(args, target, probe)
    if args.component in link_component.platform_components:
        require('offline_platform' in inputs, 'missing offline platform for ' + args.component)
    # A full system manifest includes every compiler command and may exceed
    # the small SDK metadata limit. Bind the exact bytes parsed here.
    system_data = relative_file(args.system, 'manifest.json').read_bytes()
    system, system_hash = json.loads(system_data), sha256(system_data).hexdigest()
    image = relative_file(args.system, 'xos-install.iso')
    iso_hash = digest(image)
    require(iso_hash == system['artifacts'][image.name]['sha256'], 'system ISO differs from manifest')
    args.output.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'component': args.component, 'build_id': system['build_id'],
              'timeout_seconds': args.timeout,
              'iso_sha256': iso_hash, 'system_manifest_sha256': system_hash,
              'disk_reader_sha256': digest(Path(__file__).with_name('webkit_guest_disk.py')),
              'target_manifest_sha256': target_hash, 'runner_sha256': digest(Path(__file__)),
              'local_page': 'not_run', 'inputs': inputs, 'checks': [], 'prepared_rechecked': args.prepared is not None}
    try:
        with TemporaryDirectory(dir=args.output) as temporary:
            disk = Path(temporary) / 'probe.img'
            create_fat32(disk, disk_mib)
            transfer(disk, 'import', guest_path, probe)
            expected = {guest_path: (size, inputs['elf_sha256'])}
            if 'offline_platform' in inputs and args.component in link_component.test_page_components:
                font = args.platform_target / build_platform.font_name
                transfer(disk, 'import', font_path, font)
                expected[font_path] = (font.stat().st_size, inputs['offline_platform']['font_sha256'])
            if args.component == 'offline_viewport':
                article = FIXTURES / 'viewport.html'
                transfer(disk, 'import', viewport_path, article)
                expected[viewport_path] = (article.stat().st_size, inputs['viewport_html_sha256'])
            staged = fat_readback(disk, expected)
            if font_path in staged:
                report['fat_font_sha256'] = staged[font_path]
            if viewport_path in staged:
                report['fat_viewport_html_sha256'] = staged[viewport_path]
            report['fat_readback_sha256'] = staged[guest_path]
            require(report['fat_readback_sha256'] == inputs['elf_sha256'], 'FAT32 changed the component ELF')
            guest = Guest(image, 'webkit_component', work_disk=disk, log_dir=Path(temporary))
            try:
                report['qemu_version'] = subprocess.check_output(
                    [guest.command[0], '--version'], text=True).splitlines()[0]
                run_checks(guest, args.component, report)
            finally:
                guest.close()
                report['serial_sha256'] = sha256(guest.output).hexdigest()
                report['serial_truncated'] = len(guest.output) > 1024 * 1024
                (args.output / 'guest.serial.log').write_bytes(guest.output[-1024 * 1024:])
        for path, checksum in ((target_path, target_hash), (image, iso_hash), (args.system / 'manifest.json', system_hash),
                               (Path(__file__).with_name('webkit_guest_disk.py'), report['disk_reader_sha256']),
                               (Path(__file__), report['runner_sha256'])):
            require(digest(path) == checksum, 'input changed during guest run: ' + path.name)
        require(verify_link(args, target, probe) == inputs, 'component inputs changed during guest run')
        report['status'] = 'passed_subset'
    finally:
        (args.output / 'report.json').write_text(json.dumps(report, indent=2, sort_keys=True) + '\n')
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument('--component', choices=cases, required=True)
    parser.add_argument('--platform-target', type=Path, help='offline platform used by the linker')
    parser.add_argument('--prepared', type=Path, help='also rehash component sources in a retained prepared tree')
    for name in ('system', 'target', 'sdk-kit', 'archive-receipt', 'configure-receipt', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--timeout', type=int, default=120,
                        help='seconds per exec-file, including loading (120 to 600, default 120)')
    args = parser.parse_args()
    if not 120 <= args.timeout <= 600:
        parser.error('--timeout must be between 120 and 600 seconds')
    if any(args.output.resolve().is_relative_to(path.resolve())
           for path in (args.target, args.sdk_kit, args.system, args.prepared, args.platform_target) if path is not None):
        parser.error('Choose a fresh output outside the linked target, SDK and system')
    print(run(args)['status'])


if __name__ == '__main__':
    main()
