# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Width, tab-stop and line-number formatting, including rejected arguments."""


def cases(folder):
    root = "/usr/share/sbase_layout"
    return [
        (f"fold -w 4 {root}/weather.txt", 0, "Rain\nfall\n\nSuns\nhine\n"),
        (f"fold -w 0 {root}/weather.txt", 1, "strtonum 0: too small"),
        (f"expand -t 4 {root}/tabs.txt", 0, "red 12\nblue    7\n"),
        (f"expand -t 4,2 {root}/tabs.txt", 1, "tablist must be ascending"),
        (f"unexpand -t 4 {root}/spaces.txt", 0, "red\t12\nblue\t7\n"),
        (f"unexpand -t 4,2 {root}/spaces.txt", 1, "tablist must be ascending"),
        (f"nl -b a -n rz -w 2 -s : {root}/weather.txt", 0, "01:Rainfall\n02:\n03:Sunshine\n"),
        (f"nl -n bad {root}/weather.txt", 1, "bad: bad format"),
        ("nl /missing.txt", 1, "fopen /missing.txt:"),
    ]
