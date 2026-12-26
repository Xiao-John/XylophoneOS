# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check both attachment formats, their payloads and explicit output selection."""
from base64 import b64encode
from binascii import b2a_uu
import re

from xypm_format import require


payload = bytes(range(256)) + b"\x00"


def fixtures(folder):
    header = f"begin-base64 644 {folder}/header.bin\n".encode()
    return {
        "armor.bin": payload,
        "notice.b64": header + b64encode(b"XOS armor OK\n") + b"\n====\n",
        "short.b64": header + b"YWJj\n===\n",
    }


def cases(folder):
    sample = "/usr/share/sbase_armor/sample.bin"
    return [
        (f"uuencode -m {sample} demo.bin", 0, "begin-base64 ", "AP9YT1OABRcNCg==\n===="),
        (f"uuencode -o {folder}/data.uu {folder}/armor.bin {folder}/header.bin", 0),
        (f"uudecode -o {folder}/from_uu.bin {folder}/data.uu", 0),
        (f"uuencode -m -o {folder}/data.b64 {folder}/armor.bin {folder}/header.bin", 0),
        (f"uudecode -m -o {folder}/from_b64.bin {folder}/data.b64", 0),
        (f"uudecode {folder}/notice.b64", 0, "XOS armor OK"),
        (f"uudecode {folder}/short.b64", 1, "invalid uudecode footer"),
        (f"uudecode -o {folder}/from_uu.bin {folder}/notice.b64", 1,
         f"fopen {folder}/from_uu.bin:"),
        ("uuencode /missing.bin demo.bin", 1, "fopen /missing.bin:"),
        ("uudecode /missing.uu", 1, "fopen /missing.uu:"),
    ]


def check_files(phase, read, absent):
    require(read("armor.bin") == read("from_uu.bin") == read("from_b64.bin") == payload,
            "UU or Base64 round trip differs")
    chunks = [payload[i:i + 45] for i in range(0, len(payload), 45)]
    expected = {
        "data.uu": (b"begin", b"".join(b2a_uu(c, backtick=True) for c in chunks) + b"`\nend\n"),
        "data.b64": (b"begin-base64", b"".join(b64encode(c) + b"\n" for c in chunks) + b"====\n"),
    }
    for name, (prefix, body) in expected.items():
        header, _, data = read(name).partition(b"\n")
        pattern = prefix + rb" [0-7]{1,3} /" + phase.encode() + rb"/header\.bin"
        require(re.fullmatch(pattern, header) and data == body, f"incorrect encoding: {name}")
    absent("header.bin")
