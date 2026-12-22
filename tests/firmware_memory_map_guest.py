#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Execute the production real-mode normalizer on adversarial firmware maps."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import random
import struct
import subprocess

ROOT = Path(__file__).resolve().parents[1]
LIMIT = (1 << 64) - 1


def region(base, length, kind=1, attributes=1):
    return (base, length, kind, attributes)


def reference(regions):
    if not 1 <= len(regions) <= 64 or any(
            not length or base + length > LIMIT or not 1 <= kind <= 5 or attributes != 1
            for base, length, kind, attributes in regions):
        return None
    boundaries = sorted({value for base, length, _, _ in regions
                         for value in (base, base + length)})
    result = []
    for begin, end in zip(boundaries, boundaries[1:]):
        kinds = [kind for base, length, kind, _ in regions
                 if base <= begin and end <= base + length]
        if not kinds:
            continue
        kind = max(kinds)
        if result and result[-1][0] + result[-1][1] == begin and result[-1][2] == kind:
            previous = result.pop()
            result.append(region(previous[0], end - previous[0], kind))
        else:
            result.append(region(begin, end - begin, kind))
    return result if len(result) <= 64 else None


def cases():
    fixtures = [
        ('unsorted_merge', [region(0x4000, 0x2000), region(0x1000, 0x3000)]),
        ('reserved_inside_ram', [region(0, 0x10000), region(0x3000, 0x2000, 2)]),
        ('nested_non_ram', [region(0, 0x10000), region(0x1000, 0x8000, 2),
                            region(0x2000, 0x6000, 3), region(0x3000, 0x4000, 4),
                            region(0x4000, 0x2000, 5)]),
        ('duplicate_ram', [region(0x1000, 0x9000)] * 64),
        ('low_word_carry', [region(0xfffff000, 0x4000), region(0xffffffff, 2, 2)]),
        ('sparse_high_ram', [region(0, 0x10000), region(1 << 40, 0x10000)]),
        ('highest_endpoint', [region(LIMIT - 0x10000, 0x10000),
                              region(LIMIT - 0x2000, 0x1000, 5)]),
        ('overflow', [region(LIMIT - 10, 11)]),
        ('empty', []), ('zero_length', [region(0x1000, 0)]),
        ('bad_kind', [region(0x1000, 0x1000, 6)]),
        ('disabled', [region(0x1000, 0x1000, 1, 0)]),
        ('input_capacity', [region(i * 0x2000, 0x1000) for i in range(65)]),
        ('output_capacity', [region(0, 1 << 20)] +
                            [region(i * 0x2000 + 0x1000, 0x1000, 2) for i in range(32)]),
        ('exact_output_budget', [region(i * 0x2000, 0x1000) for i in range(64)]),
    ]
    randomizer = random.Random(0xF012026)
    for index in range(80):
        offset = randomizer.choice((0, (1 << 32) - 8192, 1 << 40, LIMIT - (1 << 24)))
        rows = [region(offset + randomizer.randrange(8192), randomizer.randrange(1, 8193),
                       randomizer.randrange(1, 6)) for _ in range(randomizer.randrange(1, 25))]
        randomizer.shuffle(rows)
        fixtures.append((f'random_{index:02d}', rows))
    return fixtures


def bytes_directive(rows):
    raw = b''.join(struct.pack('<QQII', *row) for row in rows)
    return '\n'.join('db ' + ','.join(str(value) for value in raw[index:index + 24])
                     for index in range(0, len(raw), 24))


def assembly(batch):
    blocks, data = [], []
    for index, (_, rows) in enumerate(batch):
        expected = reference(rows)
        blocks.extend([f'mov si, input_{index}', 'mov di, memory_map_address',
                       f'mov cx, {len(rows) * 12}', 'rep movsw',
                       f'mov dword [boot_info_address + 16], {len(rows)}',
                       'mov dword [boot_info_address + 52], 1',
                       'call normalize_memory_map'])
        if expected is None:
            blocks.extend(['jnc failed', 'cmp dword [boot_info_address + 16], 0',
                           'jne failed', 'cmp dword [boot_info_address + 52], 0', 'jne failed'])
        else:
            blocks.extend(['jc failed', f'cmp dword [boot_info_address + 16], {len(expected)}',
                           'jne failed', 'mov si, memory_map_address', f'mov di, expected_{index}',
                           f'mov cx, {len(expected) * 12}', 'repe cmpsw', 'jne failed'])
        blocks.extend(["mov al, '.'", 'out 0xe9, al'])
        data += [f'input_{index}:', bytes_directive(rows), f'expected_{index}:',
                 bytes_directive(expected or [])]
    return '''bits 16
section .boot start=0 vstart=0x7c00
cli
xor ax, ax
mov ds, ax
mov es, ax
mov ss, ax
mov sp, 0x7c00
cld
mov [drive], dl
mov si, dap
mov ah, 0x42
sti
int 0x13
jc boot_failed
jmp 0:0x8000
boot_failed:
mov al, 0x11
out 0xf4, al
cli
hlt
drive db 0
align 4
dap: db 0x10, 0
dw (stage_end - stage_start + 511) / 512
dw 0x8000, 0
dq 1
times 510 - ($ - $$) db 0
dw 0xaa55
section .stage start=512 vstart=0x8000
stage_start:
cli
xor ax, ax
mov ds, ax
mov es, ax
cld
%define memory_map_address 0x6000
%define boot_info_address 0x6800
''' + '\n'.join(blocks) + '''
mov si, passed_message
call print
mov al, 0x10
out 0xf4, al
halt: hlt
jmp halt
failed:
mov si, failed_message
call print
mov al, 0x11
out 0xf4, al
jmp halt
print:
lodsb
test al, al
jz .done
out 0xe9, al
jmp print
.done: ret
passed_message: db 'F01_MEMORY_MAP_PASS', 10, 0
failed_message: db 'F01_MEMORY_MAP_FAIL', 10, 0
%include "memory_map.inc"
''' + '\n'.join(data) + '''
stage_end:
times ((($ - $$) + 511) / 512) * 512 - ($ - $$) db 0
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=ROOT / 'build/firmware_memory_map_guest')
    parser.add_argument('--source-commit', help='Caller-recorded base commit; source file hashes remain authoritative')
    args = parser.parse_args()
    if args.source_commit and (len(args.source_commit) != 40 or
                               any(c not in '0123456789abcdef' for c in args.source_commit)):
        parser.error('--source-commit requires a full lowercase Git SHA')
    args.output.mkdir(parents=True, exist_ok=True)
    all_cases = cases()
    receipts = []
    images = []
    for begin in range(0, len(all_cases), 10):
        batch = all_cases[begin:begin + 10]
        source = args.output / f'normalizer_{begin:03}.asm'
        image = source.with_suffix('.img')
        source.write_text(assembly(batch))
        subprocess.run([os.environ.get('NASM', 'nasm'), '-f', 'bin', '-Wall',
                        '-Wno-reloc-abs-word', '-Wno-reloc-abs-dword', '-Werror',
                        '-I', str(ROOT / 'src/boot/x86') + '/', str(source), '-o', str(image)], check=True)
        command = [os.environ.get('QEMU', 'qemu-system-x86_64'), '-machine', 'pc', '-m', '16M',
                   '-accel', 'tcg', '-display', 'none', '-serial', 'none', '-monitor', 'none',
                   '-no-reboot', '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x04',
                   '-debugcon', 'stdio', '-snapshot', '-drive', f'file={image},format=raw,if=ide']
        environment = dict(os.environ, TMPDIR=str(args.output.resolve()))
        completed = subprocess.run(command, capture_output=True, text=True, timeout=20,
                                   env=environment)
        source.with_suffix('.serial.log').write_text(completed.stdout + completed.stderr)
        if completed.returncode != 33 or 'F01_MEMORY_MAP_PASS' not in completed.stdout:
            raise SystemExit(f'production normalizer failed batch {begin}: {completed.stdout} {completed.stderr}')
        images.append({'name': image.name, 'sha256': hashlib.sha256(image.read_bytes()).hexdigest(),
                       'serial': source.with_suffix('.serial.log').name,
                       'exit_status': completed.returncode})
        receipts.extend({'name': name, 'status': 'pass', 'normalization':
                         'rejected' if reference(rows) is None else 'canonical'} for name, rows in batch)
    report = {'schema': 1, 'status': 'passed', 'scope': 'production_real_mode_firmware_map',
              'base_commit': args.source_commit,
              'source_files': {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest()
                               for name in ('src/boot/x86/memory_map.inc', 'src/boot/x86/kernel_loader.asm',
                                            'src/boot/x86/kernel_loader_iso.asm', 'src/boot/x86/kernel_loader_iso_file.asm',
                                            'tests/firmware_memory_map_guest.py')},
              'tools': {'nasm': subprocess.check_output([os.environ.get('NASM', 'nasm'), '-v'], text=True).strip(),
                        'qemu': subprocess.check_output([os.environ.get('QEMU', 'qemu-system-x86_64'), '--version'],
                                                        text=True).splitlines()[0]},
              'images': images,
              'cases': receipts,
              'not_run': ['physical_firmware', 'uefi', 'full_kernel_combination']}
    (args.output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f'PASS production firmware map: {len(receipts)} cases in real-mode QEMU')


if __name__ == '__main__':
    main()
