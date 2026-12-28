# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Read back ClarkE's fixed probe layouts, including the optional offline font."""

from hashlib import sha256
from pathlib import Path
import struct


probe_path = '/PROBE.ELF'
page_paths = ('/PAGE.ELF', '/PAGE.HTML', '/WRONG.HTML')
font_path = '/DEJAVU.TTF'
viewport_path = '/VIEW.HTM'
short_names = {
    probe_path: b'PROBE   ELF',
    page_paths[0]: b'PAGE    ELF',
    page_paths[1]: b'PAGE~1  HTM',
    page_paths[2]: b'WRONG~1 HTM',
    font_path: b'DEJAVU  TTF',
    viewport_path: b'VIEW    HTM',
}


def read_exact(stream, count):
    data = stream.read(count)
    if len(data) != count:
        raise ValueError('truncated ClarkE FAT32 disk')
    return data


def html_record(path, alias):
    # FatFs writes each four-letter HTML extension as one LFN record,
    # followed by the generated 8.3 alias. Check the checksum and padding too.
    checksum = 0
    for byte in alias:
        checksum = (((checksum & 1) << 7) + (checksum >> 1) + byte) & 255
    name = (path[1:] + '\0').encode('utf-16-le').ljust(26, b'\xff')
    return (b'\x41' + name[:10] + bytes((0x0f, 0, checksum))
            + name[10:22] + b'\0\0' + name[22:])


def read_layout(stream):
    boot = read_exact(stream, 512)
    total, sectors = struct.unpack_from('<II', boot, 32)
    size_mib, remainder = divmod(total, 2048)
    # create_fat32 starts its FAT sizing pass with one sector and rounds
    # upwards. Its whole-MiB images use two FAT sectors per MiB per copy.
    if (remainder or not 512 <= size_mib <= 2048 or sectors != 2 * size_mib
            or stream.seek(0, 2) != total * 512
            or boot[:11] != b'\xeb\x58\x90XOS     ' or boot[510:] != b'\x55\xaa'
            or boot[82:90] != b'FAT32   '
            or struct.unpack_from('<HBHBHHBHHHI', boot, 11) != (512, 8, 32, 2, 0, 0, 0xf8, 0, 32, 64, 0)
            or struct.unpack_from('<HHIHH', boot, 40) != (0, 0, 2, 1, 6)):
        raise ValueError('unexpected ClarkE FAT32 geometry')
    stream.seek(6 * 512)
    if read_exact(stream, 512) != boot:
        raise ValueError('FAT32 backup boot sector differs')
    stream.seek(32 * 512)
    table = bytearray(read_exact(stream, sectors * 512))
    if table != read_exact(stream, len(table)):
        raise ValueError('FAT32 copies differ')
    if struct.unpack_from('<III', table) != (0x0ffffff8, 0xffffffff, 0x0fffffff):
        raise ValueError('unexpected FAT32 reserved entries or extended root chain')
    first = stream.tell()
    clusters = (total - 32 - 2 * sectors) // 8
    return table, first, clusters, read_exact(stream, 4096)


def file_digest(stream, table, first, clusters, cluster, size):
    result = sha256()
    while size:
        if not 3 <= cluster < clusters + 2:
            raise ValueError('FAT32 file cluster outside data area')
        following, = struct.unpack_from('<I', table, cluster * 4)
        if not following:
            raise ValueError('free or shared FAT32 file cluster')
        # Consume the in-memory link once, detecting both cycles and aliases.
        struct.pack_into('<I', table, cluster * 4, 0)
        stream.seek(first + (cluster - 2) * 4096)
        count = min(size, 4096)
        result.update(read_exact(stream, count))
        size -= count
        cluster = following
    if not 0x0ffffff8 <= cluster <= 0x0fffffff:
        raise ValueError('unexpected FAT32 chain end')
    return result.hexdigest()


def fat_readback(disk: Path, expected: dict[str, tuple[int, str]]) -> dict[str, str]:
    """Check the ordered guest paths, byte lengths and SHA-256s before boot."""
    if tuple(expected) not in ((probe_path,), page_paths, (probe_path, font_path), (*page_paths, font_path),
                               (probe_path, font_path, viewport_path)):
        raise ValueError('unexpected ClarkE work disk paths or order')
    observed = {}
    with disk.open('rb') as stream:
        table, first, clusters, root = read_layout(stream)
        cursor = 0
        for path, (size, checksum) in expected.items():
            alias = short_names[path]
            if path.endswith('.HTML'):
                if root[cursor:cursor + 32] != html_record(path, alias):
                    raise ValueError('unexpected FAT32 long name for ' + path)
                cursor += 32
            entry = root[cursor:cursor + 32]
            cursor += 32
            if entry[:11] != alias or entry[11:13] != b'\x20\x00':
                raise ValueError('unexpected FAT32 directory entry for ' + path)
            if type(size) is not int or size <= 0 or size != struct.unpack_from('<I', entry, 28)[0]:
                raise ValueError('FAT32 size differs for ' + path)
            cluster = (struct.unpack_from('<H', entry, 20)[0] << 16) | struct.unpack_from('<H', entry, 26)[0]
            observed[path] = file_digest(stream, table, first, clusters, cluster, size)
            if observed[path] != checksum:
                raise ValueError('FAT32 digest differs for ' + path)
        if any(root[cursor:]) or any(memoryview(table)[12:]):
            raise ValueError('unexpected FAT32 directory entry or unused allocation')
    return observed
