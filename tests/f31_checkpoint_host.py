#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Replay the kernel recipe on the host and check a synced XOS build checkpoint."""
import argparse
from copy import deepcopy
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import tempfile
from unittest.mock import patch

import f31_kernel_rebuild_guest as native
from f31_bootstrap_media_guest import KERNEL, LAYOUT, compare
from prepare_glibc_gnu_seed import verify_installed
from process_wait_any_guest import verify_system_identity
from toolchain import tool
from xypm_format import require, sha_file
from xypm_image import Disk


def host_recipe(args, work, files, binding):
    config = work / 'native'
    output = work / 'objects'
    for name, source in files.items():
        if name.startswith('/native/'):
            target = config / name.removeprefix('/native/')
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
    # Replay the unshortened compiler commands, independent of the guest's
    # per-unit specs files and its startup-string limit.
    shutil.copyfile(config / 'full_units.mk', config / 'units.mk')
    output.mkdir()
    assembler = args.host_nasm.resolve(strict=True)
    version = subprocess.check_output([assembler, '-v'], text=True).strip()
    require(version.startswith('NASM version ' + binding['nasm']['version'] + ' '), 'NASM version mismatch')
    make = shutil.which('gmake') or shutil.which('make')
    require(make and b'GNU Make' in subprocess.check_output([make, '--version']), 'GNU Make is required')
    targets = [name for name in binding['objects'] if name.startswith('unit_')]
    subprocess.run([make, '-B', '-r', '-j1', '-f', config / 'kernel.mk',
                    'SRC=' + str(native.ROOT / 'src'), 'CFG=' + str(config), 'OUT=' + str(output),
                    'ASM=' + str(assembler), 'CXX=' + tool('g++'), 'LD=' + tool('ld'),
                    'STRIP=' + tool('strip'), 'CC_FOR_MEDIA=cc',
                    'CFLAGS_FOR_MEDIA=-O2 -std=c17 -Wall -Wextra -Werror',
                    'image_tool', 'assembly', *targets, 'link', 'iso'], cwd=work, check=True)
    # Only the temporary host map has host paths. Guest maps are always checked verbatim.
    link_map = output / 'kernel.map'
    link_map.write_text(link_map.read_text().replace(str(output) + '/', '/kernel/'))
    layout = native.verify_media(output, binding)
    comparison = native.compare_bootstrap(args.system, output, binding)
    require(comparison['equal_with_native_id'], 'replayed kernel differs outside its build ID')
    # A single changed byte in the text segment must be visible to the comparator.
    scratch = work / 'changed'
    scratch.mkdir()
    data = bytearray((output / 'kernel_boot.elf').read_bytes())
    phoff, = struct.unpack_from('<Q', data, 32)
    text_offset, = struct.unpack_from('<Q', data, phoff + 8)
    data[text_offset] ^= 1
    (scratch / 'kernel_boot.elf').write_bytes(data)
    require(not native.compare_bootstrap(args.system, scratch, binding)['equal_with_native_id'],
            'text segment change went undetected')
    return output, {'host_nasm': version, 'objects': len(binding['objects']),
                    'layout': layout, 'iso_sha256': sha_file(output / 'xos-install.iso'),
                    'comparison': comparison, 'changed_text_detected': True}


def compare_driver_commands(work, output, binding):
    """Check the actual compiler effects of the shorter invocation for every unit."""
    config = work / 'native'
    full = (config / 'full_units.mk').read_text().splitlines()
    flags = full[1].removeprefix('FLAGS := -specs=$(CFG)/kernel.specs ')
    headers = full[2].removeprefix('HEADERS := ')
    compact = work / 'compact'
    compact.mkdir()
    results = {}

    def option_bytes(arguments):
        run = subprocess.run([tool('g++'), '-###', *arguments], cwd=config, capture_output=True,
                             check=True, text=True)
        # The host reads the files from cwd. Count the actual /native/ prefix
        # of the guest invocation, and include the terminating NUL.
        values = [line.replace('-specs=', '-specs=/native/', 1) for line in run.stderr.splitlines()
                  if line.startswith('COLLECT_GCC_OPTIONS=')]
        require(values, 'cannot observe GCC options')
        return max(len(line.encode()) + 1 for line in values)

    def stripped(path):
        result = compact / 'stripped.o'
        subprocess.run([tool('objcopy'), '--strip-debug', path, result], check=True)
        return sha_file(result)

    for index, unit in enumerate(binding['units']):
        target = f'unit_{index:02d}.o'
        spec = f'u{index:02d}.specs'
        command = full[3 * index + 5].removeprefix('\t$(CXX) ')
        command = command.replace('$(FLAGS)', '-specs=kernel.specs ' + flags).replace('$(HEADERS)', headers)
        command = command.replace('$(CFG)', '/native').replace('$(SRC)', '/src').replace('$(OUT)', '/kernel')
        original = option_bytes(shlex.split(command.replace('$<', unit)))
        shortened = option_bytes(['-specs=' + spec, '-ffreestanding', '-c', unit, '-o', '/kernel/' + target])
        require(shortened <= 256, 'GCC options still exceed an XOS startup string')
        src = str(native.ROOT / 'src')
        options = (config / spec).read_text().replace('-I/native', '-I' + str(config))
        options = options.replace('-I/src', '-I' + src).replace('-ffile-prefix-map=/src=',
                                                              '-ffile-prefix-map=' + src + '=')
        (compact / spec).write_text(options)
        binary = compact / target
        subprocess.run([tool('g++'), '-specs=' + str(compact / spec), '-ffreestanding', '-c',
                        native.ROOT / unit[1:], '-o', binary], check=True)
        digest = stripped(binary)
        require(digest == stripped(output / target), 'shorter command changed object: ' + target)
        results[unit] = {'full_collect_gcc_options_bytes': original,
                         'compact_collect_gcc_options_bytes': shortened, 'matching_stripped_sha256': digest}
    return results


def compare_objects(disk, work, output, report):
    def inspect(path):
        stripped = work / 'stripped.o'
        subprocess.run([tool('objcopy'), '--strip-debug', path, stripped], check=True)
        return {'bytes': path.stat().st_size, 'sha256': sha_file(path),
                'stripped_bytes': stripped.stat().st_size, 'stripped_sha256': sha_file(stripped)}

    results = {}
    with Disk(disk, work, read_only=True) as fat:
        for name, expected in sorted(report['products'].items()):
            if not name.endswith('.o'):
                continue
            guest = inspect(fat.export('/kernel/' + name))
            host = inspect(output / name)
            require(guest['sha256'] == expected['sha256'] and guest['bytes'] == expected['bytes'],
                    'checkpoint object differs: ' + name)
            require(guest['stripped_sha256'] == host['stripped_sha256'],
                    'stripped guest and host objects differ: ' + name)
            results[name] = {'guest': guest, 'host_recipe': host}
    return results


def compare_bios(system, bios, work, output, binding):
    result = native.load_report(bios / 'report.json')
    require(result['status'] == 'passed_native_bios_with_bootstrap_kernel'
            and result['system'] == binding['system']
            and result['runner_sha256'] == sha_file(native.ROOT / 'tests/f31_bootstrap_media_guest.py')
            and [entry['cpus'] for entry in result['boots']] == [1, 4]
            and result['kernel_reused_sha256'] == sha_file(system / KERNEL),
            'unexpected bootstrap media result')
    require(set(result['products']) == {LAYOUT, *native.MEDIA}
            and all(sha_file(bios / name) == row['sha256']
                    for name, row in result['products'].items())
            and compare(system, bios, work, result['products']) == result['comparison'],
            'bootstrap media changed')
    matched = {name: sha_file(output / name) for name in (LAYOUT, *native.MEDIA[:2])}
    require(all(digest == result['products'][name]['sha256'] for name, digest in matched.items()),
            'host and guest using the same NASM version produced different boot code')
    # The bootstrap can have been assembled with another NASM release. Record
    # every changed byte instead of assuming equivalent files from a boot test.
    loader = native.MEDIA[1]
    original = (system / loader).read_bytes()
    rebuilt = (bios / loader).read_bytes()
    require(len(original) == len(rebuilt), 'bootstrap loader size changed')
    pairs = []
    offset = 0
    while offset < len(original):
        if original[offset] == rebuilt[offset]:
            offset += 1
            continue
        before = original[offset:offset + 2]
        after = rebuilt[offset:offset + 2]
        require(before in (b'\x67\x66', b'\x66\xf3') and before[::-1] == after,
                'unexpected bootstrap loader difference')
        pairs.append({'offset': offset, 'bootstrap': before.hex(), 'replay_and_guest': after.hex()})
        offset += 2
    return {'matching_guest_sha256': matched, 'bootstrap_loader_byte_swaps': pairs}


def resume_rejections(args, work, base, inputs):
    # Supply the already verified inputs to each case. An unexpected call into
    # the guest would be a test failure. Only a private malformed disk is used.
    staging = work / 'invalid'
    staging.mkdir()
    done = len(base['stages'])
    (staging / f'generation_{done}.img').write_bytes(b'truncated checkpoint')
    checks = []

    def reject(name, marker, *, mutate=None, stop_after=None):
        report = deepcopy(base)
        if mutate:
            mutate(report)
        native.record(staging / 'report.json', report)
        command = argparse.Namespace(**{**vars(args), 'output': staging, 'resume': True,
                                        'stop_after': stop_after})
        with patch.object(native, 'build_inputs', return_value=inputs), \
                patch.object(native, 'build_stage', side_effect=AssertionError('unexpected guest launch')):
            try:
                native.run(command)
            except ValueError as error:
                require(marker in str(error), 'wrong rejection for ' + name + ': ' + str(error))
                checks.append({'case': name, 'diagnostic': str(error)})
                return
        raise AssertionError('checkpoint accepted: ' + name)

    reject('unknown_stage', 'stop-after must name', stop_after='unknown')
    reject('repeated_stage', 'already completed', stop_after=base['stages'][0]['name'])
    reject('changed_runner', 'cannot resume', mutate=lambda r: r['binding'].update(runner_sha256='0' * 64))
    reject('changed_input', 'cannot resume',
           mutate=lambda r: r['binding']['source_files'].update({'/native/kernel.mk': '0' * 64}))
    reject('completed_build', 'cannot resume', mutate=lambda r: r.update(status='passed_native_kernel_boot'))
    reject('changed_order', 'checkpoint order', mutate=lambda r: r['stages'][0].update(name='link'))
    reject('truncated_disk', 'checkpoint disk differs')
    return checks


def run(args):
    args.output.parent.mkdir(parents=True, exist_ok=True)
    require(not args.output.exists(), 'expected a fresh result path')
    base = native.load_report(args.kernel / 'report.json')
    with tempfile.TemporaryDirectory(dir=args.output.parent) as folder:
        work = Path(folder).resolve()
        inputs = native.build_inputs(args, work)
        components, seed, files, binding = inputs
        plan = list(native.stages(binding['units']))
        done = len(base['stages'])
        require(base['status'] == 'verified_checkpoint' and base['binding'] == binding
                and 0 < done < len(plan)
                and [row['name'] for row in base['stages']] == [name for name, _, _ in plan[:done]]
                and set(base['products']) == {n for _, _, names in plan[:done] for n in names},
                'expected a complete intermediate checkpoint')
        disk = args.kernel / f'generation_{done}.img'
        require(sha_file(disk) == base['disk_sha256'], 'checkpoint disk differs')
        products = {'/kernel/' + name: row['sha256'] for name, row in base['products'].items()}
        verify_installed(disk, {**components['sources'], **seed, **binding['source_files'], **products}, work)
        rejections = resume_rejections(args, work, base, inputs)
        output, recipe = host_recipe(args, work, files, binding)
        objects = compare_objects(disk, work, output, base)
        commands = compare_driver_commands(work, output, binding)
        media = compare_bios(args.system, args.bios, work, output, binding) if args.bios else None
        verify_system_identity(args.system, binding['system'])
        require(sha_file(disk) == base['disk_sha256'] and base == native.load_report(args.kernel / 'report.json')
                and sha_file(args.components / 'work.img') == binding['component_disk']
                and all(sha_file(src) == binding['source_files'][name] for name, src in files.items()),
                'inputs changed during host replay')
        native.record(args.output, {'status': 'passed', 'runner_sha256': sha_file(Path(__file__)),
                                    'system': binding['system'], 'native_id': binding['native_id'],
                                    'checkpoint': base['stages'][-1]['name'], 'disk_sha256': base['disk_sha256'],
                                    'resume_rejections': rejections, 'host_recipe': recipe, 'objects': objects,
                                    'driver_comparison': commands, 'bootstrap_media': media})
        print('PASS', len(rejections), 'resume rejections,', len(objects), 'matching stripped objects')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('system', 'kit', 'components', 'nasm', 'host-nasm', 'donor-manifest',
                   'make-receipt', 'kernel', 'output'):
        parser.add_argument('--' + option, required=True, type=Path)
    parser.add_argument('--bios', type=Path, help='also compare the independently booted BIOS media')
    run(parser.parse_args())
