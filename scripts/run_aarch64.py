# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Start the single-CPU XOS A0 guest through AAVMF on QEMU virt."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess


DEFAULT_BUILD = Path(__file__).resolve().parents[1] / "build/aarch64"
ESP_NAME = "xos-uefi-esp.img"
MACHINE = "virt-10.0,virtualization=off,secure=off"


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


def qemu_command(image: Path) -> list[str]:
    if not image.is_file():
        raise FileNotFoundError(f"AArch64 EFI system partition missing: {image}")
    qemu = shutil.which(os.environ.get("QEMU_AARCH64", "qemu-system-aarch64"))
    if not qemu:
        raise FileNotFoundError("Install qemu-system-aarch64 or set QEMU_AARCH64")
    firmware = find_firmware(qemu)
    esp = str(image.resolve()).replace(",", ",,")
    return [
        qemu, "-machine", MACHINE, "-accel", "tcg", "-cpu", "cortex-a57",
        "-smp", "1", "-m", "512M", "-bios", str(firmware),
        "-drive", f"if=none,id=esp,format=raw,readonly=on,file={esp}",
        "-device", "virtio-blk-pci,drive=esp,bootindex=1",
        "-nic", "none", "-display", "none", "-monitor", "none", "-serial", "stdio",
        "-no-reboot",
    ]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=DEFAULT_BUILD)
    parser.add_argument("--image", type=Path, help="explicit AArch64 EFI system partition")
    args = parser.parse_args()
    try:
        command = qemu_command(args.image or args.build_dir / ESP_NAME)
        raise SystemExit(subprocess.call(command))
    except FileNotFoundError as error:
        raise SystemExit(str(error)) from error
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
