# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Fetch or read the pinned standalone GRUB EFI programs for local boot images."""

import hashlib
import io
import json
from pathlib import Path
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
LOCK_PATH = ROOT / "config/grub_efi.json"
LOCK = json.loads(LOCK_PATH.read_text())


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def member_bytes(deb: bytes, member: str) -> bytes:
    # The package is pinned before parsing. Read one regular member into memory,
    # never unpack other archive paths or execute package installation scripts.
    if not deb.startswith(b"!<arch>\n"):
        raise ValueError("invalid Debian ar signature")
    offset = 8
    while offset + 60 <= len(deb):
        header = deb[offset:offset + 60]
        size = int(header[48:58])
        offset += 60
        if header[58:] != b"\x60\n" or size < 0 or offset + size > len(deb):
            raise ValueError("invalid Debian ar member")
        if header[:16].rstrip(b" /") == b"data.tar.xz":
            with tarfile.open(fileobj=io.BytesIO(deb[offset:offset + size]), mode="r:xz") as data:
                item = data.getmember(member)
                if not item.isfile() or not 0 < item.size <= 8 << 20:
                    raise ValueError("unexpected GRUB EFI member")
                return data.extractfile(item).read()
        offset += size + (size & 1)
    raise ValueError("missing data.tar.xz")


def prepare(cache: Path, arch: str, *, download: bool = False) -> bytes:
    spec = LOCK[arch]
    package = cache / spec["package"]
    if package.is_file():
        data = package.read_bytes()
    elif download:
        with urllib.request.urlopen(LOCK["base"] + spec["package"], timeout=40) as response:
            data = response.read(16 << 20)
    else:
        raise ValueError(f"missing {package.name}, run boot_manager.py fetch-grub first")
    if digest(data) != spec["sha256"]:
        raise ValueError(f"GRUB package digest mismatch for {arch}")
    efi = member_bytes(data, spec["member"])
    if digest(efi) != spec["efi_sha256"]:
        raise ValueError(f"GRUB program digest mismatch for {arch}")
    if download and not package.exists():
        cache.mkdir(parents=True, exist_ok=True)
        package.write_bytes(data)
    return efi


def menu(targets: dict) -> bytes:
    # These monolithic EFI images have /EFI/debian as their compiled prefix.
    lines = ["# XOS boot menu", "set timeout_style=menu"]
    for arch, info in targets.items():
        cpu = {"aarch64": "arm64", "x86_64": "x86_64"}[arch]
        lines.extend([f'if [ "$grub_cpu" = "{cpu}" ]; then',
                      f'  set timeout={info["seconds"]}',
                      f'  set default=xos_{info["default"].lower()}'])
        for slot in info["slots"]:
            lines.extend([f"  menuentry 'XOS {arch} - slot {slot}' --id xos_{slot.lower()} "
                          f"--hotkey={slot.lower()} {{",
                          f"    echo 'XOS GRUB {arch} slot {slot}'",
                          f'    chainloader /EFI/BOOT/XOS{info["tag"]}.EFI xos-slot={slot}',
                          "    boot", "  }"])
        lines.append("fi")
    lines.extend(["menuentry 'Return to firmware' --id firmware {", "  exit", "}"])
    return ("\n".join(lines) + "\n").encode("ascii")
