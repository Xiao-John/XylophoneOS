# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Inspect a binary record and verify the parts written by split."""
from xypm_format import require


def cases(folder):
    sample = "/usr/share/sbase_bytes/labels.bin"
    return [
        (f"od -A x -t x1 {sample}", 0, "0000000  58  4f  53  31", "0000010"),
        (f"od -A d -j 5 -N 5 -t c {sample}", 0, "0000005   m   a   n   g   o"),
        ("od /missing.bin", 1, "open /missing.bin:"),
        (f"strings -t d {sample}", 0, "0: XOS1", "5: mango", "11: lime"),
        (f"strings -n 5 {sample}", 0, "mango\n"),
        (f"strings -n 0 {sample}", 1, "strtonum 0: too small"),
        (f"cksum {sample}", 0, f"3807078206 16 {sample}"),
        ("cksum /missing.bin", 1, "open /missing.bin:"),
        (f"split -d -b 8 {sample} {folder}/chunk", 0),
        (f"cksum {folder}/chunk00 {folder}/chunk01", 0,
         f"2215759043 8 {folder}/chunk00", f"3308296159 8 {folder}/chunk01"),
        (f"split -b 0 {sample} {folder}/invalid", 1, "size needs to be positive"),
    ]


def check_files(phase, read, absent):
    require(read("chunk00") == b"XOS1\x00man", "first split part differs")
    require(read("chunk01") == b"go\x00lime\x00", "second split part differs")
    absent("chunk02")
    absent("invalidaa")
