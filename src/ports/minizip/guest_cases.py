# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Read archives written by another program and independently verify new ZIPs."""
import io
import zipfile

from xypm_format import require

text = b"XOS notes\n" * 32
data = bytes(range(256)) * 12


def fixtures(folder):
    with io.BytesIO() as buf:
        with zipfile.ZipFile(buf, "w") as archive:
            entry = zipfile.ZipInfo("foreign.bin")
            archive.writestr(entry, data, compress_type=zipfile.ZIP_DEFLATED)
        return {"foreign.zip": buf.getvalue(), "notes.txt": text, "bad.zip": b"text\n"}


def cases(folder):
    return [
        (f"minizip -j {folder}/notes.zip {folder}/notes.txt /user.txt", 0, "creating"),
        (f"miniunz -l {folder}/notes.zip", 0, "notes.txt", "user.txt", "CRC-32"),
        (f"miniunz -e {folder}/foreign.zip -d {folder}", 0, "extracting: foreign.bin"),
        (f"miniunz {folder}/notes.zip missing.txt -d {folder}", 2, "not found in the zipfile"),
        (f"minizip -j {folder}/absent.zip /missing.txt", 1, "cannot add /missing.txt"),
        (f"miniunz -l {folder}/bad.zip", 1, "Cannot open"),
    ]


def check_files(phase, read, absent):
    require(read("foreign.bin") == data, "foreign ZIP payload mismatch")
    with zipfile.ZipFile(io.BytesIO(read("notes.zip"))) as archive:
        require(archive.namelist() == ["notes.txt", "user.txt"], "wrong ZIP directory")
        require(archive.read("notes.txt") == text and
                archive.read("user.txt") == b"local ports: user file\n", "ZIP payload mismatch")
    absent("absent.zip")
