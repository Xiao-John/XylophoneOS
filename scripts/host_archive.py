#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Bounded, non-executing admission of externally authenticated host inputs.

The caller supplies the trusted digest. A manifest packaged with an archive is
an integrity inventory, never the authority for this comparison.
"""
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import subprocess
import tarfile

from archive_member_map import file_identity, open_regular

chunk_bytes = 1024 * 1024
archive_bytes = 8 * 1024**3
json_bytes = 32 * 1024**2
host_environment = {'PATH': os.defpath, 'LC_ALL': 'C'}


def digest_value(value, label='SHA-256'):
    if not isinstance(value, str) or re.fullmatch(r'[0-9a-f]{64}', value) is None:
        raise ValueError('invalid independent ' + label)
    return value


def verified_snapshot(source, destination, expected, *, size=None, maximum=archive_bytes):
    """Copy through one regular-file descriptor, then authenticate those bytes.

    The destination is exclusively created in a caller-owned private directory;
    only the returned copy may be parsed or executed. Failed copies are removed.
    Metadata is only an additional mutation guard. The independent digest of
    exactly the copied bytes is required even when all metadata is unchanged.
    """
    digest_value(expected)
    descriptor, before = open_regular(Path(source), maximum)
    created = False
    try:
        if size is not None and before[2] != size:
            raise ValueError('input size differs from the source lock')
        with Path(destination).open('xb') as output:
            created = True
            digest = hashlib.sha256()
            offset = 0
            while offset < before[2]:
                block = os.pread(descriptor, min(chunk_bytes, before[2] - offset), offset)
                if not block:
                    raise ValueError('input changed while being authenticated')
                digest.update(block)
                output.write(block)
                offset += len(block)
            if (file_identity(os.fstat(descriptor)) != before or
                    digest.hexdigest() != expected):
                raise ValueError('input SHA-256 differs from the independent trust input')
        return Path(destination)
    except BaseException:
        if created:
            Path(destination).unlink(missing_ok=True)
        raise
    finally:
        os.close(descriptor)


def read_regular_bytes(path, *, expected=None, maximum=json_bytes):
    """Read one bounded regular document; optionally authenticate its bytes."""
    descriptor, before = open_regular(Path(path), maximum)
    try:
        data = bytearray()
        while len(data) < before[2]:
            block = os.pread(descriptor, min(chunk_bytes, before[2] - len(data)), len(data))
            if not block:
                raise ValueError('JSON input changed while reading')
            data.extend(block)
        if file_identity(os.fstat(descriptor)) != before:
            raise ValueError('JSON input changed while reading')
        if expected is not None and hashlib.sha256(data).hexdigest() != digest_value(expected):
            raise ValueError('JSON SHA-256 differs from the independent trust input')
        return data
    finally:
        os.close(descriptor)


def read_json(path, *, expected=None):
    return json.loads(read_regular_bytes(path, expected=expected))


@dataclass(frozen=True)
class extraction_limits:
    members: int = 250000
    file_bytes: int = 4 * 1024**3
    total_bytes: int = 32 * 1024**3
    name_bytes: int = 4096
    total_name_bytes: int = 32 * 1024**2


class bounded_tarinfo(tarfile.TarInfo):
    # tarfile consumes extended headers before yielding a member. Bound that
    # allocation too; normal GNU long names and PAX headers remain supported.
    def _metadata(self, archive):
        used = getattr(archive, '_xos_extended_bytes', 0) + self.size
        if self.size < 0 or self.size > chunk_bytes or used > 8 * chunk_bytes:
            raise ValueError('tar extended header exceeds budget')
        archive._xos_extended_bytes = used

    def _proc_pax(self, archive):
        self._metadata(archive)
        return super()._proc_pax(archive)

    def _proc_gnulong(self, archive):
        self._metadata(archive)
        return super()._proc_gnulong(archive)

    def _proc_sparse(self, archive):
        raise ValueError('sparse tar entries are not host SDK/source inputs')

    def _proc_gnusparse_00(self, *args):
        raise ValueError('sparse tar entries are not host SDK/source inputs')

    _proc_gnusparse_01 = _proc_gnusparse_00
    _proc_gnusparse_10 = _proc_gnusparse_00


def member_path(name, root_name, limits, *, literal_backslash_files=()):
    path = PurePosixPath(name)
    # Compare the raw archive name, not pathlib's normalized result.
    prefix = root_name + '/'
    allowed_literal = (os.name == 'posix' and name.startswith(prefix) and
                       name[len(prefix):] in literal_backslash_files)
    if (not name or len(name.encode('utf-8', 'surrogateescape')) > limits.name_bytes or
            path.is_absolute() or ('\\' in name and not allowed_literal) or '..' in path.parts or
            not path.parts or path.parts[0] != root_name):
        raise ValueError('tar member is outside the expected root')
    return path


def real_directory(path):
    if not stat.S_ISDIR(path.lstat().st_mode):
        raise ValueError('archive parent must be a real directory')


def extract_members(archive, destination, root_name, limits, *, literal_backslash_files=None):
    """Never follow archive-created links while writing to the host filesystem."""
    real_directory(destination)
    seen = set()
    total, names = 0, 0
    directories = []
    locked_literals = dict(literal_backslash_files or {})
    verified_literals = set()
    for member in archive:
        regular_literal = member.type in (tarfile.REGTYPE, tarfile.AREGTYPE)
        relative = member_path(member.name, root_name, limits,
                               literal_backslash_files=locked_literals if regular_literal else ())
        if relative in seen or len(seen) >= limits.members:
            raise ValueError('duplicate tar member or member count exceeds budget')
        seen.add(relative)
        names += len(member.name.encode('utf-8', 'surrogateescape'))
        names += len(member.linkname.encode('utf-8', 'surrogateescape'))
        if names > limits.total_name_bytes:
            raise ValueError('tar aggregate name bytes exceed budget')
        if member.size < 0 or member.size > limits.file_bytes:
            raise ValueError('tar member size exceeds budget')
        total += member.size
        if total > limits.total_bytes:
            raise ValueError('tar expanded bytes exceed budget')
        parent = destination
        for part in relative.parts[:-1]:
            parent /= part
            if not parent.exists() and not parent.is_symlink():
                parent.mkdir(mode=0o700)
            real_directory(parent)
        target = destination.joinpath(*relative.parts)
        if member.isdir():
            if not target.exists() and not target.is_symlink():
                target.mkdir(mode=0o700)
            real_directory(target)
            # Retain owner access until extraction and verification finish.
            target.chmod((member.mode & 0o777) | 0o700)
            directories.append((target, member.mode & 0o777))
        elif member.isreg():
            raw_name = member.name[len(root_name) + 1:]
            with archive.extractfile(member) as source, target.open('xb') as output:
                if raw_name in locked_literals:
                    digest = hashlib.sha256()
                    while block := source.read(chunk_bytes):
                        output.write(block)
                        digest.update(block)
                    if digest.hexdigest() != digest_value(locked_literals[raw_name]):
                        raise ValueError('inherited SDK literal filename bytes differ from the lock')
                    verified_literals.add(raw_name)
                else:
                    shutil.copyfileobj(source, output, chunk_bytes)
            target.chmod(member.mode & 0o777)
        elif member.issym():
            if len(member.linkname.encode('utf-8', 'surrogateescape')) > limits.name_bytes:
                raise ValueError('tar link name exceeds budget')
            # Absolute guest-root links are valid in the existing SDK. We store
            # them but never follow them while extracting or verifying files.
            target.symlink_to(member.linkname)
        elif member.islnk():
            link = member_path(member.linkname, root_name, limits)
            source = destination
            for part in link.parts[:-1]:
                source /= part
                real_directory(source)
            source /= link.name
            if not stat.S_ISREG(source.lstat().st_mode):
                raise ValueError('tar hard link must name an earlier regular member')
            os.link(source, target, follow_symlinks=False)
        else:
            raise ValueError('special tar member is not a host SDK/source input')
        # Streaming readers otherwise retain every TarInfo, including PAX data.
        archive.members.clear()
    if verified_literals != locked_literals.keys():
        raise ValueError('locked inherited SDK literal filename is missing')
    real_directory(destination / root_name)
    for path, mode in reversed(directories):
        path.chmod(mode)
    return destination / root_name


def extract_verified_tar(archive, destination, root_name, *, compression,
                         limits=extraction_limits(), literal_backslash_files=None):
    """Parse only a caller's verified private snapshot; never execute it here."""
    if compression == 'zstd':
        executable = shutil.which('zstd', path=os.defpath)
        if not executable:
            raise ValueError('trusted host zstd is required')
        with subprocess.Popen([executable, '-dc', '--', str(archive)],
                              env=host_environment, stdin=subprocess.DEVNULL,
                              stdout=subprocess.PIPE) as process:
            try:
                with tarfile.open(fileobj=process.stdout, mode='r|', tarinfo=bounded_tarinfo) as stream:
                    result = extract_members(stream, destination, root_name, limits,
                                             literal_backslash_files=literal_backslash_files)
                # Drain trailing tar padding without retaining it, so the
                # decompressor can finish and its exit status is checked.
                trailing = 0
                while block := process.stdout.read(chunk_bytes):
                    trailing += len(block)
                    if trailing > chunk_bytes or any(block):
                        raise ValueError('unexpected data after the tar end marker')
                if process.wait() != 0:
                    raise ValueError('archive decompression failed')
                return result
            except BaseException:
                process.kill()
                process.wait()
                raise
    if compression != 'gz':
        raise ValueError('unsupported host archive compression')
    with tarfile.open(archive, mode='r|gz', tarinfo=bounded_tarinfo) as stream:
        return extract_members(stream, destination, root_name, limits,
                               literal_backslash_files=literal_backslash_files)
