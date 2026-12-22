#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Create the six-file qoiconv source archive from the pinned QOI and stb trees."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import tarfile
import urllib.request


def pack(lock, source):
    result = io.BytesIO()
    with tarfile.open(fileobj=result, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        for item in lock["files"]:
            name = item["path"]
            if source:
                data = (source / name).read_bytes()
            else:
                with urllib.request.urlopen(item["url"], timeout=30) as response:
                    data = response.read(item["size"] + 1)
            if len(data) != item["size"] or hashlib.sha256(data).hexdigest() != item["sha256"]:
                raise ValueError(f"unexpected source bytes for {name}")
            entry = tarfile.TarInfo("qoi/" + name)
            entry.size = len(data)
            tar.addfile(entry, io.BytesIO(data))
    return result.getvalue()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cache", type=Path)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--source", type=Path, help="directory with the locked files and stb/ subdirectory")
    group.add_argument("--download", action="store_true", help="fetch the locked files")
    args = parser.parse_args()
    lock = json.loads(Path(__file__).with_name("source_lock.json").read_text())
    data = pack(lock, args.source)
    if hashlib.sha256(data).hexdigest() != lock["sha256"]:
        raise ValueError("unexpected archive digest")
    args.cache.mkdir(parents=True, exist_ok=True)
    path = args.cache / lock["archive"]
    if not path.exists() or path.read_bytes() != data:
        with path.open("xb") as file:
            file.write(data)
    print(path)


if __name__ == "__main__":
    main()
