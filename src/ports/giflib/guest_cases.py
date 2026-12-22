# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Assemble a two-by-two GIF and inspect both its color map and RGB bytes."""
from xypm_format import require

icon = b"""screen width 2
screen height 2
screen colors 4
screen background 0
screen map
  rgb 255 0 0 is R
  rgb 0 255 0 is G
  rgb 0 0 255 is B
  rgb 255 255 255 is W
end
image # 1
image bits 2 by 2
RG
BW
"""


def fixtures(folder):
    return {"icon.txt": icon, "bad.gif": b"text\n"}


def cases(folder):
    assemble = f"gifbuild -o {folder}/icon.gif {folder}/icon.txt"
    return [
        (assemble, 0),
        (f"giftext -c {folder}/icon.gif", 0, "Width = 2, Height = 2.",
         "0: ffh 00h 00h", "3: ffh ffh ffh", "GIF file terminated normally."),
        (f"gifbuild -d {folder}/icon.gif", 0, "screen colors 4", "image bits 2 by 2\n01\n23"),
        (f"gif2rgb -1 -o {folder}/icon.rgb {folder}/icon.gif", 0),
        (assemble, 1, "Failed to open given file"),
        (f"giftext {folder}/bad.gif", 1, "Failed to read from given file"),
        (f"gifbuild -d {folder}/bad.gif", 1, "Failed to read from given file"),
        (f"gif2rgb -1 -o {folder}/invalid.rgb {folder}/bad.gif", 1, "Failed to read from given file"),
    ]


def check_files(phase, read, absent):
    expected = bytes.fromhex(
        "47494638376102000200910000ff000000ff000000ffffffff2c0000000002000200000203443405003b"
    )
    require(read("icon.gif") == expected, "assembled GIF differs")
    require(read("icon.rgb") == bytes.fromhex("ff000000ff000000ffffffff"), "RGB pixels differ")
    absent("invalid.rgb")
