#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Package only the signed Apple Silicon CLI, paired guest, SDK, example and notices."""

import hashlib
import json
from pathlib import Path
import plistlib
import stat
import subprocess
import tempfile
import zipfile

from aarch64_cxx import verify as verify_sdk
from build_xew import cat_source, host, host_sources, host_tools, package, root, sha256, system
from run_aarch64 import ESP_NAME

bundle_name = "xew_apple_silicon"
archive = host.parent / (bundle_name + ".zip")
prefix_size = 2 << 20
disk_size = 512 << 20
notices = ("LICENSE", "NOTICE", "licenses/mit_legacy.txt", "licenses/apache_2_0_legacy.txt",
           "licenses/legacy_mit_files.json", "licenses/mitnc_exceptions.json",
           "docs/license_compatibility.md", "licenses/fatfs.txt")


def digest(data):
    return hashlib.sha256(data).hexdigest()


def compact_disk(path, expected):
    if path.is_symlink() or not path.is_file() or path.stat().st_size != disk_size:
        raise ValueError("expected a 512 MiB FAT32 template")
    zeros = bytes(1 << 20)
    with path.open("rb") as image:
        prefix = image.read(prefix_size)
        checksum = hashlib.sha256(prefix)
        for _ in range((disk_size - prefix_size) // len(zeros)):
            block = image.read(len(zeros))
            if block != zeros:
                raise ValueError("work template has data outside the packaged prefix")
            checksum.update(block)
        if image.read(1) or checksum.hexdigest() != expected:
            raise ValueError("work template changed")
    return prefix + hashlib.sha256(prefix).digest()


def verified_file(path, expected=None):
    if path.is_symlink() or not path.is_file() or not path.resolve().is_relative_to(root):
        raise ValueError(f"unexpected package input: {path.name}")
    data = path.read_bytes()
    if expected is not None and digest(data) != expected:
        raise ValueError(f"package input changed: {path.name}")
    return data


def inventory():
    receipt = json.loads(verified_file(system / "host.json"))
    guest = json.loads(verified_file(system / "manifest.json", receipt["guest_manifest"]))
    profile = "apple_vz_aarch64_v1"
    if (receipt["profile"] != profile or receipt["sources"] != host_sources() or receipt["tools"] != host_tools()
            or guest["platform"] != "apple_vz" or guest["arch"] != "aarch64"
            or guest["trusted_virtio"] is not True or guest["stage"] != "native"):
        raise ValueError("expected the current Apple Silicon build")
    for name, expected in guest["sources"].items():
        verified_file(root / name, expected)
    subprocess.run(["codesign", "--verify", "--strict", host], check=True)
    entitlements = subprocess.check_output(["codesign", "-d", "--entitlements", "-", "--xml", host],
                                          stderr=subprocess.DEVNULL)
    if plistlib.loads(entitlements).get("com.apple.security.virtualization") is not True:
        raise ValueError("missing virtualization entitlement")
    sdk = verify_sdk(system / "sdk")
    if sdk["build_id"] != guest["build_id"]:
        raise ValueError("unpaired AArch64 SDK")
    files = {name: verified_file(root / name) for name in notices}
    marker = verified_file(system / "balloon_v1")
    if marker != bytes.fromhex(guest["artifacts"][ESP_NAME]["sha256"]):
        raise ValueError("unpaired balloon profile")
    files["xew_guest/balloon_v1"] = marker
    files["xew"] = verified_file(host, receipt["binary"])
    files["README.md"] = verified_file(package / "package_readme.md")
    files["examples/cat.cpp"] = verified_file(cat_source, receipt["sources"][cat_source.relative_to(root).as_posix()])
    files["xew_guest/user_cat.elf"] = verified_file(system / "user_cat.elf", receipt["cat"])
    files["examples/command_probe.cpp"] = verified_file(root / "tests/fixtures/xew/command_probe.cpp")
    for name in (ESP_NAME, "user_hello.elf", "user_demo.elf", "sdk/manifest.json"):
        files["xew_guest/" + name] = verified_file(system / name, guest["artifacts"][name]["sha256"])
    for name, expected in sdk["files"].items():
        files["xew_guest/sdk/" + name] = verified_file(system / "sdk" / name, expected)
    files["xew_guest/work_template.seed"] = compact_disk(system / "work_template.img", receipt["template"])
    metadata = {"version": 1, "profile": profile, "build_id": guest["build_id"], "work_bytes": disk_size,
                "work_template_sha256": receipt["template"], "guest_manifest_sha256": receipt["guest_manifest"],
                "host_manifest_sha256": sha256(system / "host.json"), "signature": "ad_hoc"}
    files["profile.json"] = (json.dumps(metadata, indent=2, sort_keys=True) + "\n").encode()
    files["SHA256SUMS"] = "".join(f"{digest(data)}  {name}\n" for name, data in sorted(files.items())).encode()
    return files


def write_archive(path, files):
    with zipfile.ZipFile(path, "x", compression=zipfile.ZIP_DEFLATED) as output:
        for name, data in sorted(files.items()):
            entry = zipfile.ZipInfo(f"{bundle_name}/{name}", date_time=(1980, 1, 1, 0, 0, 0))
            entry.create_system = 3
            entry.external_attr = (stat.S_IFREG | (0o755 if name == "xew" else 0o644)) << 16
            output.writestr(entry, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)


def verify_archive(path, files):
    with zipfile.ZipFile(path) as source:
        expected = [f"{bundle_name}/{name}" for name in sorted(files)]
        if source.namelist() != expected:
            raise ValueError("unexpected package inventory")
        for entry in source.infolist():
            name = entry.filename.split("/", 1)[1]
            mode = stat.S_IFREG | (0o755 if name == "xew" else 0o644)
            if (entry.external_attr >> 16 != mode or entry.file_size != len(files[name])
                    or source.read(entry) != files[name]):
                raise ValueError(f"incorrect package member: {name}")


def main():
    files = inventory()
    with tempfile.TemporaryDirectory(dir=archive.parent) as scratch:
        stage = Path(scratch) / archive.name
        write_archive(stage, files)
        verify_archive(stage, files)
        stage.replace(archive)
    print(f"[xew] {archive.relative_to(root)} files={len(files)} bytes={archive.stat().st_size} sha256={sha256(archive)}")


if __name__ == "__main__":
    main()
