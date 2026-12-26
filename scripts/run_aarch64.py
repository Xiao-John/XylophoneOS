# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Start the single-CPU XOS guest through AAVMF on QEMU virt."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess


DEFAULT_BUILD = Path(__file__).resolve().parents[1] / "build/aarch64"
ESP_NAME = "xos-uefi-esp.img"
MACHINE = "virt-10.0,virtualization=off,secure=off,gic-version=2,highmem=off"


def find_firmware(qemu: str) -> Path:
    if "AAVMF_CODE" in os.environ:
        firmware = Path(os.environ["AAVMF_CODE"])
        if not firmware.is_file():
            raise FileNotFoundError(f"AAVMF_CODE is not a file: {firmware}")
        return firmware.resolve()
    for directory in (Path(qemu).resolve().parents[1] / "share/qemu",
                      Path("/usr/share/qemu"), Path("/usr/local/share/qemu")):
        firmware = directory / "edk2-aarch64-code.fd"
        if firmware.is_file():
            return firmware.resolve()
    raise FileNotFoundError("Set AAVMF_CODE to an edk2-aarch64-code.fd firmware image")


def qemu_command(image: Path, work_disk: Path | None = None) -> list[str]:
    if not image.is_file():
        raise FileNotFoundError(f"AArch64 EFI system partition missing: {image}")
    qemu = shutil.which(os.environ.get("QEMU_AARCH64", "qemu-system-aarch64"))
    if not qemu:
        raise FileNotFoundError("Install qemu-system-aarch64 or set QEMU_AARCH64")
    firmware = find_firmware(qemu)
    esp = str(image.resolve()).replace(",", ",,")
    devices = []
    if work_disk is not None:
        if not work_disk.is_file() or work_disk.is_symlink() or image.samefile(work_disk):
            raise ValueError("expected a distinct, regular data image")
        work = str(work_disk.resolve()).replace(",", ",,")
        devices = ["-drive", f"if=none,id=work,format=raw,file={work}",
                   "-device", "virtio-blk-pci,disable-legacy=on,drive=work,addr=2"]
    return [
        qemu, "-machine", MACHINE, "-accel", "tcg", "-cpu", "cortex-a57",
        "-smp", "1", "-m", "512M", "-bios", str(firmware),
        "-drive", f"if=none,id=esp,format=raw,readonly=on,file={esp}",
        "-device", "virtio-blk-pci,drive=esp,bootindex=1,addr=1", *devices,
        "-nic", "none", "-display", "none", "-monitor", "none", "-serial", "stdio",
        "-no-reboot",
    ]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=DEFAULT_BUILD)
    parser.add_argument("--image", type=Path, help="explicit AArch64 EFI system partition")
    parser.add_argument("--work-disk", type=Path, help="writable raw FAT image for the trusted Files profile")
    args = parser.parse_args()
    try:
        command = qemu_command(args.image or args.build_dir / ESP_NAME, args.work_disk)
        raise SystemExit(subprocess.call(command))
    except (OSError, ValueError) as error:
        raise SystemExit(str(error)) from error
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
