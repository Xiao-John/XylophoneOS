#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Read GNU archives and verify build-produced member provenance manifests."""
import argparse
from collections.abc import Mapping
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import stat

repo_root = Path(__file__).resolve().parents[1]


@dataclass(frozen=True)
class archive_limits:
    """Host admission budgets, not limits on the target archive format."""
    file_bytes: int = 8 * 1024**3
    member_bytes: int = 256 * 1024**2
    materialized_member_bytes: int = 64 * 1024**2
    members: int = 65536
    name_bytes: int = 4096
    name_table_bytes: int = 8 * 1024**2
    total_name_bytes: int = 8 * 1024**2
    manifest_bytes: int = 32 * 1024**2


default_limits = archive_limits()
hash_chunk_bytes = 1024 * 1024


def file_identity(info):
    """Best-effort mutation guard, not a content identity or snapshot.

    Same-size writes can share timestamps. Authentication must compare the
    digest of the bytes actually read against an independent expected digest.
    """
    return (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns)


def open_regular(path, maximum):
    """Check before reading; O_NONBLOCK also keeps a planted FIFO from hanging."""
    descriptor = os.open(path, os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW | os.O_NONBLOCK)
    try:
        info = os.fstat(descriptor)
        if not stat.S_ISREG(info.st_mode) or info.st_size > maximum:
            raise ValueError(f'nonregular or over-budget input: {path}')
        return descriptor, file_identity(info)
    except BaseException:
        os.close(descriptor)
        raise


def stream_digest(path, maximum=default_limits.file_bytes):
    descriptor, before = open_regular(path, maximum)
    try:
        result = hashlib.sha256()
        offset, size = 0, before[2]
        while offset < size:
            chunk = os.pread(descriptor, min(hash_chunk_bytes, size - offset), offset)
            if not chunk:
                raise ValueError(f'input truncated while hashing: {path}')
            result.update(chunk)
            offset += len(chunk)
        if file_identity(os.fstat(descriptor)) != before:
            raise ValueError(f'input changed while hashing: {path}')
        return result.hexdigest()
    finally:
        os.close(descriptor)


def load_manifest(path, limits=default_limits):
    descriptor, before = open_regular(path, limits.manifest_bytes)
    try:
        data = bytearray()
        while len(data) < before[2]:
            chunk = os.read(descriptor, min(hash_chunk_bytes, before[2] - len(data)))
            if not chunk:
                raise ValueError(f'manifest truncated: {path}')
            data.extend(chunk)
        if file_identity(os.fstat(descriptor)) != before:
            raise ValueError(f'manifest changed while reading: {path}')
        return json.loads(data)
    finally:
        os.close(descriptor)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--root", type=Path, default=repo_root)
    parser.add_argument("--build-id", required=True)
    args = parser.parse_args()
    try:
        result = verify_manifest(args.manifest, args.root, args.build_id)
    except (OSError, ValueError) as error:
        parser.exit(1, f"archive manifest: {error}\n")
    print(json.dumps(result, sort_keys=True))


class archive_members(Mapping):
    """Ordered, lazy mapping. Payloads are never retained in the member index.

    Use the context manager when keeping an index across other work. Existing
    mapping callers keep byte-valued lookup/items, with an explicit per-lookup
    allocation limit. Hash-only and ELF-header consumers need no whole member.
    A descriptor-backed index is a live view: callers must not mutate its file
    while using it. Metadata checks do not make concurrent reads atomic.
    """
    def __init__(self, path, limits=default_limits, *, data=None):
        self.descriptor, self.buffer = None, None
        for value in vars(limits).values():
            if type(value) is not int or value <= 0:
                raise ValueError('archive budgets must be positive integers')
        self.path, self.limits = path, limits
        self.entries = {}
        if data is None:
            self.descriptor, self.identity = open_regular(path, limits.file_bytes)
            self.size = self.identity[2]
        else:
            if not isinstance(data, bytes):
                raise ValueError('resident archive input must be immutable bytes')
            self.buffer = memoryview(data).cast('B')
            self.size = len(self.buffer)
            if self.size > limits.file_bytes:
                raise ValueError(f'archive exceeds file budget: {path}')
        try:
            self._index()
            self.unchanged()
        except BaseException:
            self.close()
            raise

    def close(self):
        if self.descriptor is not None:
            os.close(self.descriptor)
            self.descriptor = None
        if self.buffer is not None:
            self.buffer.release()
            self.buffer = None

    def __del__(self):
        self.close()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def unchanged(self):
        if self.descriptor is not None:
            if file_identity(os.fstat(self.descriptor)) != self.identity:
                raise ValueError(f'archive changed while reading: {self.path}')
        elif self.buffer is None:
            raise ValueError('archive index is closed')

    def _read(self, offset, size):
        if offset < 0 or size < 0 or offset + size > self.size:
            raise ValueError(f'truncated archive member at {offset}: {self.path}')
        if self.descriptor is not None:
            result = os.pread(self.descriptor, size, offset)
        elif self.buffer is not None:
            result = self.buffer[offset:offset + size].tobytes()
        else:
            raise ValueError('archive index is closed')
        if len(result) != size:
            raise ValueError(f'truncated archive read at {offset}: {self.path}')
        return result

    def _index(self):
        if self.size < 8 or self._read(0, 8) != b'!<arch>\n':
            raise ValueError(f'not a plain GNU ar archive: {self.path}')
        offset, longnames, names_bytes, header_count = 8, b'', 0, 0
        while offset < self.size:
            header_count += 1
            if header_count > self.limits.members:
                raise ValueError('archive member-count budget exceeded')
            header = self._read(offset, 60)
            if header[58:] != b'`\n':
                raise ValueError(f'invalid archive header at {offset}: {self.path}')
            token = header[:16].decode('ascii').strip()
            size_text = header[48:58].strip()
            if not size_text.isdigit():
                raise ValueError(f'invalid archive member size at {offset}: {self.path}')
            size = int(size_text)
            if size > self.limits.member_bytes:
                raise ValueError('archive member-size budget exceeded')
            body, end = offset + 60, offset + 60 + size
            if end + size % 2 > self.size:
                raise ValueError(f'truncated archive member at {offset}: {self.path}')
            if size % 2 and self._read(end, 1) != b'\n':
                raise ValueError(f'invalid archive padding at {end}: {self.path}')
            offset = end + size % 2
            if token == '//':
                if size > self.limits.name_table_bytes:
                    raise ValueError('archive long-name-table budget exceeded')
                longnames = self._read(body, size)
                continue
            if token in ('/', '/SYM64/'):
                continue
            if token.startswith('/') and token[1:].isdigit():
                start = int(token[1:])
                end_name = longnames.find(b'/\n', start)
                if end_name < 0 or (start != 0 and longnames[start - 2:start] != b'/\n'):
                    raise ValueError(f'invalid GNU long-name reference {token}: {self.path}')
                if end_name - start > self.limits.name_bytes:
                    raise ValueError('archive member-name budget exceeded')
                name = longnames[start:end_name].decode('utf-8')
                names_bytes += end_name - start
            elif token.endswith('/') and not token.startswith('/'):
                name = token[:-1]
                names_bytes += len(name)
            else:
                raise ValueError(f'unsupported GNU archive member name {token!r}: {self.path}')
            if not name:
                raise ValueError(f'empty archive member name: {self.path}')
            if len(name.encode('utf-8')) > self.limits.name_bytes:
                raise ValueError('archive member-name budget exceeded')
            if names_bytes > self.limits.total_name_bytes:
                raise ValueError('archive aggregate-name budget exceeded')
            if name in self.entries:
                raise ValueError(f'duplicate archive member {name!r}; name-only provenance is ambiguous')
            self.entries[name] = (body, size)

    def __iter__(self):
        return iter(self.entries)

    def __len__(self):
        return len(self.entries)

    def __contains__(self, name):
        return name in self.entries

    def __eq__(self, other):
        # Mapping's default equality builds dict(self.items()), which would
        # materialize the entire archive again. Compare one digest at a time.
        if not isinstance(other, Mapping):
            return NotImplemented
        if self.keys() != other.keys():
            return False
        if isinstance(other, archive_members):
            return all(self.member_digest(name) == other.member_digest(name) for name in self)
        return all(self[name] == other[name] for name in self)

    def __getitem__(self, name):
        _, size = self.entries[name]
        if size > self.limits.materialized_member_bytes:
            raise ValueError('archive member materialization budget exceeded; use a prefix or streaming digest')
        return self.prefix(name, size)

    def prefix(self, name, maximum):
        if type(maximum) is not int or not 0 <= maximum <= self.limits.materialized_member_bytes:
            raise ValueError('archive prefix allocation exceeds budget')
        self.unchanged()
        begin, size = self.entries[name]
        result = self._read(begin, min(size, maximum))
        self.unchanged()
        return result

    def _digest(self, begin, size):
        self.unchanged()
        result = hashlib.sha256()
        for offset in range(0, size, hash_chunk_bytes):
            result.update(self._read(begin + offset, min(hash_chunk_bytes, size - offset)))
        self.unchanged()
        return result.hexdigest()

    def member_digest(self, name):
        return self._digest(*self.entries[name])

    def archive_digest(self):
        return self._digest(0, self.size)


def read_archive(path, *, limits=default_limits):
    """Index a regular GNU ar file within budgets; payload access is lazy."""
    return archive_members(Path(path), limits)


def parse_archive(data, path, *, limits=default_limits):
    """Compatibility for already resident bytes without copying all members."""
    return archive_members(path, limits, data=data)


def verify_manifest(manifest_path, root, build_id):
    """Check content identity; build-time capture remains the producer's duty."""
    manifest = load_manifest(manifest_path)
    if not isinstance(manifest, dict) or manifest.get("version") != 1:
        raise ValueError("expected a version 1 manifest object")
    if not build_id or manifest.get("build_id") != build_id:
        raise ValueError("build_id mismatch")
    archive = repository_path(root, manifest.get("archive"), "archive")
    repository_path(root, manifest.get("generator"), "generator")
    if "generator_sha256" in manifest:
        check_digest(repository_path(root, manifest["generator"], "generator"), manifest["generator_sha256"])
    if "imported_manifest" in manifest:
        check_digest(repository_path(root, manifest["imported_manifest"], "imported manifest"), manifest.get("imported_manifest_sha256"))
    with read_archive(archive) as actual:
        if actual.archive_digest() != manifest.get("archive_sha256"):
            raise ValueError(f"sha256 mismatch: {archive}")
        return verify_members(manifest, actual, root, build_id)


def verify_members(manifest, actual, root, build_id):
    records = manifest.get("members")
    if not isinstance(records, list) or len(records) > actual.limits.members:
        raise ValueError("members must be a bounded array")
    listed, derived = set(), 0
    for record in records:
        if not isinstance(record, dict):
            raise ValueError("member record must be an object")
        member = record.get("member")
        if not isinstance(member, str) or not member:
            raise ValueError("member name must be a non-empty string")
        if member in listed:
            raise ValueError(f"duplicate manifest member {member!r}")
        listed.add(member)
        if 'object_sha256' in record and (member not in actual or actual.member_digest(member) != record['object_sha256']):
            raise ValueError(f'object digest mismatch: {member}')
        source = repository_path(root, record.get("source"), "source")
        check_digest(source, record.get("source_sha256"))
        category = record.get("declaration_class")
        if not isinstance(category, str) or not category:
            raise ValueError(f"missing declaration_class for {member}")
        inferred = record.get("derived", False)
        if not isinstance(inferred, bool):
            raise ValueError(f"derived must be boolean for {member}")
        derived += inferred
    if listed != set(actual):
        raise ValueError(f"member set mismatch: missing={sorted(set(actual) - listed)}, "
                         f"extra={sorted(listed - set(actual))}")
    actual.unchanged()
    return {"archive": manifest["archive"], "build_id": build_id,
            "members": len(actual), "derived_members": derived,
            "content_verified": True}


def verify_bundle(root, provenance, allowed_legacy=()):
    if not isinstance(provenance, dict) or provenance.get('version') != 1:
        raise ValueError('SDK requires version 1 archive_provenance')
    manifests, legacy = provenance.get('manifests'), provenance.get('legacy_archives')
    if not isinstance(manifests, dict) or not isinstance(legacy, dict):
        raise ValueError('archive manifests and legacy archives must be mappings')
    if not set(legacy) <= set(allowed_legacy):
        raise ValueError('unregistered legacy archive exemption')
    represented, results = set(), []
    for relative, expected in manifests.items():
        path = repository_path(root, relative, 'manifest')
        check_digest(path, expected)
        entry = load_manifest(path)
        result = verify_manifest(path, root, entry.get('build_id'))
        if result['derived_members'] or entry.get('capture') != 'compiler-invocation-and-object-bytes':
            raise ValueError('new archive requires captured compiler/object provenance')
        for record in entry['members']:
            for field in ('object_sha256', 'command_sha256'):
                digest = record.get(field)
                if not isinstance(digest, str) or len(digest) != 64 or any(c not in '0123456789abcdef' for c in digest):
                    raise ValueError(f'missing or invalid {field}')
        if result['archive'] in represented:
            raise ValueError('duplicate archive provenance')
        represented.add(result['archive'])
        results.append(result)
    for relative, expected in legacy.items():
        if relative in represented:
            raise ValueError('archive is both captured and legacy')
        check_digest(repository_path(root, relative, 'legacy archive'), expected)
        represented.add(relative)
    actual = {path.relative_to(root).as_posix() for path in Path(root).rglob('*.a')}
    if actual != represented:
        raise ValueError(f'archive coverage mismatch: missing={sorted(actual - represented)}, extra={sorted(represented - actual)}')
    return {'captured': results, 'legacy_archives': sorted(legacy), 'all_archives_accounted': True}


def repository_path(root, value, field):
    if not isinstance(value, str) or not value or "\\" in value:
        raise ValueError(f"{field} must be a repository-relative POSIX path")
    path = PurePosixPath(value)
    if not path.parts or path.is_absolute() or ".." in path.parts or ":" in path.parts[0]:
        raise ValueError(f"{field} must be a repository-relative POSIX path")
    resolved_root = Path(root).resolve()
    resolved = (resolved_root / value).resolve()
    if not resolved.is_relative_to(resolved_root):
        raise ValueError(f"{field} escapes repository root")
    return resolved


def check_digest(path, expected):
    actual = stream_digest(path)
    if actual != expected:
        raise ValueError(f"sha256 mismatch: {path}")


if __name__ == "__main__":
    main()
