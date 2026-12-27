#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Assemble the local Apple Silicon host, paired XOS ESP and sparse first-run disk."""

import json
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile

from build_aarch64 import build, sha256
from make_work_disk import create_fat32

root = Path(__file__).resolve().parents[1]
package = root / "tools/xew_macos"
system = root / "build/xew_guest"
host = root / "build/xew"


def host_sources():
    files = [Path(__file__).resolve(), root / "scripts/build_xew_macos.sh", root / "scripts/make_work_disk.py",
             package / "Package.swift", package / "xew.entitlements", *sorted((package / "Sources").rglob("*.swift"))]
    return {path.relative_to(root).as_posix(): sha256(path) for path in files}


def main():
    if (platform.system(), platform.machine()) != ("Darwin", "arm64"):
        raise SystemExit("XEW requires Apple Silicon macOS")
    sources = host_sources()
    binary = Path(subprocess.check_output(["sh", root / "scripts/build_xew_macos.sh"], text=True).strip())
    build(system, trusted_virtio=True, platform="apple_vz")
    with tempfile.TemporaryDirectory(dir=system) as folder:
        stage = Path(folder)
        image = stage / "empty_fat32.img"
        create_fat32(image, 512)
        executable = stage / "xew"
        shutil.copy2(binary, executable)
        subprocess.run(["codesign", "--verify", "--strict", executable], check=True)
        if sources != host_sources():
            raise RuntimeError("XEW sources changed during build")
        record = {"profile": "apple_vz_aarch64_v1", "sources": sources, "binary": sha256(executable),
                  "swift": subprocess.check_output(["swift", "--version"], text=True).splitlines()[0],
                  "guest_manifest": sha256(system / "manifest.json"), "template": sha256(image)}
        receipt = stage / "host.json"
        receipt.write_text(json.dumps(record, indent=2, sort_keys=True) + "\n")
        image.replace(system / image.name)
        executable.replace(host)
        receipt.replace(system / receipt.name)
    print(f"[xew] start with {host.relative_to(root)}")


if __name__ == "__main__":
    main()
