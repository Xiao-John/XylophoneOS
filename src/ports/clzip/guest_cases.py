# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check a lzip member, its size report, and failed output cleanup."""
from xypm_format import require


source = (b"XOS clzip.\n" + bytes(range(32))) * 80
# clzip -0 on the host, with the raw payload independently decoded by liblzma.
member = bytes.fromhex(
    "4c5a4950010c002c13c6a92e5e4d1bae7471d11dc019f25a1179621d53367172"
    "2639974e87d3a3dc3c851cbb32fdbe098c09c36cb1dd0b63e1fae368449fb1ae"
    "1e1e6b42145071a632ffffbcb40000648cbbbb700d0000000000006300000000"
    "000000"
)


def fixtures(folder):
    broken = bytearray(member)
    broken[-20] ^= 1  # Low bit of stored CRC32.
    return {"cz.dat": source, "cz.crc": bytes(broken), "cz.bad": b"This is not a lzip file.\n"}


def cases(folder):
    encode = f"clzip -0kv -o {folder}/cz.lz {folder}/cz.dat"
    return [
        (encode, 0, "3440 in, 99 out."),
        (f"clzip -tv {folder}/cz.lz", 0, "cz.lz: ok"),
        (f"clzip -lv {folder}/cz.lz", 0, "uncompressed", "4 KiB", "3440", "99", "cz.lz"),
        (f"clzip -dkv -o {folder}/cz.out {folder}/cz.lz", 0, "cz.lz: done"),
        (encode, 1, "Output file already exists"),
        (f"clzip -dk -o {folder}/cz.err {folder}/cz.crc", 2, "CRC mismatch", "Deleting output file"),
        (f"clzip -t {folder}/cz.bad", 2, "Bad magic number"),
        (f"clzip -t {folder}/cz.none", 1, "Can't open input file"),
    ]


def check_files(phase, read, absent):
    require(read("cz.lz") == member, "clzip member mismatch")
    require(read("cz.dat") == read("cz.out") == source, "clzip round trip differs")
    require(read("cz.crc") == fixtures("")["cz.crc"], "corrupt input changed")
    absent("cz.err")
