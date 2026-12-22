# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise full LZFSE coding, the empty stream and failure paths."""
from hashlib import sha256

from xypm_format import require

source = bytes(range(256)) * 32 + b"XOS LZFSE\x00" * 73


def fixtures(folder):
    return {"lf.dat": source, "lf.empty": b"", "lf.bad": b"not an LZFSE stream\n"}


def cases(folder):
    encode = f"lzfse -encode -v -i {folder}/lf.dat -o {folder}/lf.fse"
    return [
        (encode, 0, "LZFSE encode", "Input size: 8922 B"),
        (f"lzfse -decode -v -i {folder}/lf.fse -o {folder}/lf.out", 0, "LZFSE decode",
         "Output size: 8922 B"),
        (f"lzfse -encode -i {folder}/lf.empty -o {folder}/lf.zero", 0),
        (f"lzfse -decode -i {folder}/lf.zero -o {folder}/lf.blank", 0),
        (encode, 1, "File exists"),
        (f"lzfse -decode -i {folder}/lf.bad -o {folder}/lf.err", 1, "Invalid or truncated LZFSE stream"),
        (f"lzfse -encode -i {folder}/lf.missing -o {folder}/lf.none", 1, "lf.missing:"),
    ]


def check_files(phase, read, absent):
    packed = read("lf.fse")
    require(sha256(packed).hexdigest() ==
            "e1c834bd0fb6973e393326f5526b9d3a3abe9666b65e226780e567f5079eeb50",
            "LZFSE encoded bytes differ")
    require(read("lf.out") == read("lf.dat") == source, "LZFSE round trip differs")
    require(read("lf.zero") == b"bvx-\0\0\0\0bvx$", "unexpected empty LZFSE stream")
    require(read("lf.blank") == b"", "empty file did not round trip")
    absent("lf.err")
    absent("lf.none")
