# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exact RGBA conversion through the QOI and PNG readers."""
from hashlib import sha256

from xypm_format import require

# Red, half-transparent green, fully transparent blue, white.
tiles = bytes.fromhex(
    "89504e470d0a1a0a0000000d494844520000000200000002080600000072b60d24"
    "0000001449444154789c63f8cfc0f01f081b18c0341000003fd708798f138a8a"
    "0000000049454e44ae426082"
)


def fixtures(folder):
    return {"tiles.png": tiles, "bad.png": b"text\n", "bad.qoi": b"text\n"}


def cases(folder):
    encode = f"qoiconv {folder}/tiles.png {folder}/tiles.qoi"
    return [
        (encode, 0),
        (f"qoiconv {folder}/tiles.qoi {folder}/round.png", 0),
        (f"qoiconv {folder}/round.png {folder}/again.qoi", 0),
        (encode, 1, "Couldn't write/encode"),
        (f"qoiconv {folder}/bad.png {folder}/invalid.qoi", 1, "Couldn't read header"),
        (f"qoiconv {folder}/bad.qoi {folder}/invalid.png", 1, "Couldn't load/decode"),
    ]


def check_files(phase, read, absent):
    expected = bytes.fromhex("716f6966000000020000000204005aff00ff0080ff0000ff00ffffffffff0000000000000001")
    require(read("tiles.qoi") == read("again.qoi") == expected, "QOI payload differs")
    require(sha256(read("round.png")).hexdigest() ==
            "0a48bb00fd32a413bf1ef0c2983c1bc18aa2e21c30b970e2f7f2e0628d240232", "PNG differs")
    absent("invalid.qoi")
    absent("invalid.png")
