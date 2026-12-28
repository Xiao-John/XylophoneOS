#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Prepare locked Ubuntu XCB headers and DSOs and build a Linux X11 client."""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tarfile
from tempfile import TemporaryDirectory
import urllib.request

from glibc_g1_probe import clean_build_environment
from prepare_mwh_thread_inputs import inventory, sha
from release_inputs import canonical_relative, regular_sha256


root = Path(__file__).resolve().parents[1]
fixtures = root / 'tests/fixtures/mwh'
lock_path = fixtures / 'x11_inputs.json'
runtime_path = fixtures / 'dynamic_inputs.json'
thread_path = fixtures / 'thread_inputs.json'
source = fixtures / 'x11_probe.c'
libraries = Path('rootfs/lib/x86_64-linux-gnu')


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def read_lock():
    lock = json.loads(lock_path.read_bytes())
    require(lock['version'] == 1 and lock['profile'] == 'ubuntu_22_04_amd64_x11_xcb',
            'unknown X11 application profile')
    require(sha(runtime_path) == lock['runtime_lock_sha256'] and
            sha(thread_path) == lock['thread_lock_sha256'], 'Linux runtime or CRT lock changed')
    return lock


def verify(directory):
    lock = read_lock()
    files = {}
    for archive in lock['archives']:
        for name, expected in archive['members'].items():
            require(name not in files and regular_sha256(directory, name) == expected['sha256']
                    and (directory / name).stat().st_size == expected['bytes'], 'changed XCB input: ' + name)
            files[name] = expected['sha256']
    for prefix in ('rootfs', 'sysroot'):
        require(inventory(directory / prefix) == {k.removeprefix(prefix + '/'): v for k, v in files.items()
                                                  if k.startswith(prefix + '/')},
                'X11 input set changed: ' + prefix)
    return files


def prepare(output):
    lock = read_lock()
    require(not output.exists() and not output.is_symlink(), 'use a new X11 input directory')
    output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix='.mwh_x11_', dir=output.parent) as temp:
        package = Path(temp) / 'package.deb'
        staged = Path(temp) / 'staged'
        for archive in lock['archives']:
            size = archive['bytes']
            require(0 < size <= 1024 * 1024, 'invalid package size')
            with urllib.request.urlopen(archive['url'], timeout=60) as response:
                data = response.read(size + 1)
            require(len(data) == size and digest(data) == archive['sha256'],
                    'changed Ubuntu package: ' + archive['package'])
            package.write_bytes(data)
            compressed = subprocess.check_output(['ar', 'p', package, 'data.tar.zst'])
            unpacked = subprocess.check_output(['zstd', '-dc'], input=compressed)
            with tarfile.open(fileobj=io.BytesIO(unpacked)) as contents:
                notice = contents.getmember('./usr/share/doc/' + archive['package'] + '/copyright')
                require(notice.isreg() and contents.extractfile(notice).read() == (root / archive['notice']).read_bytes(),
                        'X11 package notice changed')
                for name, expected in archive['members'].items():
                    path = staged / canonical_relative(name)
                    member = contents.getmember(expected['path'])
                    require(member.isreg() and member.size == expected['bytes'], 'bad package member: ' + name)
                    data = contents.extractfile(member).read(member.size + 1)
                    require(digest(data) == expected['sha256'], 'bad package member bytes: ' + name)
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_bytes(data)
        receipt = {'status': 'prepared_not_run', 'lock_sha256': sha(lock_path), 'files': verify(staged)}
        (staged / 'receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')
        staged.rename(output)
    print('MWH_X11_INPUTS_VERIFIED', len(receipt['files']))


def bindings(inputs, headers, runtime, client=source):
    lock = read_lock()
    header_files = inventory(headers / 'sysroot')
    header_digest = digest(json.dumps(header_files, sort_keys=True, separators=(',', ':')).encode())
    require(header_digest == lock['thread_files_sha256'], 'Ubuntu header or CRT input changed')
    for path in (headers / 'sysroot').rglob('*'):
        require(not path.is_symlink(), 'unexpected symlink in Linux header inputs')
    runtime_files = {}
    for name, metadata in json.loads(runtime_path.read_bytes())['files'].items():
        if name.startswith(('lib/', 'lib64/')):
            require(regular_sha256(runtime, 'rootfs/' + name) == metadata['sha256'], 'changed Linux input: ' + name)
            runtime_files['rootfs/' + name] = metadata['sha256']
    return {'x11_lock_sha256': sha(lock_path), 'x11_files': verify(inputs),
            'thread_lock_sha256': sha(thread_path), 'thread_files_sha256': header_digest,
            'runtime_lock_sha256': sha(runtime_path), 'runtime_files': runtime_files,
            'source_sha256': sha(client), 'builder_sha256': sha(Path(__file__))}


def build_probe(inputs, headers, runtime, output, client=source):
    report = bindings(inputs, headers, runtime, client)
    output.mkdir(parents=True, exist_ok=False)
    env, _ = clean_build_environment(os.environ)
    cc = 'x86_64-elf-gcc'

    def query(option):
        return subprocess.check_output([cc, option], text=True, env=env).strip()

    intrinsic = Path(query('-print-file-name=include'))
    libgcc = Path(query('-print-libgcc-file-name'))
    linux = headers / 'sysroot/usr'
    crt = linux / 'lib/x86_64-linux-gnu'
    obj = output / (client.stem + '.o')
    executable = output / (client.stem + '.elf')
    deps = output / 'includes.d'
    search = ':'.join(str(path) for path in (inputs / libraries, runtime / libraries, runtime / 'rootfs/lib64'))
    commands = [[cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-D_GNU_SOURCE',
                 '-fPIE', '-fno-stack-protector', '-nostdinc', '-isystem', inputs / 'sysroot/usr/include',
                 '-isystem', linux / 'include', '-isystem', linux / 'include/x86_64-linux-gnu',
                 '-isystem', intrinsic, '-MD', '-MF', deps, '-c', client, '-o', obj],
                [cc, '-nostdlib', '-pie', '-Wl,--build-id=none,--no-undefined,-z,noexecstack,-z,max-page-size=4096',
                 '-Wl,--dynamic-linker,/lib64/ld-linux-x86-64.so.2', '-Wl,-rpath-link,' + search,
                 crt / 'Scrt1.o', crt / 'crti.o', obj, inputs / libraries / 'libxcb.so.1',
                 runtime / libraries / 'libc.so.6', crt / 'libc_nonshared.a', libgcc,
                 crt / 'crtn.o', '-o', executable]]
    with (output / 'build.log').open('w') as log:
        for command in commands:
            subprocess.run(command, check=True, env=env, stdout=log, stderr=subprocess.STDOUT)
    require(bindings(inputs, headers, runtime, client) == report, 'X11 inputs changed during build')
    aliases = [(inputs, '$X11'), (headers, '$HEADERS'), (runtime, '$LINUX'), (output, '$OUTPUT'),
               (intrinsic, '$INTRINSIC'), (libgcc, '$LIBGCC'), (root, '$REPO')]

    def portable(value):
        value = str(value)
        for directory, alias in aliases:
            value = value.replace(str(directory), alias)
        return value

    dependencies = shlex.split(deps.read_text().replace('\\\n', ' '))[1:]
    report.update(status='built_not_run', elf_sha256=sha(executable), compiler=query('--version').splitlines()[0],
                  tool_sha256={tool: sha(Path(shutil.which(tool, path=env['PATH'])))
                               for tool in (cc, 'x86_64-elf-ld')},
                  libgcc_sha256=sha(libgcc), dependencies={portable(p): sha(Path(p)) for p in dependencies},
                  commands=[[portable(arg) for arg in command] for command in commands])
    (output / 'build_receipt.json').write_text(json.dumps(report, indent=2) + '\n')
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True, type=Path)
    prepare(parser.parse_args().output.absolute())
