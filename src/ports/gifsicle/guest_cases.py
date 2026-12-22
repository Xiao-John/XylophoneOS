# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Compose a pair of indexed frames and check visual equivalence after optimization."""
from hashlib import sha256

from xypm_format import require

# A 2x2 red, green, blue and white icon, as assembled by the giflib port.
first = bytes.fromhex(
    "47494638376102000200910000ff000000ff000000ffffffff2c0000000002000200000203443405003b"
)
second = first[:13] + first[16:19] + first[13:16] + first[19:]


def fixtures(folder):
    return {"gs1.gif": first, "gs2.gif": second, "gsbad.gif": b"not a GIF\n"}


def cases(folder):
    return [
        (f"gifsicle --delay=12 --loopcount=2 -o {folder}/gsloop.gif "
         f"{folder}/gs1.gif {folder}/gs2.gif", 0),
        (f"gifsicle --info {folder}/gsloop.gif", 0, "2 images", "logical screen 2x2",
         "loop count 2", "image #1 2x2", "delay 0.12s"),
        (f"gifsicle --optimize=2 -o {folder}/gsopt.gif {folder}/gsloop.gif", 0),
        (f"gifsicle --info {folder}/gsopt.gif", 0, "image #1 2x1", "delay 0.12s"),
        (f"gifdiff {folder}/gsloop.gif {folder}/gsopt.gif", 0),
        (f"gifsicle --resize-method=sample --resize 4x4 -o {folder}/gs4.gif {folder}/gs1.gif", 0),
        (f"gifdiff {folder}/gs1.gif {folder}/gs2.gif", 1, "frame #0 pixels differ: 0,0",
         "#FF0000", "#00FF00"),
        (f"gifsicle -o {folder}/gserr.gif {folder}/gsbad.gif", 1, "file not in GIF format"),
        (f"gifdiff {folder}/gs1.gif {folder}/gsbad.gif", 2, "file not in GIF format"),
    ]


def check_files(phase, read, absent):
    # Reference files were decoded independently as RGB24 with FFmpeg.
    require(read("gs1.gif") == first and read("gs2.gif") == second, "GIF input changed")
    require(sha256(read("gsloop.gif")).hexdigest() ==
            "4ad9dc120471688f24801667794ccb8b4895a2b3367e33fe9e32a8797a4f3ba4",
            "unexpected two-frame GIF")
    require(sha256(read("gs4.gif")).hexdigest() ==
            "c96b7d741c4c8df02e7c1b2e1a7113195ff04692a49d86c327c640ac3bf449e6",
            "unexpected nearest-neighbor enlargement")
    optimized = read("gsopt.gif")
    require(optimized.startswith(b"GIF89a\x02\0\x02\0") and optimized.endswith(b";") and
            b"NETSCAPE2.0\x03\x01\x02\0\0" in optimized and
            optimized.count(b"\x21\xf9\x04") == 2,
            "optimized GIF lacks its screen, loop or two frame controls")
    absent("gserr.gif")
