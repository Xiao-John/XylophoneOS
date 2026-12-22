#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Confined, no-follow admission of repository release materials."""
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import secrets
import stat


CHUNK_BYTES = 1024 * 1024


class UnsafeReleaseInput(ValueError):
    pass


def canonical_relative(value, label='release input'):
    """Return a portable relative path without accepting normalized aliases."""
    if (not isinstance(value, str) or not value or '\\' in value or
            any(ord(character) < 32 or ord(character) == 127 for character in value)):
        raise UnsafeReleaseInput(f'{label} path is not canonical and relative')
    path = PurePosixPath(value)
    if (path.is_absolute() or path.as_posix() != value or
            any(part in ('', '.', '..') for part in value.split('/'))):
        raise UnsafeReleaseInput(f'{label} path is not canonical and relative: {value}')
    return path


def _identity(info):
    return (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns)


def _open_root(path, label):
    try:
        descriptor = os.open(Path(path), os.O_RDONLY | os.O_CLOEXEC | os.O_DIRECTORY | os.O_NOFOLLOW)
    except OSError as error:
        raise UnsafeReleaseInput(f'{label} must be a real directory: {path}') from error
    if not stat.S_ISDIR(os.fstat(descriptor).st_mode):
        os.close(descriptor)
        raise UnsafeReleaseInput(f'{label} must be a real directory: {path}')
    return descriptor


def _open_directory(parent, name, label):
    try:
        descriptor = os.open(name, os.O_RDONLY | os.O_CLOEXEC | os.O_DIRECTORY | os.O_NOFOLLOW,
                             dir_fd=parent)
    except OSError as error:
        raise UnsafeReleaseInput(f'{label} contains a missing, linked, or non-directory component') from error
    if not stat.S_ISDIR(os.fstat(descriptor).st_mode):
        os.close(descriptor)
        raise UnsafeReleaseInput(f'{label} contains a non-directory component')
    return descriptor


def _open_parent(root, path, label, *, create=False):
    current = os.dup(root)
    try:
        for part in path.parts[:-1]:
            if create:
                try:
                    os.mkdir(part, 0o755, dir_fd=current)
                except FileExistsError:
                    pass
            following = _open_directory(current, part, label)
            os.close(current)
            current = following
        return current, path.parts[-1]
    except BaseException:
        os.close(current)
        raise


def _lstat(parent, name, label):
    try:
        return os.stat(name, dir_fd=parent, follow_symlinks=False)
    except OSError as error:
        raise UnsafeReleaseInput(f'{label} changed during admission') from error


def _open_regular(parent, name, label):
    try:
        descriptor = os.open(name, os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW | os.O_NONBLOCK,
                             dir_fd=parent)
    except OSError as error:
        raise UnsafeReleaseInput(f'{label} must be a regular file without links') from error
    try:
        info = os.fstat(descriptor)
        current = _lstat(parent, name, label)
        if (not stat.S_ISREG(info.st_mode) or not stat.S_ISREG(current.st_mode) or
                _identity(info) != _identity(current)):
            raise UnsafeReleaseInput(f'{label} must be a stable regular file without links')
        return descriptor, _identity(info)
    except BaseException:
        os.close(descriptor)
        raise


def _verify_regular(parent, name, descriptor, before, label):
    current = _lstat(parent, name, label)
    if (not stat.S_ISREG(current.st_mode) or _identity(os.fstat(descriptor)) != before or
            _identity(current) != before):
        raise UnsafeReleaseInput(f'{label} changed during admission')


def _verify_directory(parent, name, descriptor, before, label):
    current = _lstat(parent, name, label)
    if (not stat.S_ISDIR(current.st_mode) or _identity(os.fstat(descriptor)) != before or
            _identity(current) != before):
        raise UnsafeReleaseInput(f'{label} changed during admission')


def _read_data(descriptor, size, label):
    data = bytearray()
    digest = hashlib.sha256()
    while len(data) < size:
        block = os.pread(descriptor, min(CHUNK_BYTES, size - len(data)), len(data))
        if not block:
            raise UnsafeReleaseInput(f'{label} changed during admission')
        data.extend(block)
        digest.update(block)
    return bytes(data), digest.hexdigest()


def _copy_data(source, destination, size, label):
    digest = hashlib.sha256()
    offset = 0
    while offset < size:
        block = os.pread(source, min(CHUNK_BYTES, size - offset), offset)
        if not block:
            raise UnsafeReleaseInput(f'{label} changed during admission')
        digest.update(block)
        view = memoryview(block)
        while view:
            written = os.write(destination, view)
            if written == 0:
                raise OSError('short write while copying release input')
            view = view[written:]
        offset += len(block)
    return digest.hexdigest()


def _temporary_name(parent):
    for _ in range(32):
        name = '.xos-release-' + secrets.token_hex(12) + '.tmp'
        try:
            descriptor = os.open(name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_CLOEXEC |
                                  os.O_NOFOLLOW, 0o666, dir_fd=parent)
            return name, descriptor
        except FileExistsError:
            continue
    raise FileExistsError('cannot allocate a release staging file')


def _copy_open_regular(source_parent, source_name, source, before, destination_parent,
                       destination_name, label):
    try:
        existing = os.stat(destination_name, dir_fd=destination_parent, follow_symlinks=False)
    except FileNotFoundError:
        existing = None
    if existing is not None and not stat.S_ISREG(existing.st_mode):
        raise UnsafeReleaseInput(f'destination for {label} is not a regular file')
    temporary, output = _temporary_name(destination_parent)
    published = False
    try:
        digest = _copy_data(source, output, before[2], label)
        output_identity = _identity(os.fstat(output))
        _verify_regular(source_parent, source_name, source, before, label)
        os.replace(temporary, destination_name, src_dir_fd=destination_parent,
                   dst_dir_fd=destination_parent)
        published = True
        current = _lstat(destination_parent, destination_name, f'destination for {label}')
        # Rename may change ctime. Keep the descriptor open to authenticate the
        # published inode, while retaining the original size and mtime checks.
        if (not stat.S_ISREG(current.st_mode) or
                _identity(current) != _identity(os.fstat(output)) or
                _identity(current)[:4] != output_identity[:4]):
            raise UnsafeReleaseInput(f'destination for {label} changed during publication')
        return digest
    finally:
        if output >= 0:
            os.close(output)
        if not published:
            try:
                os.unlink(temporary, dir_fd=destination_parent)
            except FileNotFoundError:
                pass


def read_regular(root, relative, *, label='release input'):
    path = canonical_relative(relative, label)
    root_descriptor = _open_root(root, 'release source root')
    try:
        parent, name = _open_parent(root_descriptor, path, label)
        try:
            descriptor, before = _open_regular(parent, name, label)
            try:
                data, _ = _read_data(descriptor, before[2], label)
                _verify_regular(parent, name, descriptor, before, label)
                return data
            finally:
                os.close(descriptor)
        finally:
            os.close(parent)
    finally:
        os.close(root_descriptor)


def regular_sha256(root, relative, *, label='release input'):
    path = canonical_relative(relative, label)
    root_descriptor = _open_root(root, 'release source root')
    try:
        parent, name = _open_parent(root_descriptor, path, label)
        try:
            descriptor, before = _open_regular(parent, name, label)
            try:
                _, digest = _read_data(descriptor, before[2], label)
                _verify_regular(parent, name, descriptor, before, label)
                return digest
            finally:
                os.close(descriptor)
        finally:
            os.close(parent)
    finally:
        os.close(root_descriptor)


def copy_regular(source_root, source_relative, destination_root, destination_relative=None):
    source_path = canonical_relative(source_relative, 'release source')
    destination_path = canonical_relative(source_relative if destination_relative is None
                                          else destination_relative,
                                          'release destination')
    source_root_descriptor = _open_root(source_root, 'release source root')
    destination_root_descriptor = _open_root(destination_root, 'release destination root')
    try:
        source_parent, source_name = _open_parent(source_root_descriptor, source_path,
                                                  source_path.as_posix())
        try:
            source, before = _open_regular(source_parent, source_name, source_path.as_posix())
            try:
                destination_parent, destination_name = _open_parent(
                    destination_root_descriptor, destination_path, destination_path.as_posix(), create=True)
                try:
                    return _copy_open_regular(source_parent, source_name, source, before,
                                              destination_parent, destination_name,
                                              source_path.as_posix())
                finally:
                    os.close(destination_parent)
            finally:
                os.close(source)
        finally:
            os.close(source_parent)
    finally:
        os.close(destination_root_descriptor)
        os.close(source_root_descriptor)


def _destination_directory(parent, name, label):
    try:
        os.mkdir(name, 0o755, dir_fd=parent)
    except FileExistsError:
        pass
    return _open_directory(parent, name, label)


def _copy_tree_contents(source, source_name, destination, records):
    for name in sorted(os.listdir(source)):
        relative = canonical_relative(f'{source_name}/{name}', 'license tree entry').as_posix()
        current = _lstat(source, name, relative)
        if stat.S_ISREG(current.st_mode):
            descriptor, before = _open_regular(source, name, relative)
            try:
                records[relative] = _copy_open_regular(source, name, descriptor, before,
                                                        destination, name, relative)
            finally:
                os.close(descriptor)
        elif stat.S_ISDIR(current.st_mode):
            child_source = _open_directory(source, name, relative)
            try:
                before = _identity(os.fstat(child_source))
                if before != _identity(current):
                    raise UnsafeReleaseInput(f'{relative} changed during admission')
                child_destination = _destination_directory(destination, name, relative)
                try:
                    _copy_tree_contents(child_source, relative, child_destination, records)
                finally:
                    os.close(child_destination)
                _verify_directory(source, name, child_source, before, relative)
            finally:
                os.close(child_source)
        else:
            raise UnsafeReleaseInput(f'{relative} is a linked or special release input')


def copy_tree(source_root, source_relative, destination_root, destination_relative=None):
    source_path = canonical_relative(source_relative, 'release source tree')
    destination_path = canonical_relative(source_relative if destination_relative is None
                                          else destination_relative,
                                          'release destination tree')
    source_root_descriptor = _open_root(source_root, 'release source root')
    destination_root_descriptor = _open_root(destination_root, 'release destination root')
    records = {}
    try:
        source_parent, source_name = _open_parent(source_root_descriptor, source_path,
                                                  source_path.as_posix())
        try:
            source = _open_directory(source_parent, source_name, source_path.as_posix())
            try:
                before = _identity(os.fstat(source))
                if before != _identity(_lstat(source_parent, source_name, source_path.as_posix())):
                    raise UnsafeReleaseInput(f'{source_path.as_posix()} changed during admission')
                destination_parent, destination_name = _open_parent(
                    destination_root_descriptor, destination_path, destination_path.as_posix(), create=True)
                try:
                    destination = _destination_directory(destination_parent, destination_name,
                                                         destination_path.as_posix())
                    try:
                        _copy_tree_contents(source, source_path.as_posix(), destination, records)
                    finally:
                        os.close(destination)
                finally:
                    os.close(destination_parent)
                _verify_directory(source_parent, source_name, source, before, source_path.as_posix())
            finally:
                os.close(source)
        finally:
            os.close(source_parent)
    finally:
        os.close(destination_root_descriptor)
        os.close(source_root_descriptor)
    return records


def load_components(root):
    data = json.loads(read_regular(root, 'licenses/components.json',
                                   label='license component manifest').decode('utf-8'))
    if not isinstance(data, dict) or not isinstance(data.get('components'), list):
        raise UnsafeReleaseInput('license component manifest must contain components[]')
    for index, component in enumerate(data['components']):
        if not isinstance(component, dict) or not isinstance(component.get('notices', []), list):
            raise UnsafeReleaseInput(f'license component {index} must contain notices[]')
        for notice in component.get('notices', []):
            canonical_relative(notice, f'license component {index} notice')
    return data


def copy_license_materials(root, destination, newlib_destination):
    copy_regular(root, 'LICENSE', destination, 'LICENSE')
    copy_regular(root, 'NOTICE', destination, 'NOTICE')
    copy_tree(root, 'licenses', destination, 'licenses')
    copy_regular(root, 'src/third_party/newlib/COPYING.NEWLIB', destination,
                 newlib_destination)
