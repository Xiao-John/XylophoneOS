#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Prepare official locked Linux headers/CRT and build a Linux pthread consumer."""
import argparse
import hashlib
import io
import json
import os
import shlex
import shutil
from pathlib import Path, PurePosixPath
import subprocess
import tempfile
import tarfile
import urllib.request

root = Path(__file__).resolve().parents[1]
lock_path = root / 'tests/fixtures/mwh/thread_inputs.json'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def inventory(directory):
    return {str(p.relative_to(directory)): sha(p) for p in sorted(directory.rglob('*')) if p.is_file()}


def verify(directory):
    receipt = json.loads((directory / 'receipt.json').read_text())
    assert receipt['lock_sha256'] == sha(lock_path)
    assert inventory(directory / 'sysroot') == receipt['files']
    return receipt


def prepare(output):
    lock = json.loads(lock_path.read_text())
    output.mkdir(parents=True, exist_ok=False)
    sysroot = output / 'sysroot'
    sysroot.mkdir()
    total = 0
    archives = []
    with tempfile.TemporaryDirectory(prefix='mwh_thread_archives_') as temporary:
        for index, archive in enumerate(lock['archives']):
            assert archive['bytes'] < 4 * 1024 * 1024
            with urllib.request.urlopen(archive['url'], timeout=60) as response:
                data = response.read(archive['bytes'] + 1)
            assert len(data) == archive['bytes'] and hashlib.sha256(data).hexdigest() == archive['sha256']
            package = Path(temporary) / f'{index}.deb'
            package.write_bytes(data)
            members = subprocess.check_output(['ar', 't', str(package)], text=True).splitlines()
            compressed_name, = [name for name in members if name.startswith('data.tar.')]
            compressed = subprocess.check_output(['ar', 'p', str(package), compressed_name])
            if compressed_name.endswith('.zst'):
                unpacked = subprocess.run(['zstd', '-dc'], input=compressed, capture_output=True, check=True).stdout
                assert len(unpacked) <= 64 * 1024 * 1024
                container = tarfile.open(fileobj=io.BytesIO(unpacked))
            else:
                container = tarfile.open(fileobj=io.BytesIO(compressed), mode='r:*')
            with container:
                seen = set()
                for member in container:
                    name = member.name.removeprefix('./')
                    path = PurePosixPath(name)
                    if path.is_absolute() or '..' in path.parts:
                        raise ValueError('invalid archive path')
                    if not (any(name.startswith(prefix) for prefix in archive['prefixes']) or name in archive['files']):
                        continue
                    if member.isdir():
                        continue
                    if not member.isreg():
                        raise ValueError('selected input must be a regular file: ' + name)
                    total += member.size
                    assert total < 32 * 1024 * 1024
                    content = container.extractfile(member).read(member.size + 1)
                    assert len(content) == member.size
                    target = sysroot / name
                    target.parent.mkdir(parents=True, exist_ok=True)
                    if target.exists() and target.read_bytes() != content:
                        raise ValueError('conflicting official input: ' + name)
                    target.write_bytes(content)
                    seen.add(name)
                assert set(archive['files']) <= seen
            archives.append({key: archive[key] for key in ('package', 'version', 'url', 'bytes', 'sha256')})
    receipt = {'version': 1, 'status': 'prepared_not_run', 'lock_sha256': sha(lock_path),
               'archives': archives, 'files': inventory(sysroot), 'selected_bytes': total}
    (output / 'receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')
    verify(output)
    print('MWH_THREAD_INPUTS_VERIFIED', len(receipt['files']), total)


def build_probe(inputs, runtime, output, fixture='pthread_probe'):
    if fixture not in ('pthread_probe', 'signal_probe', 'restart_probe', 'altstack_probe',
                       'sleep_probe', 'suspend_probe', 'wake_op_probe', 'capacity_probe', 'sigwait_probe',
                       'fd_probe', 'eventfd_probe', 'poll_probe', 'epoll_probe', 'socket_probe', 'rights_probe',
                       'seqpacket_probe', 'pwait_probe', 'memfd_probe', 'pipe_probe', 'ipc_mix_probe', 'process_probe'):
        raise ValueError('unknown MWH glibc fixture: ' + fixture)
    receipt = verify(inputs)
    runtime_lock = json.loads((root / 'tests/fixtures/mwh/dynamic_inputs.json').read_text())
    for name in ('lib/x86_64-linux-gnu/libc.so.6', 'lib64/ld-linux-x86-64.so.2'):
        assert sha(runtime / 'rootfs' / name) == runtime_lock['files'][name]['sha256']
    output.mkdir(parents=True, exist_ok=False)
    source = root / 'tests/fixtures/mwh' / (fixture + '.c')
    object_file = output / (fixture + '.o')
    executable = output / (fixture + '.elf')
    cc = 'x86_64-elf-gcc'
    environment = os.environ.copy()
    for key in ('CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH', 'LIBRARY_PATH', 'COMPILER_PATH', 'GCC_EXEC_PREFIX'):
        environment.pop(key, None)
    headers = subprocess.check_output([cc, '-print-file-name=include'], text=True, env=environment).strip()
    libgcc = Path(subprocess.check_output([cc, '-print-libgcc-file-name'], text=True, env=environment).strip())
    sysroot = inputs / 'sysroot'
    library = sysroot / 'usr/lib/x86_64-linux-gnu'
    commands = [[cc, '-std=c11', '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-D_GNU_SOURCE', '-fPIE',
                 '-fno-stack-protector', '-nostdinc', '-isystem', str(sysroot / 'usr/include'),
                 '-isystem', str(sysroot / 'usr/include/x86_64-linux-gnu'), '-isystem', headers,
                 '-MD', '-MF', str(output / 'dependencies.d'), '-c', str(source), '-o', str(object_file)],
                [cc, '-nostdlib', '-pie', '-Wl,--build-id=none,--no-undefined,-z,noexecstack,-z,max-page-size=4096',
                 '-Wl,--dynamic-linker,/lib64/ld-linux-x86-64.so.2', '-Wl,-rpath-link,' + str(runtime / 'rootfs/lib64'), str(library / 'Scrt1.o'), str(library / 'crti.o'),
                 str(object_file), str(runtime / 'rootfs/lib/x86_64-linux-gnu/libc.so.6'),
                 str(library / 'libc_nonshared.a'), str(libgcc), str(library / 'crtn.o'), '-o', str(executable)]]
    with (output / 'build.log').open('w') as log:
        for command in commands:
            subprocess.run(command, check=True, env=environment, stdout=log, stderr=subprocess.STDOUT)
    verify(inputs)
    roots = [(str(inputs), '$THREAD_INPUTS'), (str(runtime), '$MWH_INPUTS'),
             (str(output), '$OUTPUT'), (str(root), '$SOURCE'), (headers, '$COMPILER_INCLUDE'),
             (str(libgcc), '$LIBGCC')]
    def portable(value):
        for prefix, alias in roots:
            if value == prefix or value.startswith(prefix + '/'):
                return alias + value[len(prefix):]
        if value.startswith('-Wl,-rpath-link,'):
            return '-Wl,-rpath-link,' + portable(value[len('-Wl,-rpath-link,'):])
        return value
    dependencies = shlex.split((output / 'dependencies.d').read_text().replace('\\\n', ' '))[1:]
    dependency_hashes = {portable(name): sha(Path(name)) for name in dependencies}
    compiler = Path(shutil.which(cc)).resolve(strict=True)
    linker = Path(shutil.which('x86_64-elf-ld')).resolve(strict=True)
    report = {'status': 'built_not_run', 'source_sha256': sha(source), 'input_receipt_sha256': sha(inputs / 'receipt.json'),
              'builder_sha256': sha(Path(__file__)), 'dependency_sha256': dependency_hashes,
              'compiler_sha256': sha(compiler), 'linker_sha256': sha(linker),
              'command_roots': {'$THREAD_INPUTS': 'prepared official sysroot directory', '$MWH_INPUTS': 'verified dynamic input directory',
                                '$OUTPUT': 'this fixture build directory', '$SOURCE': 'repository root',
                                '$COMPILER_INCLUDE': 'compiler intrinsic include directory', '$LIBGCC': 'compiler runtime archive'},
              'input_lock_sha256': receipt['lock_sha256'], 'elf_sha256': sha(executable),
              'runtime': {name: runtime_lock['files'][name] for name in ('lib/x86_64-linux-gnu/libc.so.6', 'lib64/ld-linux-x86-64.so.2')},
              'compiler': subprocess.check_output([cc, '--version'], text=True, env=environment).splitlines()[0],
              'compiler_target': subprocess.check_output([cc, '-dumpmachine'], text=True, env=environment).strip(),
              'libgcc_sha256': sha(libgcc), 'commands': [[portable(arg) for arg in command] for command in commands]}
    (output / 'receipt.json').write_text(json.dumps(report, indent=2) + '\n')
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    prepare(args.output.absolute())
