# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Calendar boundaries, ascending/descending ranges and expression exit conventions."""


def cases(folder):
    return [
        ("cal -m 2 2024", 0, "February 2024", "Mo Tu We Th Fr Sa Su", "26 27 28 29"),
        ("cal 9 1752", 0, "September 1752", " 1  2 14 15 16"),
        ("cal 13 2026", 1, "strtonum 13: too large"),
        ("cal -c 0 2026", 1, "strtonum 0: too small"),
        ("seq -s , 2 3 14", 0, "2,5,8,11,14"),
        ("seq -w 8 11", 0, "08\n09\n10\n11\n"),
        ("seq 3 -1 1", 0, "3\n2\n1\n"),
        ("seq 2 0 6", 1),
        ("seq 2 bad 6", 1, "bad: not a real number"),
        ("expr 100 - 58", 0, "\n42\n"),
        ("expr 7 - 7", 1, "\n0\n"),
        ("expr 10 / 0", 2, "division by zero"),
    ]
