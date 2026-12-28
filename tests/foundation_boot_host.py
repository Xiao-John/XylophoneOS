#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Production loader and streaming media checks, including retired size limits."""
import argparse
import hashlib
import json
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile
import tracemalloc

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import xos_bundle


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=ROOT / 'build/foundation_boot_host')
    parser.add_argument('--loader-only', action='store_true',
                        help='run the sanitized ELF reader fixtures separately from the media limits')
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    checks = []
    report = {'version': 1, 'status': 'failed', 'checks': checks, 'loader_only': args.loader_only,
              'scope': 'host production code with simulated syscalls; guest results are separate'}

    def run(name, command, env=None):
        result = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, env=env)
        (output / (name + '.log')).write_text(result.stdout)
        if result.returncode:
            raise AssertionError(name + ': ' + result.stdout[-3000:])
        return result.stdout

    try:
        flags = ['c++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-O1', '-g',
                 '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                 '-Isrc/shared/include', '-idirafter', 'src/user/include']
        sources = ['src/user/loader/load.cpp', 'src/user/loader/elf.cpp',
                   'src/user/sdk/file_client.cpp', 'src/user/sdk/text.cpp', 'src/user/arch/x86_64/tls.cpp']
        environment = dict(os.environ, ASAN_OPTIONS='detect_leaks=0')
        if sys.platform == 'darwin':
            # Mach-O requires explicit permission for these optional ELF
            # hooks. Keep missing non-optional symbols as link errors.
            flags += ['-Wl,-U,_xos_' + hook for hook in (
                'console_write_hook', 'dynamic_spawn_hook', 'file_request_id', 'file_session_exchange',
                'file_session_exchange_until', 'file_session_lock', 'file_session_lock_until',
                'file_session_unlock')]
        for name in ('loader_boot_reader', 'loader_file_reader'):
            binary = output / name
            run(name + '_build', [*flags, 'tests/' + name + '.cpp', *sources, '-o', str(binary)])
            run(name, [str(binary)], env=environment)
            checks.append({'name': name, 'passed': True, 'sanitizers': ['address', 'undefined']})
        if args.loader_only:
            report['status'] = 'passed'
            print('PASS loader boot and file readers with ASan and UBSan')
            return
        binary = output / 'boot_info_cases'
        run('boot_info_build', ['c++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                               '-Isrc/kernel/include', '-Isrc/shared/include', 'tests/boot_info_cases.cpp',
                               'src/kernel/core/boot_info.cpp', '-o', str(binary)])
        run('boot_info', [str(binary)])
        checks.append({'name': 'physical_payload_ranges_overflow_reserved_and_above_32m', 'passed': True})
        run('bundle_regression', [sys.executable, 'tests/test_xos_bundle.py'])
        run('iso_names', [sys.executable, 'tests/make_iso_names.py'])
        checks.append({'name': 'existing_bundle_and_iso_rejection_cases', 'passed': True})
        with tempfile.TemporaryDirectory(dir=output, prefix='media_') as folder:
            folder = Path(folder)
            dash, package = folder / 'dash.elf', folder / 'payload.xpk'
            dash.write_bytes(b'\x7fELF' + b'test' * 31)
            header = bytearray(512)
            header[257:263] = b'ustar\0'
            package.write_bytes(header)
            members = [(1, 'dash', dash), (4, 'payload.xpk', package)]
            small = folder / 'small.bin'
            xos_bundle.build_files(members, small)
            assert small.read_bytes() == xos_bundle.build([(t, n, p.read_bytes()) for t, n, p in members])
            with package.open('r+b') as stream:
                stream.truncate(40 * 1024 * 1024 + 333)
                stream.seek(-257, 2)
                stream.write(bytes(range(256)) + b'!')
            bundle = folder / 'large.bin'
            tracemalloc.start()
            info = xos_bundle.build_files(members, bundle)
            _, peak = tracemalloc.get_traced_memory()
            tracemalloc.stop()
            assert info['total_bytes'] > 32 * 1024 * 1024 and peak < 8 * 1024 * 1024
            assert info['members'][1]['sha256'].hex() == sha(package)
            limited_parse = (
                'import resource,sys,json;'
                'resource.setrlimit(resource.RLIMIT_AS,(48<<20,48<<20));'
                'sys.path.insert(0,sys.argv[1]);import xos_bundle;'
                'info=xos_bundle.parse_file(sys.argv[2]);'
                'print(json.dumps({"bytes":info["total_bytes"],'
                '"max_rss_kib":resource.getrusage(resource.RUSAGE_SELF).ru_maxrss}))')
            resident = json.loads(run('bundle_resident_limit', [sys.executable, '-c', limited_parse,
                                     str(ROOT / 'scripts'), str(bundle)]))
            assert resident['bytes'] == info['total_bytes']
            checks.append({'name': 'complete_bundle_parse_under_48m_address_space_limit', 'passed': True,
                           'max_rss_kib': resident['max_rss_kib'], 'address_limit_bytes': 48 << 20})
            checks.append({'name': 'streamed_bundle_above_32m_and_same_wire_layout', 'passed': True,
                           'bytes': info['total_bytes'], 'python_peak_bytes': peak,
                           'sha256': sha(bundle)})
            boot, loader, empty = folder / 'boot.bin', folder / 'loader.bin', folder / 'empty.bin'
            boot.write_bytes(bytes(510) + b'\x55\xaa')
            loader.write_bytes(bytes(5000))
            empty.write_bytes(b'')
            iso = folder / 'large.iso'
            run('large_iso', [sys.executable, 'scripts/make_iso.py', '--boot', str(boot),
                             '--loader', str(loader), '--loader-slot', '16384', '--kernel', str(empty),
                             '--file', 'DASH.ELF=' + str(bundle), '--output', str(iso)])
            with iso.open('rb') as stream:
                stream.seek(16 * 2048 + 158)
                root = struct.unpack('<I', stream.read(4))[0]
                stream.seek(root * 2048)
                directory = stream.read(2048)
                cursor = 0
                while directory[cursor]:
                    length = directory[cursor]
                    name_size = directory[cursor + 32]
                    if directory[cursor + 33:cursor + 33 + name_size] == b'DASH.ELF;1':
                        lba = struct.unpack_from('<I', directory, cursor + 2)[0]
                        size = struct.unpack_from('<I', directory, cursor + 10)[0]
                        break
                    cursor += length
                else:
                    raise AssertionError('streamed ISO extent missing')
                assert size == bundle.stat().st_size
                stream.seek(lba * 2048)
                digest = hashlib.sha256()
                remaining = size
                while remaining:
                    block = stream.read(min(remaining, 1 << 20))
                    assert block
                    digest.update(block)
                    remaining -= len(block)
                assert digest.hexdigest() == sha(bundle)
            checks.append({'name': 'streamed_iso_above_32m_exact_extent_hash', 'passed': True,
                           'iso_sha256': sha(iso)})
            huge_kernel = folder / 'oversized_legacy.bin'
            with huge_kernel.open('wb') as stream:
                stream.truncate(100 << 20)
            limited_script = ('import resource,runpy,sys;'
                              'resource.setrlimit(resource.RLIMIT_AS,(48<<20,48<<20));'
                              'sys.argv=sys.argv[1:];runpy.run_path(sys.argv[0],run_name="__main__")')
            prior_iso = sha(iso)
            rejected = subprocess.run([sys.executable, '-c', limited_script, 'scripts/make_iso.py',
                                       '--boot', str(boot), '--loader', str(loader), '--loader-slot', '16384',
                                       '--kernel', str(huge_kernel), '--output', str(iso)], cwd=ROOT,
                                      stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            assert rejected.returncode and 'real-mode budget' in rejected.stdout
            assert 'MemoryError' not in rejected.stdout and sha(iso) == prior_iso
            (output / 'oversized_legacy.log').write_text(rejected.stdout)
            checks.append({'name': 'oversized_firmware_stage_rejected_before_allocation', 'passed': True})
            previous = sha(bundle)
            package.write_bytes(b'bad package')
            try:
                xos_bundle.build_files(members, bundle)
                raise AssertionError('bad package accepted')
            except xos_bundle.BundleError:
                pass
            assert sha(bundle) == previous
            checks.append({'name': 'invalid_stream_does_not_replace_prior_container', 'passed': True})
        report['status'] = 'passed'
    finally:
        report['sources'] = {path: sha(ROOT / path) for path in [
            'src/user/loader/load.cpp', 'src/user/loader/image_reader.hpp', 'src/user/sdk/file_client.cpp',
            'src/boot/x86/kernel_loader_iso_file.asm', 'src/kernel/core/boot_info.cpp',
            'scripts/make_iso.py', 'scripts/xos_bundle.py']}
        (output / 'report.json').write_text(json.dumps(report, indent=2, sort_keys=True) + '\n')
    print(json.dumps(report, indent=2, sort_keys=True))


if __name__ == '__main__':
    main()
