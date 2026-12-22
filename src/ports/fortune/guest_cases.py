# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check default cards, search, and a new database written inside the guest."""
from struct import pack

from xypm_format import require


def fixtures(folder):
    return {"fortune_demo": b"One sun.\n%\nTwo moons.\n"}


def cases(folder):
    demo = f"{folder}/fortune_demo"
    return [
        ("fortune", 0, "XOS pocket note:"),
        ("fortune -l", 0, "A paper boat", "drawing of the sea."),
        ("fortune -i -m BOOKSHELF", 0, "Every staircase is a bookshelf for shoes."),
        ("fortune -m unmatchedword", 1),
        ("fortune -w", 1, "-w is unavailable on this platform"),
        ("fortune /fortune_missing", 1, "Cannot open", "fortune_missing"),
        (f"strfile {demo}", 0, "There were 2 strings", "Longest string: 11 bytes"),
        (f"fortune -m moons {demo}", 0, "Two moons."),
        (f"fortune -l {demo}", 1, "no fortune of the requested length"),
        ("strfile /fortune_missing", 1, "strfile: open", "fortune_missing"),
    ]


def check_files(phase, read, absent):
    expected = pack(">5I4s3Q", 1, 2, 11, 9, 0, b"%", 0, 11, 22)
    require(read("fortune_demo.dat") == expected, "strfile index differs")
    require(read("fortune_demo") == fixtures("")["fortune_demo"], "strfile input changed")
