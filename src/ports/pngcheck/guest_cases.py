# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Distinguish a broken PNG signature, IDAT checksum and compressed stream."""
from zlib import crc32

from xypm_format import require

# The same four RGBA pixels as the qoiconv example, with a single IDAT chunk.
png = bytes.fromhex(
    "89504e470d0a1a0a0000000d494844520000000200000002080600000072b60d24"
    "0000001449444154789c63f8cfc0f01f081b18c0341000003fd708798f138a8a"
    "0000000049454e44ae426082"
)


def fixtures(folder):
    crc_error = bytearray(png)
    crc_error[64] ^= 1
    stream_error = bytearray(png)
    stream_error[60] ^= 1
    # Recompute the IDAT CRC so only the inner zlib checksum fails.
    stream_error[61:65] = crc32(stream_error[37:61]).to_bytes(4, "big")
    return {"pixel.png": png, "crc.png": bytes(crc_error),
            "stream.png": bytes(stream_error), "short.png": b"text\n"}


def cases(folder):
    return [
        (f"pngcheck {folder}/pixel.png", 0, "OK:", "2x2, 32-bit RGB+alpha"),
        (f"pngcheck -vv {folder}/pixel.png", 0, "chunk IHDR", "chunk IDAT",
         "zlib: deflated", "0 0 (2 out of 2)", "chunk IEND", "No errors detected"),
        (f"pngcheck {folder}/crc.png", 2, "CRC error in chunk IDAT"),
        (f"pngcheck {folder}/stream.png", 2, "zlib: inflate error = -3"),
        (f"pngcheck {folder}/short.png", 2, "cannot read PNG or MNG signature"),
        ("pngcheck /missing.png", 2, "ERROR: /missing.png"),
    ]


def check_files(phase, read, absent):
    for name, content in fixtures(None).items():
        require(read(name) == content, "pngcheck input changed: " + name)
