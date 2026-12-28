# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Launch an extracted XylophoneOS Revival disk bundle in QEMU."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
from typing import List, Optional


MACHINE = "pc-i440fx-10.0"


def storage_backend(storage: dict) -> str:
    """Decode only the PCI placement supported by the QEMU PC launchers."""
    if not isinstance(storage, dict):
        raise ValueError("invalid storage configuration")
    for name, instance, backend in (("ata_primary_master", 0, "ata"),
                                    ("virtio_blk_modern", 49, "virtio"),
                                    ("nvme_pcie_nvm", 49, "nvme")):
        if (storage.get("backend") == name and type(storage.get("pci_instance")) is int
                and storage["pci_instance"] == instance):
            return backend
    raise ValueError("unsupported work disk or PCI address in system manifest")


def install_storage_matches(system: dict, install: dict) -> bool:
    """Historical ATA installers did not record their work disk."""
    if "storage_backend" in install:
        return install["storage_backend"] == system.get("storage_backend")
    return "storage_backend" not in system or storage_backend(system["storage_backend"]) == "ata"


def image_backend(image: Path) -> str:
    """Match the boot image, including extracted releases and standalone SDKs."""
    image = Path(image)
    names = ("manifest.json", "system-manifest.json", "install_manifest.json")
    if image.name == "xos-install-dash.iso":
        names = ("install_manifest.json", "manifest.json", "system-manifest.json")
    for name in names:
        path = image.with_name(name)
        if not path.is_file():
            continue
        metadata = json.loads(path.read_text(encoding="utf-8"))
        if not isinstance(metadata, dict):
            raise ValueError("invalid system manifest")
        if "storage_backend" in metadata:
            return storage_backend(metadata["storage_backend"])
        # Earlier install manifests predate the trusted QEMU profile.
        if name == "install_manifest.json" and not image.with_name("manifest.json").is_file():
            return "ata"
    # Standalone recovery media and historical disk images have no PC profile.
    return "ata" if image.suffix.lower() != ".iso" else "virtio"


def qemu_executable(requested: str) -> str:
    resolved = shutil.which(requested)
    if resolved is not None:
        return resolved
    candidate = Path(requested).expanduser()
    if candidate.is_file():
        return str(candidate.resolve())
    raise FileNotFoundError(
        f"QEMU executable not found: {requested!r}. Install QEMU and retry, or pass --qemu PATH."
    )


def image_path(folder: Path, name: str) -> Path:
    path = (folder / name).expanduser().resolve()
    if "," in str(path):
        raise ValueError(
            f"Image path contains a comma, which QEMU's -drive syntax cannot represent safely: {path}. "
            "Move the extracted images to a directory whose path has no commas."
        )
    if not path.is_file():
        raise FileNotFoundError(f"Required image is missing: {path}")
    return path


def build_command(qemu: str, boot_image: Path, work_disk: Path,
                  display: Optional[str]) -> List[str]:
    command = [
        qemu,
        "-machine", MACHINE,
        "-accel", "tcg",
        "-cpu", "qemu64,+rdrand",
        "-m", "512",
        "-smp", "1",
        "-net", "none",
        "-boot", "order=d",
        "-drive", f"file={boot_image},format=raw,if=ide,index=2,media=cdrom,readonly=on",
        "-serial", "stdio",
        "-monitor", "none",
    ]
    backend = image_backend(boot_image)
    if backend == "virtio":
        command += ["-drive", f"file={work_disk},format=raw,if=none,id=xoswork,cache=writeback",
                    "-device", "virtio-blk-pci,drive=xoswork,disable-legacy=on,disable-modern=off,addr=06.0"]
    elif backend == "ata":
        command += ["-drive", f"file={work_disk},format=raw,if=ide,index=0,media=disk"]
    else:
        raise ValueError("release launcher requires a Virtio or ATA work disk")
    if display is None:
        command += ["-display", "none"]
    else:
        command += ["-display", display]
    return command


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--image-dir", type=Path, default=Path(__file__).resolve().parent,
        help="directory containing xos-install-dash.iso and work_disk.img (default: this script's directory)",
    )
    parser.add_argument("--qemu", default="qemu-system-x86_64",
                        help="QEMU executable name or path")
    parser.add_argument("--display", choices=("cocoa", "gtk", "sdl"),
                        help="optional QEMU display backend; default is headless")
    args = parser.parse_args(argv)

    try:
        qemu = qemu_executable(args.qemu)
        folder = args.image_dir.expanduser().resolve()
        boot_image = image_path(folder, "xos-install-dash.iso")
        work_disk = image_path(folder, "work_disk.img")
        command = build_command(qemu, boot_image, work_disk, args.display)
    except (FileNotFoundError, ValueError) as error:
        print(f"launch error: {error}", file=sys.stderr)
        return 2

    print(f"Launching XylophoneOS Revival with {MACHINE}; serial console is attached to this terminal.")
    try:
        return subprocess.run(command, check=False).returncode
    except OSError as error:
        print(f"launch error: could not start QEMU: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
