# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Focused production Files/application-volume recovery seam with two real layouts."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

from host_tools import gc_sections_flags

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from make_work_disk import make_image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    flags = [os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-g',
             '-ffunction-sections', '-fdata-sections', '-DXOS_BLOCK_NVME_INSTANCE=49',
             '-DXOS_APPLICATION_VOLUME_BLOCKS=256',
             '-I', str(ROOT / 'src/shared/include'), '-I', str(ROOT / 'src/third_party/fatfs'),
             '-I', str(ROOT / 'src/user'), '-idirafter', str(ROOT / 'src/user/include')]
    if args.sanitize:
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer']
    sources = ['src/third_party/fatfs/ff.c', 'src/user/services/fatfs_unicode.cpp',
               'src/user/loader/elf.cpp', 'src/user/sdk/file_client.cpp',
               'src/user/storage/application_volume.cpp', 'src/user/storage/application_files.cpp',
               'src/user/services/application_files_service.cpp', 'src/user/services/application_files_native.cpp']
    fixture = 'tests/fixtures/file_semantics/application_storage_recovery_host.cpp'
    common = []
    # Only the native adapter and dispatcher depend on the sealed extent start.
    for path in sources[:-1]:
        source = ROOT / path
        obj = output / (source.stem + '.o')
        extra = ['-x', 'c++', '-w'] if source.suffix == '.c' else []
        subprocess.run([*flags, *extra, '-c', str(source), '-o', str(obj)], check=True)
        common.append(str(obj))
    environment = os.environ.copy()
    if args.sanitize:
        environment['ASAN_OPTIONS'] = environment.get('ASAN_OPTIONS', '') + ':detect_leaks=0'
    disk = output / 'fat_prefix.img'
    disk.write_bytes(make_image())
    report = {'status': 'passed', 'sanitizers': args.sanitize,
              'scope': 'actual Files dispatcher, native application adapter and SDK; injected block/kernel transport',
              'guest': 'not_run_by_this_runner', 'runs': []}
    for name, start in (('application4kn', 0), ('fat512_application', 4096)):
        binary = output / name
        native = ROOT / sources[-1]
        subprocess.run([*flags, f'-DXOS_APPLICATION_VOLUME_START={start}', str(ROOT / fixture),
                        str(native), *common, *gc_sections_flags(), '-o', str(binary)], check=True)
        run = subprocess.run([str(binary), str(disk)], capture_output=True, text=True, env=environment)
        report['runs'].append({'layout': name, 'status': 'passed' if not run.returncode else 'failed',
                               'stdout': run.stdout, 'stderr': run.stderr})
        print(run.stdout, end='')
        if run.returncode:
            report['status'] = 'failed'
            break
    source_paths = sources + [fixture, 'tests/fixtures/file_semantics/file_semantics.cpp',
        'src/user/services/files.cpp', 'src/user/services/application_files_service.hpp',
        'src/user/services/block_backend.hpp', 'src/user/storage/application_volume.hpp',
        'src/user/storage/application_files.hpp', 'src/user/include/xos/application_file.hpp',
        'src/shared/include/xos/application_file_abi.hpp', 'tests/application_storage_recovery_host.py']
    report['sources'] = {path: hashlib.sha256((ROOT / path).read_bytes()).hexdigest() for path in source_paths}
    (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    files = {path.name: hashlib.sha256(path.read_bytes()).hexdigest()
             for path in sorted(output.iterdir()) if path.is_file() and path.name != 'manifest.json'}
    (output / 'manifest.json').write_text(json.dumps({'version': 1, 'files': files}, indent=2) + '\n')
    if report['status'] != 'passed':
        raise SystemExit(report['runs'][-1]['stderr'] or 'fixture failed')


if __name__ == '__main__':
    main()
