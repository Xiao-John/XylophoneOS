#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Assemble the local Apple Silicon host, paired XOS ESP and sparse first-run disk."""

import json
from pathlib import Path
import platform
import subprocess
import tempfile

from aarch64_cxx import build as build_program
from build_aarch64 import build, sha256
from make_work_disk import create_fat32
from work_disk import transfer

root = Path(__file__).resolve().parents[1]
package = root / "tools/xew_macos"
system = root / "build/xew_guest"
host = root / "build/xew"
cat_source = package / "examples/cat.cpp"


def host_sources():
    files = [Path(__file__).resolve(), root / "scripts/build_xew_macos.sh", root / "scripts/make_work_disk.py",
             root / "scripts/work_disk.py", root / "scripts/work_disk_host.cpp",
             cat_source, package / "Package.swift", package / "xew.entitlements",
             *sorted((package / "Sources").rglob("*.swift"))]
    return {path.relative_to(root).as_posix(): sha256(path) for path in files}


def host_tools():
    compiler = Path(subprocess.check_output(["xcrun", "--find", "swiftc"], text=True).strip())
    return {"swift": subprocess.check_output(["swiftc", "--version"], text=True).splitlines()[0],
            "swiftc_sha256": sha256(compiler),
            "macos_sdk": subprocess.check_output(["xcrun", "--sdk", "macosx", "--show-sdk-version"],
                                                text=True).strip()}


def main():
    if (platform.system(), platform.machine()) != ("Darwin", "arm64"):
        raise SystemExit("XEW requires Apple Silicon macOS")
    sources, tools = host_sources(), host_tools()
    binary = Path(subprocess.check_output(["sh", root / "scripts/build_xew_macos.sh"], text=True).strip())
    build(system, trusted_virtio=True, platform="apple_vz")
    with tempfile.TemporaryDirectory(dir=system) as folder:
        stage = Path(folder)
        # This example lives solely on the work disk and uses the exported SDK.
        cat = stage / "user_cat.elf"
        build_program(system / "sdk", [cat_source], cat)
        image = stage / "work_template.img"
        create_fat32(image, 512)
        transfer(image, "mkdir", "/xew")
        for name in ("demo", "hello"):
            transfer(image, "import", "/xew/" + name, system / f"user_{name}.elf")
        transfer(image, "import", "/xew/cat", cat)
        executable = stage / "xew"
        # Leave SwiftPM's symbol-bearing build intact. Remove host-specific
        # object paths from the distribution copy before signing that copy.
        subprocess.run(["xcrun", "strip", "-S", "-o", executable, binary], check=True)
        subprocess.run(["codesign", "--force", "--sign", "-", "--entitlements",
                        package / "xew.entitlements", executable], check=True)
        subprocess.run(["codesign", "--verify", "--strict", executable], check=True)
        if sources != host_sources() or tools != host_tools():
            raise RuntimeError("XEW sources or tools changed during build")
        record = {"profile": "apple_vz_aarch64_v1", "sources": sources, "binary": sha256(executable),
                  "tools": tools,
                  "guest_manifest": sha256(system / "manifest.json"), "template": sha256(image), "cat": sha256(cat)}
        receipt = stage / "host.json"
        receipt.write_text(json.dumps(record, indent=2, sort_keys=True) + "\n")
        marker = stage / "balloon_v1"
        marker.write_bytes(bytes.fromhex(sha256(system / "xos-uefi-esp.img")))
        marker.replace(system / marker.name)
        image.replace(system / image.name)
        cat.replace(system / cat.name)
        executable.replace(host)
        receipt.replace(system / receipt.name)
    print(f"[xew] start with {host.relative_to(root)}")


if __name__ == "__main__":
    main()
