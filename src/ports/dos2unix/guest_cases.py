# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Round-trip line endings and verify all written bytes, including failure cleanup."""
from xypm_format import require


def fixtures(folder):
    return {"d2u_mac.txt": b"left\rright\r", "d2u_bin.dat": b"A\0B\r\n"}


def cases(folder):
    sample = "/usr/share/dos2unix/dos.txt"
    unix = f"{folder}/d2u_lf.txt"
    dos = f"{folder}/d2u_crlf.txt"
    binary = f"{folder}/d2u_bin.dat"
    return [
        (f"dos2unix -idu {sample}", 0, "2       0  " + sample),
        (f"dos2unix -n {sample} {unix}", 0, "in Unix format..."),
        (f"unix2dos -n {unix} {dos}", 0, "in DOS format..."),
        (f"dos2unix -q -O -c mac {folder}/d2u_mac.txt", 0, "left\nright\n"),
        (f"dos2unix -n {sample} {dos}", 1, "use -O or -n with a new destination"),
        (f"unix2dos {unix}", 1, "use -O or -n with a new destination"),
        (f"dos2unix -n {sample}", 1, "missing destination in new-file mode"),
        (f"dos2unix --error-binary -n {binary} {folder}/d2u_skip.txt", 1, "Skipping binary file"),
    ]


def check_files(phase, read, absent):
    require(read("d2u_lf.txt") == b"north\nsouth\n", "dos2unix LF conversion differs")
    require(read("d2u_crlf.txt") == b"north\r\nsouth\r\n", "unix2dos CRLF round trip differs")
    absent("d2u_skip.txt")
