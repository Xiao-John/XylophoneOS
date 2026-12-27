# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Explicit OFFLINE file transfer to a regular XOS disk image. Never run with QEMU open."""
import argparse
import hashlib
import os
from pathlib import Path
import platform
import shutil
import stat
import subprocess
import sys
import tempfile
from contextlib import contextmanager

ROOT = Path(__file__).resolve().parents[1]
HOST_CACHE = f'{sys.platform}-{platform.machine().lower()}'

def _uid():
    return getattr(os, 'getuid', lambda: 0)()


def _sha256_file(path):
    digest = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(1 << 20), b''):
            digest.update(block)
    return digest.hexdigest()


def _trusted_regular(path):
    try:
        info = path.lstat()
    except OSError:
        return False
    return (stat.S_ISREG(info.st_mode) and info.st_uid == _uid() and
            (info.st_mode & 0o022) == 0)


def _cache_valid(output, stamp, source_digest):
    """A cached binary is valid only if the stamp matches sources AND bytes."""
    if not (_trusted_regular(output) and _trusted_regular(stamp)):
        return False
    try:
        fields = stamp.read_text().split()
    except (OSError, ValueError):
        # unreadable or non-UTF-8 stamp bytes invalidate the cache
        return False
    if len(fields) != 2 or fields[0] != source_digest:
        return False
    return _sha256_file(output) == fields[1]


@contextmanager
def _cache_lock(path):
    with path.open('a+b') as lock:
        if os.name == 'nt':
            import msvcrt
            lock.seek(0)
            msvcrt.locking(lock.fileno(), msvcrt.LK_LOCK, 1)
        else:
            import fcntl
            fcntl.flock(lock, fcntl.LOCK_EX)
        yield


def host_tool(*, build=True):
    sources = [ROOT / 'scripts/work_disk_host.cpp', ROOT / 'src/third_party/fatfs/ff.c',
               ROOT / 'src/user/services/fatfs_unicode.cpp']
    headers = sorted((ROOT / 'src/third_party/fatfs').glob('*.h'))
    snapshots = {path.name: path.read_bytes() for path in sources + headers}
    for name in ('resource_capacity.h', 'resource_profile.h'):
        snapshots['xos/' + name] = (ROOT / 'src/shared/include/xos' / name).read_bytes()
    digest = hashlib.sha256(b''.join(name.encode() + b'\0' + hashlib.sha256(data).digest()
                                   for name, data in sorted(snapshots.items()))).hexdigest()
    output = ROOT / 'build/host_tools' / HOST_CACHE / ('work_disk_host.exe' if os.name == 'nt' else 'work_disk_host')
    stamp = output.with_suffix('.sha256')
    if _cache_valid(output, stamp, digest):
        return output
    if not build:
        raise FileNotFoundError(f'prepare the FAT host tool for {HOST_CACHE} first')

    output.parent.mkdir(parents=True, exist_ok=True)
    with _cache_lock(output.with_suffix('.lock')):
        if _cache_valid(output, stamp, digest):
            return output
        with tempfile.TemporaryDirectory(dir=output.parent) as folder:
            snapshot = Path(folder)
            (snapshot / 'xos').mkdir(mode=0o700)
            for name, data in snapshots.items():
                (snapshot / name).write_bytes(data)
            temporary = snapshot / output.name
            sources = [snapshot / path.name for path in sources]
            include = str(snapshot)
            cxx = shutil.which('clang++') or shutil.which('g++') or 'c++'
            cc = shutil.which('clang') if 'clang' in Path(cxx).name else shutil.which('gcc')
            fatfs_object = Path(folder) / 'fatfs.o'
            subprocess.run([cc or 'cc', '-std=c11', '-O2', '-w', '-I', include,
                            '-c', sources[1], '-o', fatfs_object], check=True)
            subprocess.run([cxx, '-std=c++17', '-O2', '-w', '-I', include,
                            sources[0], sources[2], fatfs_object, '-o', temporary], check=True)
            stamp_tmp = temporary.with_suffix('.sha256')
            stamp_tmp.write_text(digest + '\n' + _sha256_file(temporary) + '\n')
            os.replace(temporary, output)
            os.replace(stamp_tmp, stamp)
    return output

def transfer(image, operation, path, source=None):
    image = Path(image)
    if image.is_symlink() or not image.is_file():
        raise ValueError('Expected an existing regular image, not a symlink or device')
    # FatFs IsSeparator treats '\' as a path separator, so it can never be literal
    if '\\' in path:
        raise ValueError('Backslash is a path separator; use /')
    if not path.startswith('/') or any(x in ('.', '..') for x in path.split('/')):
        raise ValueError('Use an absolute guest path without dot components')
    try:
        encoded = path.encode('utf-8', 'strict')
    except UnicodeError as error:
        raise ValueError('Expected a valid UTF-8 path') from error
    if len(encoded) >= 256 or any(ord(c) < 32 or ord(c) == 127 for c in path):
        raise ValueError('Invalid or overlong UTF-8 path')
    for component in path.split('/'):
        if component.upper().startswith('XOS') and component.upper().endswith('.TMP'):
            raise ValueError('Reserved recovery name')
    command = [str(host_tool()), str(image.resolve()), operation, path]
    if source is not None:
        command.append(str(Path(source).resolve()))
    subprocess.run(command, check=True)

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('operation', choices=('mkdir','import','export'))
    parser.add_argument('path', help='absolute guest path; import never overwrites')
    parser.add_argument('source', nargs='?', help='host input/output for import/export')
    args=parser.parse_args()
    if (args.operation=='mkdir') != (args.source is None):
        parser.error('import/export require a host file; mkdir does not')
    transfer(args.image,args.operation,args.path,args.source)
if __name__=='__main__': main()
