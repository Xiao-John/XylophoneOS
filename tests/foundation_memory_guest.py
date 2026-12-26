#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""F01/F07: one bound ISO, 1 GiB/5 GiB RAM and real display-copy recovery.

Run after building the current source tree. QEMU boots are deliberately serial;
this runner does not build or modify the supplied system artifacts. Output must
be an empty directory. All evidence hashes live in its flat root manifest.
"""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import struct
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
import boot_smoke
from boot_smoke import Guest
from make_work_disk import create_fat32
from process_smoke import command, resources
from task_smoke import pump, send_bytes

PROFILES = (('1g', '1G', ('pass', 'skip')), ('5g', '5G', ('pass', 'pass')))
THRESHOLDS = (512 << 20, 4 << 30)
SOURCE_SUFFIXES = ('.asm', '.s', '.sh', '.inc', '.py', '.cpp', '.hpp', '.c', '.h',
                   '.ld', '.json', '.lldb', '.patch')


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def source_hashes(root):
    # This is the build.py input set, including additions and deletions. Merely
    # verifying paths listed by an older manifest would accept a stale runner.
    paths = [root / name for name in ('Makefile', 'VERSION', 'LICENSE', 'NOTICE')]
    paths.extend(path for path in sorted((root / 'licenses').glob('*')) if path.is_file())
    for folder in ('src', 'scripts', 'tests', 'config'):
        paths.extend(path for path in sorted((root / folder).rglob('*'))
                     if path.suffix in SOURCE_SUFFIXES)
    return {path.relative_to(root).as_posix(): sha(path) for path in paths}


def bound_file(directory, relative):
    name = PurePosixPath(relative)
    require(relative and not name.is_absolute() and '..' not in name.parts and
            '\\' not in relative, 'Unsafe artifact path in system manifest')
    result = directory / relative
    require(result.resolve().is_relative_to(directory.resolve()),
            'Artifact escapes supplied system directory')
    return result


def verify_system(system, root=ROOT):
    manifest_path = system / 'manifest.json'
    manifest = json.loads(manifest_path.read_text())
    current = source_hashes(root)
    expected = manifest['sources']
    if current != expected:
        changed = sorted(name for name in current.keys() | expected.keys()
                         if current.get(name) != expected.get(name))
        raise AssertionError('System source manifest differs; rebuild first: ' +
                             ', '.join(changed[:12]))
    source_digest = manifest.get('source_sha256', manifest.get('source_digest', ''))
    require(re.fullmatch(r'[0-9a-f]{64}', source_digest) is not None and
            manifest['build_id'] == source_digest[:16], 'Invalid source/build identity')
    artifacts = manifest['artifacts']
    require('xos-install.iso' in artifacts, 'System manifest has no ISO')
    for name, info in artifacts.items():
        path = bound_file(system, name)
        require(path.stat().st_size == info['bytes'] and sha(path) == info['sha256'],
                'System artifact differs from manifest: ' + name)
    return {
        'build_id': manifest['build_id'],
        'source_sha256': source_digest,
        'system_manifest_sha256': sha(manifest_path),
        'iso_sha256': artifacts['xos-install.iso']['sha256'],
        'verified_source_files': len(current),
        'verified_artifact_files': len(artifacts),
    }


def no_guest_faults(output):
    """Allow only the one identity-bound startup isolation probe, if present."""
    failures = (b'[panic]', b'kind=faulted', b'result=failed', b'result=FAIL',
                b'checks=FAIL', b'high_page=fail', b'continuation invariant failure')
    found = [marker.decode() for marker in failures if marker in output]
    require(not found, 'Unexpected guest failure marker(s): ' + ', '.join(found))
    markers = list(re.finditer(rb'event=fault(?=[ \r\n]|$)', output))
    if not markers:
        return 0
    expected = (rb'^\[task\] event=fault pid=5 vector=14 rip=0x0000000040000060 '
                rb'cr2=0x0000000000100000 result=killed tid=5\r?$')
    faults = list(re.finditer(expected, output, re.MULTILINE))
    created = list(re.finditer(rb'^\[task\] event=created pid=5 ([^\r\n]*)\r?$',
                               output, re.MULTILINE))
    prompt = output.find(b'xsh> ')
    require(len(markers) == len(faults) == len(created) == 1 and
            created[0][1] == b'name=probe' and
            created[0].end() < faults[0].start() < faults[0].end() < prompt,
            'Unexpected fault: only the exact once-only startup probe is permitted')
    return 1


def high_memory_records(output, build_id, expected):
    boots = re.findall(rb'\[boot\] event=kernel_enter arch=x86_64 build=([0-9a-f]+)', output)
    require(boots == [build_id.encode()], 'Missing, duplicate or mismatched guest build identity')
    require(output.count(b'[vm] event=self_check result=pass ') == 1,
            'Missing or duplicate complete VM self-check')
    no_guest_faults(output)
    lines = re.findall(rb'\[physical-memory\] high_page=[^\r\n]*', output)
    require(len(lines) == len(THRESHOLDS), 'Missing or duplicate high-memory records')
    result = []
    for line, minimum, status in zip(lines, THRESHOLDS, expected):
        match = re.fullmatch(rb'\[physical-memory\] high_page=(pass|skip) '
                             rb'minimum=(0x[0-9a-f]+) (.*)', line)
        require(match is not None, 'Malformed high-memory record')
        require(match[1].decode() == status and int(match[2], 16) == minimum,
                'Unexpected high-memory threshold or pass/skip result')
        item = {'minimum': minimum, 'status': status, 'serial_record': line.decode()}
        if status == 'pass':
            detail = re.fullmatch(rb'physical=(0x[0-9a-f]+) managed_bytes=(\d+) metadata_bytes=(\d+)',
                                  match[3])
            require(detail is not None, 'Missing actual high-page allocation evidence')
            physical, managed, metadata = int(detail[1], 16), int(detail[2]), int(detail[3])
            require(minimum <= physical < (64 << 30) and physical % 4096 == 0 and
                    managed > minimum and 0 < metadata < managed,
                    'High-page address/capacity is outside the declared profile')
            item.update(physical=physical, managed_bytes=managed, metadata_bytes=metadata)
        else:
            require(match[3] == b'reason=no_free_RAM_in_range', 'Unexpected skip reason')
        result.append(item)
    return result


def expected_framebuffer():
    expected = bytearray(struct.pack('<I', 0x102030) * 800 * 600)

    def rect(x, y, width, height, color):
        row = struct.pack('<I', color) * width
        for yy in range(y, y + height):
            expected[(yy * 800 + x) * 4:(yy * 800 + x + width) * 4] = row

    for index, color in enumerate((0xe74c3c, 0xf39c12, 0xf1c40f, 0x2ecc71,
                                   0x1abc9c, 0x3498db, 0x9b59b6, 0xec70a6)):
        rect(40 + index * 70, 120, 56, 240 - index * 12, color)
    rect(4, 4, 12, 12, 0xabcdef)
    return expected


def stable_resources(guest, expected):
    samples = []
    # Teardown may finish on the next scheduler/reaper tick. A permanent leak
    # still fails; neither the expected baseline nor any delta is adjusted.
    for _ in range(8):
        actual = resources(guest)
        samples.append(actual)
        if actual == expected:
            return samples
        pump(guest, 0.1)
    raise AssertionError(f'Resources did not recover: expected={expected}, samples={samples}')


def display_check(guest, output, prefix):
    mode = re.findall(rb'\[display\][^\r\n]*width=800 height=600 stride=3200 '
                      rb'physical=(0x[0-9a-f]+) bytes=1920000[^\r\n]*', guest.output)
    require(len(mode) == 1, 'Expected one 800x600 VBE framebuffer')
    require(b'[display] backend=vbe fallback=1' in guest.output, 'Expected the VBE display profile')
    physical = int(mode[0], 16)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=60)
    command(guest, 'demo quiet', b'demo tasks', timeout=30)
    pump(guest, 1.6)
    baseline = resources(guest)
    start = len(guest.output)
    launched = command(guest, 'display-start', b'result=0', timeout=30)
    guest.expect(b'[display-service] ready file=denied block=denied spawn=denied',
                 start=start, timeout=30)
    service_match = re.search(rb'\[display-start\] pid=(\d+) result=0', launched)
    require(service_match is not None, 'Missing display service process identity')
    service = int(service_match[1])
    with_service = resources(guest)
    checked = command(guest, 'exec gfxdemo check', b'kind=exited code=0', timeout=90)
    require(checked.count(b'[gfx] checks=pass') == 1 and
            len(re.findall(rb'\[gfx-check\] [^\r\n]*=pass', checked)) == 23 and
            b'=FAIL' not in checked, 'Display client checks did not all pass')
    client_recovery = stable_resources(guest, with_service)
    framebuffer = output / (prefix + '_framebuffer.bin')
    guest.qmp('pmemsave', {'val': physical, 'size': 1920000, 'filename': str(framebuffer)})
    require(framebuffer.read_bytes() == expected_framebuffer(),
            'Full/dirty display present differs from the expected device bytes')
    command(guest, 'exec gfxdemo stop', b'kind=exited code=0', timeout=30)
    command(guest, f'wait {service}', b'kind=exited code=0', timeout=30)
    service_recovery = stable_resources(guest, baseline)
    startup_probe_faults = no_guest_faults(guest.output)
    return {
        'status': 'passed', 'service_pid': service, 'checks': 23,
        'baseline': baseline, 'with_service': with_service,
        'after_client_samples': client_recovery, 'after_service_samples': service_recovery,
        'framebuffer_file': framebuffer.name, 'verified_framebuffer_bytes': 1920000,
        'framebuffer_physical': physical,
        'expected_startup_probe_faults': startup_probe_faults,
        'path': 'gfxdemo full + dirty present -> display_present_channel -> display::write',
    }


def command_recipe(arguments, system, disk, guest):
    # QEMU doubles commas in drive filenames. Match the encoded filename
    # before the system directory in case the work disk is kept under it.
    substitutions = [(str(disk).replace(',', ',,'), '${WORK_DISK}'),
                     (guest.qmp_path, '${QMP_ENDPOINT}'), (str(system), '${SYSTEM}')]
    result = ['${QEMU}']
    for argument in arguments[1:]:
        for old, new in substitutions:
            if old:
                argument = argument.replace(old, new)
        result.append(argument)
    return result


def run_profile(system, output, binding, profile, report, tool_bindings):
    name, memory, expected = profile
    receipt = {'profile': name, 'qemu_memory': memory, 'status': 'failed',
               'serial_log': name + '_serial.log', 'qemu_log': name + '_qemu.log'}
    report['profiles'].append(receipt)
    original = boot_smoke.qemu_command

    def configured_qemu(*args, **kwargs):
        arguments = original(*args, **kwargs)
        require(arguments.count('-m') == 1, 'Expected one QEMU memory option')
        arguments[arguments.index('-m') + 1] = memory
        return arguments

    guest = None
    try:
        with tempfile.TemporaryDirectory(prefix='xos_foundation_' + name + '_') as temporary:
            disk = Path(temporary) / 'work.img'
            create_fat32(disk, 512)
            require(sha(system / 'xos-install.iso') == binding['iso_sha256'],
                    'ISO changed between guest profiles')
            with patch.object(boot_smoke, 'qemu_command', configured_qemu):
                guest = Guest(system / 'xos-install.iso', name, work_disk=disk,
                              iso=True, log_dir=output)
            receipt['qemu_command_recipe'] = command_recipe(guest.command, system, disk, guest)
            executable = Path(guest.command[0]).resolve()
            tool_bindings[name] = {'executable_sha256': sha(executable)}
            version = subprocess.check_output([str(executable), '--version'], text=True, timeout=10)
            (output / (name + '_qemu_version.txt')).write_text(version)
            guest.expect(b'xos64> ', timeout=120)
            receipt['high_memory'] = high_memory_records(bytes(guest.output), binding['build_id'], expected)
            receipt['display'] = display_check(guest, output, name)
            # Reparse the complete run: a second boot or late fault cannot be
            # hidden by an earlier success marker.
            high_memory_records(bytes(guest.output), binding['build_id'], expected)
            require(guest.process.poll() is None, 'QEMU exited before the final live check')
            receipt['status'] = 'passed'
    finally:
        if guest is not None:
            guest.close()


def write_report(output, report, binding, tools):
    (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    files = {path.relative_to(output).as_posix(): sha(path)
             for path in sorted(output.rglob('*')) if path.is_file() and path.name != 'manifest.json'}
    # External source/artifact/tool bindings belong to this single root too;
    # report/log/pixel leaves never embed hashes of one another.
    root = {'version': 1, 'files': files, 'external_bindings': {'system': binding, 'qemu': tools}}
    temporary = output / 'manifest.json.tmp'
    temporary.write_text(json.dumps(root, indent=2) + '\n')
    temporary.replace(output / 'manifest.json')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, default=ROOT / 'build')
    parser.add_argument('--output', type=Path, default=ROOT / 'build/foundation_memory_guest')
    args = parser.parse_args()
    system, output = args.system.resolve(), args.output.resolve()
    require(output != system and not system.is_relative_to(output),
            'Output cannot contain or replace the system directory')
    output.mkdir(parents=True, exist_ok=True)
    require(not any(output.iterdir()), 'Output must be empty; use a new run directory')
    report = {'suite': 'foundation_memory_display', 'status': 'failed', 'profiles': [],
              'not_run': ['hardware', 'SMP', 'alternate_display_backends', 'long_term_stress']}
    binding, tools = {}, {}
    try:
        binding = verify_system(system)
        report['build_id'] = binding['build_id']
        report['source_and_artifact_binding_before'] = 'passed'
        report['git_commit'] = subprocess.check_output(
            ['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True, timeout=10).strip()
        for profile in PROFILES:
            run_profile(system, output, binding, profile, report, tools)
        require(verify_system(system) == binding, 'System identity changed during the run')
        report['source_and_artifact_binding_after'] = 'passed'
        report['status'] = 'passed'
        print('PASS: one bound ISO; 1 GiB / 5 GiB high-memory and display recovery')
        return 0
    except (Exception, KeyboardInterrupt) as error:
        report['error'] = str(error)
        print('FAIL: ' + str(error), file=sys.stderr)
        return 1
    finally:
        write_report(output, report, binding, tools)


if __name__ == '__main__':
    raise SystemExit(main())
