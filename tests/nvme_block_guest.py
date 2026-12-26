# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""One actual Q35 NVMe/VT-d boot through Files, real flush and exact readback."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tests"), str(ROOT / "scripts")]
from boot_smoke import Guest
from foundation_boot_guest import write_evidence
from foundation_memory_guest import command_recipe, no_guest_faults, verify_system
from make_work_disk import make_image
from process_smoke import command
from task_smoke import send_bytes
from virtio_block_guest import build_probe, sha
from work_disk import transfer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    system, output = args.system.resolve(), args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    if any(output.iterdir()):
        raise ValueError("use a fresh NVMe guest evidence directory")
    report = {"status": "failed", "checks": [],
              "scope": "one Q35 TCG CPU; NVMe namespace 1, 512-byte FAT; Intel VT-d",
              "not_run": ["physical_hardware", "power_loss", "4Kn_FAT", "SMP",
                          "guest_fault_injection", "guest_reopen_after_failure", "hotplug"]}
    bindings = {}
    guest = None

    def mark(name):
        report["checks"].append(name)
        print("PASS " + name, flush=True)

    try:
        binding = verify_system(system)
        bindings["system"] = binding
        manifest = json.loads((system / "manifest.json").read_text())
        storage = manifest["storage_backend"]
        if (storage.get("backend") != "nvme_pcie_nvm" or storage.get("pci_instance") != 49 or
                storage.get("namespace_id") != 1 or storage.get("dma_remapping") != "intel_vtd_required"):
            raise ValueError("system must seal NVMe 00:06.0 namespace 1 with required VT-d")
        report.update(build_id=manifest["build_id"], storage_backend=storage)
        image, probe = system / "xos-install.iso", output / "block_backend_guest.elf"
        bindings["fixture"] = {"path": "tests/fixtures/ipc_device/block_backend_guest.cpp",
                               "sha256": sha(ROOT / "tests/fixtures/ipc_device/block_backend_guest.cpp")}
        bindings["runner"] = {"path": "tests/nvme_block_guest.py", "sha256": sha(Path(__file__))}
        build_probe(system / "sdk", probe)
        with tempfile.TemporaryDirectory(prefix="xos_nvme_guest_") as temporary:
            disk = Path(temporary) / "work.img"
            disk.write_bytes(make_image())
            transfer(disk, "import", "/blkprobe.elf", probe)
            guest = Guest(image, "nvme_vtd", work_disk=disk, iso=True, log_dir=output,
                          qmp_enabled=False, work_disk_backend="nvme", dma_remapping=True)
            executable = Path(guest.command[0]).resolve()
            bindings["qemu"] = {"executable_sha256": sha(executable)}
            report["qemu_version"] = subprocess.check_output(
                [str(executable), "--version"], text=True, timeout=10).splitlines()[0]
            report["qemu_command_recipe"] = command_recipe(guest.command, system, disk, guest)
            ready = b"[dma] isolation=vtd active=1 default=deny root_bus=0 allocator_started=0"
            if guest.expect_any((ready, b"[boot] result=failed", b"BOOT_ERROR:"), timeout=60) != ready:
                raise AssertionError("firmware or required DMA isolation rejected this profile")
            guest.expect(b"xos64> ", timeout=60)
            mark("pre_allocator_vtd_default_deny_enabled")
            send_bytes(guest, b"run\r")
            guest.expect_supervisor(trace=True, timeout=60)
            command(guest, "demo quiet", b"demo tasks")
            for phase, marker in (("write", b"BLOCK_BACKEND_WRITE_PASS"),
                                  ("verify", b"BLOCK_BACKEND_REBOOT_READ_PASS")):
                # The shared fixture's verify marker is historical. This runner
                # verifies in the same boot and makes no cold-boot claim.
                result = command(guest, f"exec-file /blkprobe.elf {phase}",
                                 b"kind=exited code=0", timeout=90)
                if marker not in result or b"BLOCK_BACKEND_AUTHORITY_PASS" not in result:
                    raise AssertionError(f"missing guest proof for {phase}: {result[-1000:]!r}")
                mark(f"{phase}_files_8193_bytes_and_ordinary_process_denied")
            command(guest, "sync", b"[files] sync=ok", timeout=30)
            command(guest, "files-recover", b"[files-recover] result=-5", timeout=30)
            mark("healthy_recovery_refused_busy_without_forced_cache_discard")
            snapshot = command(guest, "files-resources", b"kernel_dma_reclamation=unobserved", timeout=30)
            flush = re.search(rb"\[storage-flush\] submitted=(\d+) succeeded=(\d+)", snapshot)
            reset = re.search(rb"\[storage-reset\] attempts=(\d+) confirmed=(\d+)", snapshot)
            if (b"[storage] backend=nvme" not in snapshot or b"ready=1 failed=0" not in snapshot or
                    not flush or not reset or int(flush[1]) == 0 or flush[1] != flush[2] or int(reset[2]) == 0):
                raise AssertionError(f"missing actual NVMe flush/reset observation: {snapshot!r}")
            report["flush_completed"] = int(flush[2])
            report["reset_confirmed"] = int(reset[2])
            mark("nvme_production_counters_observe_real_flush_and_initial_reset")
            no_guest_faults(bytes(guest.output))
            guest.close()
            (output / "nvme_vtd.serial.log").write_bytes(guest.output)
            guest = None
            exported = output / "payload_readback.bin"
            transfer(disk, "export", "/blkproof.bin", exported)
            expected = bytes((i * 29 + i // 509 + 7) & 255 for i in range(8193))
            if exported.read_bytes() != expected:
                raise AssertionError("offline host readback differs from the Files payload")
            mark("offline_host_readback_exact_8193_bytes")
            if verify_system(system) != binding:
                raise ValueError("source or system changed during the guest run")
            report["status"] = "passed"
    except (Exception, KeyboardInterrupt) as error:
        report["error"] = str(error)
        raise
    finally:
        try:
            if guest:
                guest.close()
                (output / "failed.serial.log").write_bytes(guest.output)
        finally:
            write_evidence(output, report, bindings)
    print("NVME_VTD_GUEST_PASS", flush=True)


if __name__ == "__main__":
    main()
