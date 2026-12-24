#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Assemble a reproducible USTAR of the four pinned upstream files."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import tarfile
import urllib.request


def pack(lock, source):
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        for item in lock["files"]:
            name = item["path"]
            if source:
                data = (source / name).read_bytes()
            else:
                url = f'https://raw.githubusercontent.com/lieff/minimp3/{lock["commit"]}/{name}'
                with urllib.request.urlopen(url, timeout=30) as response:
                    data = response.read(item["size"] + 1)
            if len(data) != item["size"] or hashlib.sha256(data).hexdigest() != item["sha256"]:
                raise ValueError(f"source mismatch for {name}")
            entry = tarfile.TarInfo("minimp3/" + name)
            entry.size = len(data)
            tar.addfile(entry, io.BytesIO(data))
    return buf.getvalue()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cache", type=Path)
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--download", action="store_true", help="fetch only the four pinned files")
    inputs.add_argument("--source", type=Path, help="read an existing source directory offline")
    args = parser.parse_args()
    lock = json.loads(Path(__file__).with_name("source_lock.json").read_text())
    data = pack(lock, args.source)
    if hashlib.sha256(data).hexdigest() != lock["sha256"]:
        raise ValueError("archive digest mismatch")
    args.cache.mkdir(exist_ok=True, parents=True)
    target = args.cache / lock["archive"]
    if not target.exists() or target.read_bytes() != data:
        with target.open("xb") as archive:
            archive.write(data)
    print(target)


if __name__ == "__main__":
    main()
