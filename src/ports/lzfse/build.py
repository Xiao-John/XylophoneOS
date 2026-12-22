#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the LZFSE and LZVN codec objects with Apple's CLI."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_local"))
from local_port import build_port, require, sha_file


def build(ctx):
    src = ctx.source / "src"
    require(sha_file(ctx.source / "LICENSE") == ctx.lock["license_sha256"], "LZFSE license mismatch")
    ctx.receipt["input"]["commit"] = ctx.lock["commit"]
    units = """
        lzfse_main lzfse_encode lzfse_decode lzfse_encode_base lzfse_decode_base
        lzvn_encode_base lzvn_decode_base lzfse_fse
    """
    ctx.compile("lzfse", [src / (unit + ".c") for unit in units.split()],
                flags=["-std=c99", "-DNDEBUG", "-fvisibility=hidden"])
    ctx.license(ctx.source / "LICENSE")


if __name__ == "__main__":
    build_port(__file__, build)
