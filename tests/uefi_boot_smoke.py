# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Verify x86-64 UEFI (OVMF) boot of the identical KERNEL.ELF binary."""

import hashlib
import os
from pathlib import Path
import select
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import run_qemu  # noqa: E402


def run_uefi_session(esp_image: Path, work_disk: Path, commands: list[tuple[bytes, bytes]],
                     *, cpus: int = 1, timeout: float = 25.0) -> str:
    cmd = run_qemu.qemu_command(
        esp_image,
        uefi=True,
        work_disk=work_disk,
        work_disk_read_only=False,
        cpus=cpus,
    )
    proc = subprocess.Popen(
        cmd,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    output = bytearray()
    try:
        deadline = time.monotonic() + timeout
        step = 0
        while time.monotonic() < deadline:
            ready, _, _ = select.select([proc.stdout], [], [], 0.2)
            if ready:
                chunk = os.read(proc.stdout.fileno(), 4096)
                if not chunk:
                    break
                output.extend(chunk)
            if step < len(commands):
                expect, send = commands[step]
                if expect in output:
                    if send:
                        proc.stdin.write(send)
                        proc.stdin.flush()
                    step += 1
            else:
                # All steps satisfied
                break
        if step < len(commands):
            raise AssertionError(
                f"Timed out waiting for {commands[step][0]!r}\n"
                f"--- serial ---\n{output.decode('utf-8', errors='replace')}"
            )
    finally:
        proc.kill()
        proc.wait(timeout=5)
    return output.decode("utf-8", errors="replace")


def check_host_memory_map_normalizer(tmp: Path) -> None:
    """Compile and run a host C++ unit test for src/boot/uefi/memory_map.hpp."""
    clang = shutil.which("/opt/homebrew/opt/llvm/bin/clang++") or shutil.which("clang++") or shutil.which("g++")
    assert clang, "host C++ compiler required for UEFI memory-map unit test"
    src = tmp / "test_uefi_map.cpp"
    exe = tmp / "test_uefi_map"
    src.write_text(
        r"""
#include <cassert>
#include <cstring>
#include <vector>
#include "memory_map.hpp"

int main() {
    using namespace xos;
    using namespace xos::uefi;

    // 1. Coalesce 80 adjacent conventional/boot-services/loader-data descriptors into 1 usable region.
    std::vector<efi_memory_descriptor> raw;
    for (u64 i = 0; i < 80; ++i) {
        efi_memory_descriptor d{};
        d.type = (i % 3 == 0) ? efi_conventional_memory
               : (i % 3 == 1) ? efi_boot_services_data
                              : efi_loader_data;
        d.physical_start = 0x100000ull + i * 4096ull;
        d.number_of_pages = 1;
        raw.push_back(d);
    }
    // Add an overlapping reserved region in the middle to verify conservative precedence.
    efi_memory_descriptor res{};
    res.type = efi_runtime_services_data;
    res.physical_start = 0x110000ull;
    res.number_of_pages = 4;
    raw.push_back(res);

    memory_region out[max_memory_regions]{};
    u32 count = 0;
    assert(normalize_memory_map(reinterpret_cast<const u8*>(raw.data()),
                                raw.size() * sizeof(efi_memory_descriptor),
                                sizeof(efi_memory_descriptor), out, &count));
    assert(count == 3);
    assert(out[0].base == 0x100000ull && out[0].length == 0x10000ull && out[0].kind == memory_kind::usable);
    assert(out[1].base == 0x110000ull && out[1].length == 0x4000ull && out[1].kind == memory_kind::reserved);
    assert(out[2].base == 0x114000ull && out[2].length == 80 * 4096ull - 0x14000ull && out[2].kind == memory_kind::usable);

    // 2. Reject overflow descriptor.
    efi_memory_descriptor bad{};
    bad.type = efi_conventional_memory;
    bad.physical_start = ~u64{0} - 4095ull;
    bad.number_of_pages = 2;
    assert(!normalize_memory_map(reinterpret_cast<const u8*>(&bad), sizeof(bad),
                                 sizeof(bad), out, &count));
    // A partial or unaligned descriptor must never produce a "complete" handoff.
    const auto* bytes = reinterpret_cast<const u8*>(raw.data());
    const auto stride = sizeof(efi_memory_descriptor);
    assert(!normalize_memory_map(bytes, stride + 1, stride, out, &count));
    assert(!normalize_memory_map(bytes + 1, stride, stride, out, &count));
    assert(!normalize_memory_map(bytes, stride + 1, stride + 1, out, &count));
    raw[0].physical_start++;
    assert(!normalize_memory_map(bytes, stride, stride, out, &count));
    raw[0].physical_start--;
    raw[0].number_of_pages = 0;
    assert(!normalize_memory_map(bytes, stride * 2, stride, out, &count));
    return 0;
}
""",
        encoding="utf-8",
    )
    subprocess.run(
        [
            clang, "-std=c++20", "-Wall", "-Wextra", "-Werror",
            "-I", str(ROOT / "src/kernel/include"),
            "-I", str(ROOT / "src/shared/include"),
            "-I", str(ROOT / "src/boot/uefi"),
            str(src), "-o", str(exe),
        ],
        check=True,
    )
    subprocess.run([str(exe)], check=True)
    print("[uefi_smoke] host memory-map normalizer: PASS")


def main():
    kernel = ROOT / "build/kernel.elf"
    esp = ROOT / "build/xos-uefi-esp.img"
    work_disk_src = ROOT / "work_disk.img"
    assert kernel.is_file(), "build/kernel.elf missing; run 'make build' first"
    assert work_disk_src.is_file(), "work_disk.img missing; run 'make disk' first"

    # Rebuild UEFI artifacts so BOOTX64.EFI and ESP match current tree.
    subprocess.run([sys.executable, str(ROOT / "scripts/build_uefi.py")], check=True)
    assert esp.is_file(), "build/xos-uefi-esp.img missing"

    kernel_sha = hashlib.sha256(kernel.read_bytes()).hexdigest()
    print(f"[uefi_smoke] kernel.elf sha256={kernel_sha}")

    with tempfile.TemporaryDirectory(prefix="xos_uefi_smoke_") as tmpdir:
        tmp = Path(tmpdir)
        check_host_memory_map_normalizer(tmp)

        work_copy = tmp / "work_disk.img"
        shutil.copyfile(work_disk_src, work_copy)

        # 1. Single-CPU OVMF boot -> kernel console -> run -> xsh> ps & ls
        log_1cpu = run_uefi_session(
            esp,
            work_copy,
            [
                (b"xos64> ", b"run\n"),
                (b"xsh> ", b"ps\n"),
                (b"supervisor", b"ls\n"),
                (b"xsh> ", b""),
            ],
            cpus=1,
            timeout=25.0,
        )
        for marker in (
            "[uefi] XOS UEFI loader starting",
            "[uefi] exiting boot services",
            "[boot] event=kernel_enter arch=x86_64",
            "[boot] event=boot_info_valid memory_map=complete",
            "[boot] event=runtime_checked bss=zero data=valid",
            "[display] state=ready width=800 height=600 stride=3200",
            "[vm] event=self_check result=pass",
            "[block] event=ready device=ata",
            "[boot] result=ready stage=E04",
            "xsh> ",
        ):
            assert marker in log_1cpu, f"Missing marker {marker!r} in 1-CPU UEFI log:\n{log_1cpu}"
        print("[uefi_smoke] OVMF 1-CPU boot + GOP + ATA + xsh (ps/ls): PASS")

        # 2. 4-CPU OVMF SMP boot (verifies UEFI ACPI MADT topology parsing)
        log_4cpu = run_uefi_session(
            esp,
            work_copy,
            [
                (b"xos64> ", b"run\n"),
                (b"xsh> ", b"ps\n"),
                (b"supervisor", b""),
            ],
            cpus=4,
            timeout=30.0,
        )
        assert "[boot] event=boot_info_valid memory_map=complete" in log_4cpu
        assert "[boot] result=ready stage=E04" in log_4cpu
        assert "xsh> " in log_4cpu
        print("[uefi_smoke] OVMF 4-CPU SMP boot + ACPI MADT + xsh: PASS")

        # 3. Optional payload (\DASH.ELF) boot under OVMF if build/dash.elf exists
        dash_elf = ROOT / "build/dash.elf"
        if dash_elf.is_file():
            esp_dash = tmp / "xos-uefi-dash-esp.img"
            subprocess.run(
                [
                    sys.executable, str(ROOT / "scripts/build_uefi.py"),
                    "--dash", str(dash_elf),
                    "--output", str(esp_dash),
                ],
                check=True,
            )
            log_dash = run_uefi_session(
                esp_dash,
                work_copy,
                [(b"xos64> ", b"")],
                cpus=1,
                timeout=25.0,
            )
            expected_payload = f"[boot] payload_bytes={dash_elf.stat().st_size}"
            assert expected_payload in log_dash, f"Missing {expected_payload!r} in payload log:\n{log_dash}"
            print(f"[uefi_smoke] OVMF DASH.ELF payload ({dash_elf.stat().st_size} bytes): PASS")

    print("[uefi_smoke] ALL CHECKS PASSED")


if __name__ == "__main__":
    main()
