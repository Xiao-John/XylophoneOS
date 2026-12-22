#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build two static Linux ABI probes; record construction, not execution."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

root = Path(__file__).resolve().parents[1]

def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--output', required=True, type=Path)
    a = p.parse_args()
    assembler = shutil.which('x86_64-elf-as')
    linker = shutil.which('x86_64-elf-ld')
    if not assembler or not linker:
        p.error('x86_64-elf-as and x86_64-elf-ld required')
    a.output.mkdir(parents=True, exist_ok=False)
    tools = {}
    for name, executable in [('as', assembler), ('ld', linker)]:
        tools[name] = {'sha256': sha(Path(executable)), 'version': subprocess.check_output(
            [executable, '--version'], text=True, timeout=10).splitlines()[0]}
    reports = []
    for name, expected in [('write_exit', 'MWH_WRITE_RETURN_OK\n'), ('unknown_call', 'MWH_ENOSYS_OK\n')]:
        source = root / 'tests/fixtures/mwh' / (name + '.S')
        obj = a.output / (name + '.o')
        elf = a.output / (name + '.elf')
        subprocess.run([assembler, '--64', str(source), '-o', str(obj)], check=True, timeout=30)
        subprocess.run([linker, '-m', 'elf_x86_64', '-static', '-e', '_start', '-z', 'noexecstack',
                        str(obj), '-o', str(elf)], check=True, timeout=30)
        data = elf.read_bytes()
        h = struct.unpack('<16sHHIQQQIHHHHHH', data[:64])
        if h[0][:7] != b'\x7fELF\x02\x01\x01' or h[1:3] != (2, 62) or h[9] != 56:
            raise ValueError('unexpected ELF profile')
        segments = [struct.unpack_from('<IIQQQQQQ', data, h[5] + i*h[9]) for i in range(h[10])]
        if any(x[0] in (2, 3) for x in segments):
            raise ValueError('dynamic/interpreter dependency')
        if not any(x[0] == 1 and x[1] & 1 and x[3] <= h[4] < x[3]+x[6] for x in segments):
            raise ValueError('entry outside executable LOAD')
        reports.append({'name': name, 'source_sha256': sha(source), 'elf_sha256': sha(elf),
                        'bytes': len(data), 'expected_stdout': expected, 'expected_exit': 0})
    report = {'version': 1, 'status': 'built_and_elf_checked', 'linux_execution': 'not_run',
              'xos_execution': 'not_run', 'tools': tools, 'fixtures': reports}
    (a.output / 'report.json').write_text(json.dumps(report, indent=2)+'\n')
    files = {f.name: sha(f) for f in sorted(a.output.iterdir()) if f.is_file()}
    (a.output / 'manifest.json').write_text(json.dumps({'version': 1, 'files': files},indent=2)+'\n')
    print('MWH_F11_FIXTURES_BUILT=2; XOS_EXECUTION=not_run')

if __name__ == '__main__':
    main()
