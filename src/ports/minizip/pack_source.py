#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Reconstitute the pinned subset of zlib with its two upstream MiniZip CLIs."""
import argparse
from hashlib import sha256
import io
import json
from pathlib import Path
import tarfile
import urllib.request


def pack(lock, source):
    buffer = io.BytesIO()
    with tarfile.open(fileobj=buffer, mode="w", format=tarfile.USTAR_FORMAT) as archive:
        for item in lock["files"]:
            name = item["path"]
            if source:
                data = (source / name).read_bytes()
            else:
                url = f'https://raw.githubusercontent.com/madler/zlib/{lock["commit"]}/{name}'
                with urllib.request.urlopen(url, timeout=30) as response:
                    data = response.read(item["size"] + 1)
            if len(data) != item["size"] or sha256(data).hexdigest() != item["sha256"]:
                raise ValueError("source mismatch: " + name)
            member = tarfile.TarInfo("zlib/" + name)
            member.size = len(data)
            archive.addfile(member, io.BytesIO(data))
    return buffer.getvalue()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cache", type=Path)
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--download", action="store_true", help="retrieve the exact files in the lock")
    inputs.add_argument("--source", type=Path, help="read a local zlib source directory")
    args = parser.parse_args()
    lock = json.loads(Path(__file__).with_name("source_lock.json").read_text())
    data = pack(lock, args.source)
    if sha256(data).hexdigest() != lock["sha256"]:
        raise ValueError("archive digest mismatch")
    args.cache.mkdir(exist_ok=True, parents=True)
    path = args.cache / lock["archive"]
    if not path.exists() or path.read_bytes() != data:
        with path.open("xb") as stream:
            stream.write(data)
    print(path)


if __name__ == "__main__":
    main()
