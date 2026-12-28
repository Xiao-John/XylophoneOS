#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build production xypm and wc twice inside XOS using an authenticated GNU Seed."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from boot_smoke import Guest
from build_glibc_program import verify_elf
from build_xypm import native_glibc_inputs
from glibc_release_packages_guest import command
from make_work_disk import create_fat32
from package_p2_faults import resources
from package_p2_verify_guest import make_archive, quiet_maintenance_guest
from prepare_glibc_gnu_seed import FROZEN, TOOLS, install, stage_disk, verify_installed
from process_wait_any_guest import system_identity, verify_system_identity
from shell_launch_support import check_result
from task_smoke import send_bytes
from xos_app import check as check_project
from xypm_format import canonical, load_json, require, sha_file, verify_package
from xypm_image import Disk, load_db, require_recovered, verify_files
from xypm_sdk_profile import GLIBC_CRT, metadata_snapshot, require_stdio_marker, target_object

RECIPE = ROOT / 'tests/fixtures/f31_native_rebuild/rebuild.mk'
WC = ROOT / 'src/ports/sbase/xos/wc.c'
PACKAGE = 'xos.wc_source'
PREFIX = 'usr/share/' + PACKAGE + '/'
INSTALLED_SOURCE = '/' + PREFIX + 'wc.c'
CPP = ('main', 'xypm_recover', 'native_file_client', 'native_console', 'native_syscall')
OBJECTS = tuple(name + '.o' for name in ('wc', *CPP))
PROGRAMS = ('wc', 'xypm')
PRODUCTS = (*OBJECTS, *PROGRAMS, 'wc.map', 'xypm.map')


def source_project(project, kit, profile):
    project, app, receipt = check_project(project, kit / 'sdk', profile)
    require(app['id'] == 'xos.xypm' and app['language'] == 'cpp'
            and app['sources'] == ['src/' + name + '.cpp' for name in CPP],
            'expected the five-unit offline xypm production project')
    originals = native_glibc_inputs()
    originals['src/main.cpp'] = ROOT / 'src/user/programs/xypm.cpp'
    for name in ('xypm_recover.cpp', 'xypm_native.hpp', 'xypm_journal.hpp',
                 'xypm_transaction_impl.hpp', 'xypm_repository.hpp', 'xypm_repository_io.hpp'):
        originals['src/' + name] = ROOT / 'src/user/programs' / name
    for name in ('text.hpp', 'unicode_width_data.hpp'):
        originals['src/xos/' + name] = ROOT / 'src/user/include/xos' / name
    inputs = {name for name in receipt['inputs'] if name.startswith('src/')}
    require(inputs == {*originals, 'src/xypm_profile.hpp'}, 'unexpected xypm project sources')
    for name, original in originals.items():
        prefix = b'#define XYP_RECOVERY_LIBRARY 1\n' if name == 'src/xypm_recover.cpp' else b''
        require((project / name).read_bytes() == prefix + original.read_bytes(),
                'xypm source differs from this checkout: ' + name)
    # This generated file has no checked-in counterpart. Check all of it, not
    # just its identity macros, against the selected offline profile.
    features = ''.join('    if (!__builtin_strcmp(name,' + json.dumps(name) + ')) return true;\n'
                       for name in profile['features'])
    header = ('// SPDX-License-Identifier: LicenseRef-MITNC-1.0\n#pragma once\n#include <cstring>\n'
              '#define XYP_PACKAGE_PROFILE_ID ' + json.dumps(profile['id']) + '\n'
              'static inline bool xypm_profile_feature(const char* name) {\n'
              + features + '    return false;\n}\n'
              '#define XYP_PACKAGE_FEATURES(name) xypm_profile_feature(name)\n'
              '#define XYP_GLIBC_RUNTIME 1\n')
    require((project / 'src/xypm_profile.hpp').read_bytes() == header.encode(), 'unexpected xypm profile header')
    return {'/' + name: project / name for name in sorted(inputs)}, {
        'project_sha256': receipt['inputs']['xos_app.json'],
        'receipt_sha256': sha_file(project / 'build/build_receipt.json'),
        'source_builder_sha256': sha_file(ROOT / 'scripts/build_xypm.py'),
        'units': app['sources']}


def source_package(folder, profile):
    source = WC.relative_to(ROOT).as_posix()
    bodies = {PREFIX + 'wc.c': WC.read_bytes(), PREFIX + 'LICENSE': (ROOT / 'LICENSE').read_bytes(),
              PREFIX + 'receipt.json': canonical({'source': source, 'sha256': sha_file(WC)})}
    entries = [{'path': name, 'type': 'file', 'role': 'data', 'size': len(data),
                'sha256': hashlib.sha256(data).hexdigest()} for name, data in bodies.items()]
    receipt = next(item for item in entries if item['path'] == PREFIX + 'receipt.json')
    manifest = {'format_version': 1, 'id': PACKAGE, 'upstream_version': '1.0', 'revision': 0,
                'target_profile': profile['id'], 'required_features': [], 'runtime_dependencies': [],
                'files': entries, 'licenses': [PREFIX + 'LICENSE'], 'source': source,
                'build_receipt': {'path': receipt['path'], 'sha256': receipt['sha256']}}
    path = folder / 'wc_source.xpk'
    make_archive(path, manifest, bodies)
    checked = verify_package(path, profile)
    require(checked['manifest'] == manifest, 'wc source archive changed')
    return path, checked['sha256']


def link_inputs(file, phase, name, profile):
    # The g++ driver adds its own libraries before the shared Seed group.
    objects = ('wc',) if name == 'wc.map' else CPP
    libraries = [] if name == 'wc.map' else ['libstdc++.a', 'libm.a']
    libraries.extend(('libstdc++.a', 'libsupc++.a', 'libc.a', 'libm.a', 'libxos_terminal.a', 'libgcc.a'))
    if 'usr/lib/libgcc_eh.a' in profile['sdk_binding']['link_artifacts']:
        libraries.append('libgcc_eh.a')
    expected = ['/sysroot/usr/lib/' + item for item in (*GLIBC_CRT[:4], 'xos_stdio_receiver.o')]
    expected.extend('/out/' + phase + '/' + unit + '.o' for unit in objects)
    expected.extend('/sysroot/usr/lib/' + item for item in (*libraries, *GLIBC_CRT[4:]))
    actual = [line[5:] for line in file.read_text().splitlines() if line.startswith('LOAD ')]
    require(actual == expected, 'unexpected link inputs: ' + name)
    return actual


def read_outputs(work, disk_path, phase, profile, package_digest):
    records = {}
    with Disk(disk_path, work, read_only=True) as disk:
        require_recovered(disk)
        db = load_db(disk, profile, require_initialized=True)
        require(set(db['packages']) == {PACKAGE} and db['packages'][PACKAGE]['sha256'] == package_digest
                and verify_files(disk, db) == 3, 'source package ownership differs')
        source = disk.export(INSTALLED_SOURCE)
        require(sha_file(source) == sha_file(WC), 'installed wc source differs')
        source.unlink()
        for name in PRODUCTS:
            file = disk.export('/out/' + phase + '/' + name)
            records[name] = {'bytes': file.stat().st_size, 'sha256': sha_file(file)}
            if name in PROGRAMS:
                verify_elf(file)
                require_stdio_marker(file.read_bytes(), name)
            elif name in OBJECTS:
                target_object(file.read_bytes(), name)
            else:
                records[name]['load'] = link_inputs(file, phase, name, profile)
            file.unlink()
    return records


def boot(system, work, disk, role, identity, backend):
    guest = Guest(system / 'xos-install.iso', role, iso=True, work_disk=disk,
                  work_disk_backend=backend, log_dir=work)
    try:
        guest.expect(b'xos64> ', timeout=90)
        require(b'build=' + identity['build_id'].encode() in guest.output, 'guest build differs')
        send_bytes(guest, b'run\r')
        guest.expect_supervisor(trace=True, timeout=90)
        quiet_maintenance_guest(guest)
        return guest
    except BaseException:
        guest.close()
        raise


def exercise(guest, report, phase, digest, profile):
    baseline = resources(guest)
    report['baselines'][phase] = baseline
    data = WC.read_bytes()
    counts = '%d %d %d ' % (data.count(b'\n'), len(data.split()), len(data))

    def case(cmd, *, lines=(), text=(), code=0, timeout=180, marker=b'kind=exited code='):
        print(phase, cmd, flush=True)
        started = time.monotonic()
        result = command(guest, cmd, marker, timeout)
        duration = round(time.monotonic() - started, 3)
        if code is not None:
            check_result(result, code, tuple(line.encode() for line in lines))
        require(all(value.encode() in result for value in text), 'expected output missing: ' + cmd)
        after = resources(guest)
        require(after == baseline, 'resource drift: ' + cmd)
        report['cases'].append({'phase': phase, 'command': cmd, 'exit_code': code,
                                'seconds': duration, 'resources_after': after})
        # Each compilation can take tens of minutes under software emulation.
        # Keep completed commands visible even if the host is interrupted.
        (guest.log_dir / (phase + '_serial.log')).write_bytes(guest.output)
        (guest.log_dir / 'report.json').write_bytes(canonical(report))

    def run_wc(output, source):
        case('exec-file /out/' + output + '/wc ' + source, lines=(counts + source,))

    def info(output):
        case('exec-file /out/' + output + '/xypm info ' + PACKAGE,
             lines=('id: ' + PACKAGE, 'sha256: ' + digest, 'profile: ' + profile['id']))

    if phase == 'a':
        for tool in ('gcc', 'g++'):
            case('x86_64-elf-' + tool + ' --version', text=('16.2.0',))
        case('gmake --version', lines=('GNU Make 4.4.1',))
        for tool in ('as', 'ld'):
            case('x86_64-elf-' + tool + ' --version', text=('GNU', '2.47'))
        source, extra = '/src/wc.c', ''
    else:
        info('a')
        run_wc('a', INSTALLED_SOURCE)
        source, extra = INSTALLED_SOURCE, ' WC_SOURCE=' + INSTALLED_SOURCE
    make = 'gmake -B -r -f /src/rebuild.mk OUT=/out/' + phase
    case(make + extra + ' wc', text=(' -c ' + source, '/wc.map'), timeout=1800)
    run_wc(phase, source)
    case(make + ' xypm', text=tuple(' -c /src/' + stem + '.cpp' for stem in CPP) + ('/xypm.map',),
         timeout=7200)
    xypm = '/out/' + phase + '/xypm'
    case('exec-file ' + xypm + ' --version', lines=('xypm 0.4.0 (P3 offline repositories)',))
    verify = 'exec-file ' + xypm + ' verify /src/wc_source.xpk '
    case(verify + digest, lines=('Package verified: ' + PACKAGE, 'Files: 3', 'SHA-256: ' + digest))
    if phase == 'a':
        case(verify + '0' * 64, lines=('xypm: package SHA-256 mismatch',), code=3)
        case('exec-file /out/a/wc -q', lines=('wc: unsupported option -q',), code=2)
        case('maint-run ' + xypm + ' install /src/wc_source.xpk --sha256 ' + digest,
             marker=b'maintenance: completed', text=('committed transaction cleaned',), code=None, timeout=600)
        run_wc('a', INSTALLED_SOURCE)
    info(phase)
    case('sync', marker=b'[files] sync=ok', code=None)


def run(args):
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    disk = output / 'work.img'
    report = {'status': 'in_progress', 'cases': [], 'baselines': {}, 'outputs': {},
              'runner_sha256': sha_file(Path(__file__)), 'scope': 'x86_64_glibc_native_components'}
    try:
        system = args.system.resolve(strict=True)
        identity = report['system'] = system_identity(system)
        storage = report['storage'] = load_json(system / 'manifest.json')['storage_backend']
        backend = {'ata_primary_master': 'ata', 'virtio_blk_modern': 'virtio'}[storage['backend']]
        kit = args.kit.resolve(strict=True)
        profile, profile_digest = metadata_snapshot(kit / 'profile.json')
        sources, report['xypm'] = source_project(args.xypm_project, kit, profile)
        package, digest = source_package(output, profile)
        sources.update({'/src/wc.c': WC, '/src/rebuild.mk': RECIPE, '/src/wc_source.xpk': package})
        hashes = report['sources'] = {name: sha_file(path) for name, path in sources.items()}
        binding = report['application_sdk'] = {
            'profile_id': profile['id'], 'profile_file_sha256': profile_digest,
            'sdk_manifest_sha256': profile['sdk_binding']['sdk_manifest_sha256'],
            'sdk_tree_sha256': profile['sdk_binding']['sdk_tree_sha256'],
            'glibc_version': profile['sdk_binding']['libc_version']}
        make = load_json(args.make_receipt)
        require(all(sha_file(ROOT / name) == value for name, value in make['inputs'].items()),
                'GNU Make port changed since tool build')
        report['make'] = {key: make[key] for key in ('version', 'archive_sha256', 'signature_sha256',
                          'source_verified_signer', 'upstream_keyring_sha256')}
        report['make']['receipt_sha256'] = sha_file(args.make_receipt)
        report['donor_receipt_sha256'] = sha_file(FROZEN)
        create_fat32(disk, 512)
        with tempfile.TemporaryDirectory(dir=output) as temp:
            installed = stage_disk(disk, kit, profile, binding, args.donor_dir,
                                   args.make_receipt, Path(temp))
        report['seed'] = {'files': len(installed), 'inventory_sha256': hashlib.sha256(canonical(installed)).hexdigest(),
                          'tools': {name: installed[name] for name in (*TOOLS, '/usr/bin/gmake')}}
        with Disk(disk, output) as fat:
            install(fat, sources)
            for name in ('/tmp', '/out', '/out/a', '/out/b'):
                fat.command('mkdir', name)
            require(all(fat.info(path) is None for path in ('/usr/bin/xypm', '/usr/bin/wc', INSTALLED_SOURCE)),
                    'fresh disk has a prebuilt target or installed package')
        verify_installed(disk, hashes, output)
        report['initial_disk_sha256'] = sha_file(disk)
        for phase in ('a', 'b'):
            guest = boot(system, output, disk, phase, identity, backend)
            try:
                report['qemu'] = subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0]
                exercise(guest, report, phase, digest, profile)
            finally:
                guest.close()
            report[phase + '_disk_sha256'] = sha_file(disk)
            report['outputs'][phase] = read_outputs(output, disk, phase, profile, digest)
            if phase == 'a':
                with Disk(disk, output, read_only=True) as fat:
                    require(all(fat.info('/out/b/' + name) is None for name in PRODUCTS),
                            'second build outputs already exist')
        first, second = report['outputs']['a'], report['outputs']['b']
        require(read_outputs(output, disk, 'a', profile, digest) == first, 'original products changed on reboot')
        require(all(first[name] == second[name] for name in (*OBJECTS, *PROGRAMS)),
                'independent native builds differ')
        verify_installed(disk, {**installed, **hashes}, output)
        verify_system_identity(system, identity)
        require(source_project(args.xypm_project, kit, profile)[1] == report['xypm']
                and metadata_snapshot(kit / 'profile.json')[1] == profile_digest
                and all(sha_file(path) == hashes[name] for name, path in sources.items())
                and sha_file(args.make_receipt) == report['make']['receipt_sha256']
                and sha_file(FROZEN) == report['donor_receipt_sha256'], 'host inputs changed during acceptance')
        report['status'] = 'passed_native_component_rebuild'
    except Exception as error:
        report['status'] = 'failed'
        report['error'] = str(error)
        raise
    finally:
        (output / 'report.json').write_bytes(canonical(report))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('system', 'kit', 'donor-dir', 'make-receipt', 'xypm-project', 'output'):
        parser.add_argument('--' + option, required=True, type=Path)
    run(parser.parse_args())
