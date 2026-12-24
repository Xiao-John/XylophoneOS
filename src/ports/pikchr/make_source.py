#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Pack the pinned, generated pikchr.c from the Fossil release into a local USTAR."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import tarfile
import urllib.request


def pack(source):
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as archive:
        info = tarfile.TarInfo("pikchr/pikchr.c")
        info.size = len(source)
        archive.addfile(info, io.BytesIO(source))
    return buf.getvalue()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cache", type=Path)
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--source", type=Path, help="local unmodified pikchr.c file")
    inputs.add_argument("--download", action="store_true", help="fetch the pinned blob")
    args = parser.parse_args()
    lock = json.loads(Path(__file__).with_name("source_lock.json").read_text())
    item, = lock["files"]
    if args.source:
        source = args.source.read_bytes()
    else:
        with urllib.request.urlopen(item["url"], timeout=30) as response:
            source = response.read(item["size"] + 1)
    if len(source) != item["size"] or hashlib.sha256(source).hexdigest() != item["sha256"]:
        raise ValueError("pikchr.c differs from the upstream source lock")
    data = pack(source)
    if hashlib.sha256(data).hexdigest() != lock["sha256"]:
        raise ValueError("USTAR differs from the archive lock")
    args.cache.mkdir(parents=True, exist_ok=True)
    target = args.cache / lock["archive"]
    if not target.exists() or target.read_bytes() != data:
        with target.open("xb") as archive:
            archive.write(data)
    print(target)


if __name__ == "__main__":
    main()
