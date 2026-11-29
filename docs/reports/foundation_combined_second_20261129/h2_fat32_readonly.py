#!/usr/bin/env python3
"""Read a retained test image through rb only; never mount or modify it."""
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import struct
import sys

image = Path(sys.argv[1])
def full_sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()
before = full_sha(image)
started = datetime.now(timezone.utc).isoformat()
with image.open('rb') as stream:
    def at(offset, count):
        stream.seek(offset)
        value = stream.read(count)
        assert len(value) == count
        return value
    mbr = at(0, 512)
    assert mbr[-2:] == b'\x55\xaa'
    partition_lba = struct.unpack_from('<I', mbr, 454)[0]
    base = partition_lba * 512
    boot = at(base, 512)
    sector_bytes = struct.unpack_from('<H', boot, 11)[0]
    cluster_sectors = boot[13]
    reserved = struct.unpack_from('<H', boot, 14)[0]
    fat_count = boot[16]
    fat_sectors = struct.unpack_from('<I', boot, 36)[0]
    root_cluster = struct.unpack_from('<I', boot, 44)[0]
    total_sectors = struct.unpack_from('<I', boot, 32)[0]
    assert sector_bytes == 512 and fat_count == 2 and cluster_sectors
    cluster_bytes = sector_bytes * cluster_sectors
    fat = at(base + reserved * sector_bytes, fat_sectors * sector_bytes)
    mirror = at(base + (reserved + fat_sectors) * sector_bytes, fat_sectors * sector_bytes)
    data_base = base + (reserved + fat_count * fat_sectors) * sector_bytes
    max_cluster = 2 + (total_sectors - reserved - fat_count * fat_sectors) // cluster_sectors
    def following(c):
        return struct.unpack_from('<I', fat, c * 4)[0] & 0x0fffffff
    def chain(first):
        if not first:
            return []
        visited, links, c = set(), [], first
        while c < 0x0ffffff8:
            assert 2 <= c < max_cluster and c not in visited, (first, c)
            visited.add(c)
            links.append(c)
            c = following(c)
        return links
    def cluster(c):
        return at(data_base + (c - 2) * cluster_bytes, cluster_bytes)
    entries = []
    def directory(first, path, depth=0):
        assert depth < 5
        long_name = {}
        for c in chain(first):
            contents = cluster(c)
            for start in range(0, len(contents), 32):
                entry = contents[start:start + 32]
                if entry[0] == 0:
                    return
                if entry[0] == 0xe5:
                    long_name = {}
                    continue
                if entry[11] == 0x0f:
                    long_name[entry[0] & 31] = entry[1:11] + entry[14:26] + entry[28:32]
                    continue
                short = entry[:8].decode('ascii', 'replace').rstrip()
                extension = entry[8:11].decode('ascii', 'replace').rstrip()
                if extension:
                    short += '.' + extension
                name = (b''.join(long_name[i] for i in sorted(long_name)).decode('utf-16-le', 'replace')
                        .split('\x00', 1)[0].rstrip('\uffff')) if long_name else short
                long_name = {}
                if name in ('.', '..') or entry[11] & 8:
                    continue
                first_cluster = (struct.unpack_from('<H', entry, 20)[0] << 16) | struct.unpack_from('<H', entry, 26)[0]
                length = struct.unpack_from('<I', entry, 28)[0]
                full = path + '/' + name
                item = {'path': full, 'bytes': length, 'first_cluster': first_cluster, 'directory': bool(entry[11] & 16)}
                entries.append(item)
                if item['directory']:
                    directory(first_cluster, full, depth + 1)
                elif name.lower() in ('dash', 'xos-install.payload', 'xostmp.tmp', 'xosjrnl.tmp', 'xosjrnt.tmp', 'xosbak.tmp'):
                    links, remaining, digest = chain(first_cluster), length, hashlib.sha256()
                    for link in links:
                        block = cluster(link)[:remaining]
                        digest.update(block)
                        remaining -= len(block)
                        if not remaining:
                            break
                    item.update(chain_clusters=len(links), last_cluster=links[-1] if links else 0,
                                missing_bytes=remaining, sha256=digest.hexdigest())
    directory(root_cluster, '')
after = full_sha(image)
source = next(item for item in entries if item['path'].lower() == '/boot/xos-install.payload')
target = next(item for item in entries if item['path'].lower() == '/usr/bin/dash')
residual = [item['path'] for item in entries if item['path'].upper() in ('/XOSTMP.TMP', '/XOSJRNL.TMP', '/XOSJRNT.TMP', '/XOSBAK.TMP')]
assert before == after
assert source['missing_bytes'] == target['missing_bytes'] == 0
assert source['bytes'] == target['bytes'] == 41943373
assert source['sha256'] == target['sha256'] == '6e21e11d5e3f6dc31e34cd8f14dbf1a50e45d068af4b31cc8cac54205ef7b80b'
print(json.dumps({
    'version': 1, 'scope': 'read-only post-exit FAT32 diagnosis; not guest qualification',
    'source_commit': '2a620d80ec5d5b8241d4a6dc87b38f76a2f34234',
    'started_utc': started, 'finished_utc': datetime.now(timezone.utc).isoformat(),
    'image': image.as_posix(), 'image_bytes': image.stat().st_size,
    'image_allocated_bytes': image.stat().st_blocks * 512,
    'initial_exploratory_inspection': {'open_mode': 'rb only', 'before_sha256': None,
        'statement': 'No before digest was captured for the earlier exploratory parse. No retrospective before value is claimed.'},
    'this_reproduction': {'open_mode': 'rb only', 'image_write_calls': 0,
        'image_before_sha256': before, 'image_after_sha256': after, 'digest_unchanged': before == after},
    'partition_lba': partition_lba, 'cluster_bytes': cluster_bytes,
    'fat_copies_equal': fat == mirror, 'residual_transaction_paths': residual,
    'allocated_clusters': sum(following(c) != 0 for c in range(2, max_cluster)),
    'entries': entries,
    'conclusion': 'Published dash and pinned source have identical complete bytes in the retained disk. This does not turn the failed client/guest run into a pass.',
    'not_run': ['cold boot of this retained image', 'execution of this installed dash', 'corrupted-source negative gate', 'remaining sparse-u64 guest chain'],
}, indent=2))
