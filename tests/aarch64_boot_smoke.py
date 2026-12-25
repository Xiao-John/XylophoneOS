# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check the virt ESP, loader rejection and common kernel runtime checks in AAVMF."""

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import select
import struct
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from build_uefi import build_fat32_esp_image  # noqa: E402
from elf_to_efi import parse_elf64  # noqa: E402
from run_aarch64 import DEFAULT_BUILD, ESP_NAME, qemu_command  # noqa: E402


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def capture(command: list[str], markers: list[str], serial: Path, stderr: Path,
            timeout: float, forbidden: list[bytes]) -> None:
    forbidden = forbidden + [b"[panic]", b"[fault]", b"Synchronous Exception",
                 b"Unhandled Exception", b"Data Abort", b"Instruction Abort"]
    output = bytearray()
    step = offset = 0
    settled = None
    deadline = time.monotonic() + timeout
    with stderr.open("wb") as errors, serial.open("wb") as log, subprocess.Popen(
        command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=errors,
    ) as proc:
        try:
            while True:
                now = time.monotonic()
                if settled is not None and now >= settled:
                    return
                if settled is None and now >= deadline:
                    raise TimeoutError(f"Missing {markers[step]!r}, see {serial.name} and {stderr.name}")
                if not select.select([proc.stdout], [], [], min(0.2, (settled or deadline) - now))[0]:
                    continue
                chunk = os.read(proc.stdout.fileno(), 8192)
                if not chunk:
                    raise RuntimeError(f"QEMU exited unexpectedly, see {stderr.name}")
                log.write(chunk)
                output.extend(chunk)
                if len(output) > (1 << 20):
                    raise RuntimeError("Unexpectedly long virt serial output")
                if any(token in output for token in forbidden):
                    raise AssertionError(f"Unexpected boot path, see {serial.name}")
                while step < len(markers):
                    needle = markers[step].encode("ascii")
                    position = output.find(needle, offset)
                    if position < 0:
                        break
                    offset = position + len(needle)
                    step += 1
                # Guests should remain alive. Collect the final line and catch
                # an immediate fault or an unexpected jump after the rejection.
                if step == len(markers) and settled is None:
                    settled = time.monotonic() + 0.25
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=3)


def run(build: Path, timeout: float, report: dict) -> None:
    manifest = json.loads((build / "manifest.json").read_text(encoding="utf-8"))
    build_id = manifest["build_id"]
    if not re.fullmatch(r"[0-9a-f]{16}", build_id):
        raise ValueError("Invalid AArch64 build_id")
    if (manifest["arch"], manifest["platform"], manifest["firmware"], manifest["stage"]) != (
            "aarch64", "virt", "uefi", "A1"):
        raise ValueError("Expected the AArch64 virt UEFI A1 profile")
    for name, expected in manifest["sources"].items():
        path = (ROOT / name).resolve()
        if not path.is_relative_to(ROOT) or sha256(path) != expected:
            raise ValueError(f"Stale AArch64 input: {name}")
    artifacts = {name: sha256(build / name) for name in ("kernel.elf", "BOOTAA64.EFI", ESP_NAME)}
    for name, digest in artifacts.items():
        if digest != manifest["artifacts"][name]["sha256"]:
            raise ValueError(f"Build manifest hash mismatch for {name}")

    esp = build / ESP_NAME
    command = qemu_command(esp)
    firmware = Path(command[command.index("-bios") + 1])
    version = subprocess.check_output([command[0], "--version"], text=True, timeout=10).splitlines()[0]
    report.update(build_id=build_id, artifacts=artifacts, manifest_sha256=sha256(build / "manifest.json"),
                  machine=command[command.index("-machine") + 1], cpu=command[command.index("-cpu") + 1],
                  memory=command[command.index("-m") + 1], cpus=int(command[command.index("-smp") + 1]),
                  qemu_version=version, qemu_sha256=sha256(Path(command[0])),
                  firmware=firmware.name, firmware_sha256=sha256(firmware), cases={})

    def boot(name: str, image: Path, expected: list[str], forbidden: list[bytes]) -> None:
        serial = build / f"{name}_serial.log"
        stderr = build / f"{name}_qemu.log"
        markers = ["[uefi] XOS UEFI loader starting", *expected]
        case = {"status": "failed", "esp_sha256": sha256(image), "expected": markers,
                "serial": serial.name, "stderr": stderr.name}
        report["cases"][name] = case
        try:
            capture(qemu_command(image), markers, serial, stderr, timeout, forbidden)
        finally:
            case["serial_sha256"] = sha256(serial)
            case["stderr_sha256"] = sha256(stderr)
        case["status"] = "passed"
        print(f"[aarch64] {name}: PASS ({serial.name})", flush=True)

    with tempfile.TemporaryDirectory(prefix="arm_esp_", dir=build) as scratch:
        variant = Path(scratch) / ESP_NAME
        kernel = bytearray((build / "kernel.elf").read_bytes())
        if kernel[:6] != b"\x7fELF\x02\x01" or struct.unpack_from("<H", kernel, 18)[0] != 183:
            raise ValueError("Expected an ELF64 little-endian AArch64 kernel")
        files = {("EFI", "BOOT", "BOOTAA64.EFI"): (build / "BOOTAA64.EFI").read_bytes(),
                 ("KERNEL.ELF",): kernel}
        # Check the exact two inputs embedded in the ESP before changing only e_machine.
        build_fat32_esp_image(variant, files)
        if sha256(variant) != artifacts[ESP_NAME]:
            raise ValueError("ESP does not match BOOTAA64.EFI and kernel.elf")
        handoff = [
            "[uefi] exiting boot services",
            f"[boot] event=kernel_enter arch=aarch64 build={build_id}",
        ]
        boot("a1", esp, [
            *handoff,
            "[boot] event=boot_info_valid memory_map=complete",
            "[boot] event=runtime_checked bss=zero data=valid",
            "[arm] el=1 mmu=on wx=verified",
            "identity=off",
            "probe=ro_write origin=4 esr=0x000000009600004f far=0xffff",
            "probe=nx_fetch origin=4 esr=0x000000008600000f far=0xffff",
            "probe=stack_guard origin=4 esr=0x0000000096000047 far=0xffff",
            "[mem] event=initialized pages=",
            "[cow1-probe] page_tables=pass",
            "[vm] event=self_check result=pass",
            "[boot] result=ready stage=A1",
        ], [b"BOOT_ERROR:", b"[boot] result=failed"])
        struct.pack_into("<H", kernel, 18, 62)
        build_fat32_esp_image(variant, files)
        boot("wrong_machine", variant, ["BOOT_ERROR: uefi_kernel_elf"],
             [b"[boot]", b"[uefi] exiting boot services"])

        # Restore e_machine and change only the initialized data_probe in .data.
        # This image must pass firmware admission but stop inside shared kernel_main.
        struct.pack_into("<H", kernel, 18, 183)
        _, _, sections = parse_elf64(kernel)
        data = next(section for section in sections if section["name"] == ".data")
        start, end = data["offset"], data["offset"] + data["size"]
        probe = struct.pack("<Q", 0x584f535f44415441)
        if kernel.count(probe, start, end) != 1:
            raise ValueError("Expected a unique initialized kernel probe")
        kernel[kernel.index(probe, start, end)] ^= 1
        build_fat32_esp_image(variant, files)
        boot("corrupt_data", variant, [*handoff, "[boot] result=failed reason=data_corrupt"],
             [b"BOOT_ERROR:", b"[boot] result=ready", b"[boot] event=runtime_checked"])
    report["status"] = "passed"


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=DEFAULT_BUILD)
    parser.add_argument("--timeout", type=float, default=30, help="seconds per guest")
    args = parser.parse_args()
    if not args.build_dir.is_dir() or not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("expected an existing AArch64 build directory and a positive finite timeout")
    report = {"status": "failed"}
    try:
        run(args.build_dir, args.timeout, report)
    except Exception as error:
        report["error"] = str(error)
        raise
    finally:
        (args.build_dir / "boot_smoke.json").write_text(
            json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
