# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Real QEMU Files persistence over the explicitly selected block backend.

Virtio profiles attach no ATA work disk. Each case writes and syncs an 8193-byte
payload through the actual Files service, terminates QEMU, boots a new process
against the same disposable disk, then verifies every byte from guest and host.
The fixture also proves ordinary processes cannot use bootstrap_claim.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tests"), str(ROOT / "scripts")]
from boot_smoke import Guest
from make_work_disk import make_image
from process_smoke import command
from task_smoke import send_bytes
from work_disk import transfer
from foundation_memory_guest import command_recipe, verify_system, no_guest_faults
from foundation_boot_guest import write_evidence


def sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def build_probe(sdk, output):
    compiler = shutil.which("x86_64-elf-g++")
    if not compiler:
        raise RuntimeError("x86_64-elf-g++ is required to build the real guest fixture")
    libgcc = subprocess.check_output([compiler, "-print-libgcc-file-name"], text=True).strip()
    subprocess.run([compiler, "-std=c++17", "-O2", "-mno-red-zone", "-mgeneral-regs-only",
                    "-fno-pie", "-fno-pic", "-fno-stack-protector", "-fno-exceptions", "-fno-rtti",
                    "-fno-threadsafe-statics", "-fno-use-cxa-atexit", "-nostdinc++",
                    "-I", str(sdk / "include"), "-nostdlib", "-static", "-no-pie",
                    "-Wl,--build-id=none,-z,noexecstack,-z,max-page-size=4096",
                    "-T", str(sdk / "user.ld"), str(sdk / "crt0.o"),
                    str(ROOT / "tests/fixtures/ipc_device/block_backend_guest.cpp"),
                    "-Wl,--start-group", str(sdk / "lib/libxos.a"), libgcc, "-Wl,--end-group",
                    "-o", str(output)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True)
    parser.add_argument("--backend", choices=("ata", "virtio", "virtio-transitional"), default="virtio")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--partitioned", action="store_true",
                        help="exercise FatFs first-MBR-partition discovery on the raw backend")
    args = parser.parse_args()
    system = args.system.resolve()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    if any(output.iterdir()):
        raise ValueError('use a fresh block acceptance output directory')
    report = {"status": "failed", "backend": args.backend, "partitioned": args.partitioned, "checks": [],
              "not_run": ["physical_cloud_host", "nvme", "legacy_virtio_io_port_transport",
                          "power_loss_atomicity", "untrusted_dma_isolation", "hotplug", "smp"]}
    guest = None
    bindings = {}
    try:
        binding = verify_system(system)
        bindings['system'] = binding
        manifest = json.loads((system / "manifest.json").read_text())
        storage = manifest["storage_backend"]
        expected = "ata_primary_master" if args.backend == "ata" else "virtio_blk_modern"
        if storage["backend"] != expected or (args.backend != "ata" and storage["pci_instance"] != 49):
            raise ValueError("system manifest does not match the selected QEMU storage profile")
        image = system / "xos-install.iso"
        probe = output / "block_backend_guest.elf"
        bindings['fixture'] = {'path': 'tests/fixtures/ipc_device/block_backend_guest.cpp',
                               'sha256': sha(ROOT / 'tests/fixtures/ipc_device/block_backend_guest.cpp')}
        bindings['runner'] = {'path': 'tests/virtio_block_guest.py', 'sha256': sha(Path(__file__))}
        build_probe(system / "sdk", probe)
        report.update(build_id=manifest["build_id"], system_image=image.name, probe_file=probe.name,
                      storage_backend=storage,
                      source_and_artifact_binding_before="passed")
        with tempfile.TemporaryDirectory(prefix="xos_block_guest_") as temporary:
            folder = Path(temporary)
            disk = folder / "work.img"
            if args.partitioned:
                # The backend still sees raw whole-device LBAs. FatFs alone
                # adds the partition offset, preventing a double translation.
                offset = 2048
                volume = make_image()
                struct.pack_into('<I', volume, 28, offset)
                mbr = bytearray(offset * 512)
                struct.pack_into('<B3sB3sII', mbr, 446, 0x80, b'\xfe\xff\xff',
                                 0x06, b'\xfe\xff\xff', offset, len(volume) // 512)
                mbr[510:512] = b'\x55\xaa'
                disk.write_bytes(mbr + volume)
            else:
                disk.write_bytes(make_image())
            transfer(disk, "import", "/blkprobe.elf", probe)
            phases = ("write", "verify") if args.backend == 'ata' else ("write", "verify", "readonly")
            for phase in phases:
                before_readonly = sha(disk) if phase == 'readonly' else None
                guest = Guest(image, phase, work_disk=disk, iso=True, log_dir=output,
                              work_disk_backend=args.backend, work_disk_read_only=phase == 'readonly')
                executable = Path(guest.command[0]).resolve()
                bindings.setdefault('qemu', {})[phase] = {'executable_sha256': sha(executable)}
                report.setdefault('qemu_versions', {})[phase] = subprocess.check_output(
                    [str(executable), '--version'], text=True, timeout=10).splitlines()[0]
                report.setdefault('qemu_command_recipes', []).append(
                    command_recipe(guest.command, system, disk, guest))
                guest.expect(b"xos64> ", timeout=60)
                send_bytes(guest, b"run\r")
                guest.expect_supervisor(trace=True, timeout=60)
                command(guest, "demo keep", b"demo: keep")
                for pid in (1, 3, 4):
                    command(guest, f"kill {pid}", b"kill: accepted")
                result = command(guest, f"exec-file /blkprobe.elf {phase}", b"kind=exited code=0", timeout=90)
                marker = (b"BLOCK_BACKEND_WRITE_PASS" if phase == "write" else
                          b"BLOCK_BACKEND_READONLY_PASS unchanged_bytes real_flush" if phase == 'readonly' else
                          b"BLOCK_BACKEND_REBOOT_READ_PASS")
                if marker not in result or b"BLOCK_BACKEND_AUTHORITY_PASS" not in result:
                    raise AssertionError(f"missing guest proof for {phase}: {result[-1000:]!r}")
                no_guest_faults(bytes(guest.output))
                report["checks"].append(f"{phase}_files_bytes_and_ordinary_process_denied")
                guest.close()
                (output / f"{phase}.serial.log").write_bytes(guest.output)
                guest = None
                if before_readonly is not None:
                    if sha(disk) != before_readonly:
                        raise ValueError('read-only guest changed disk bytes')
                    report['checks'].append('readonly_whole_disk_hash_unchanged')
            exported = output / "payload_readback.bin"
            transfer(disk, "export", "/blkproof.bin", exported)
            expected_payload = bytes((index * 29 + index // 509 + 7) & 255 for index in range(8193))
            if exported.read_bytes() != expected_payload:
                raise AssertionError("host readback disagrees with the cold-boot guest readback")
            report["checks"].append("offline_host_readback_exact_8193_bytes")
            report['payload_readback_file'] = exported.name
            report['verified_payload_bytes'] = len(expected_payload)
            if verify_system(system) != binding:
                raise ValueError('source or system changed during block acceptance')
            report["source_and_artifact_binding_after"] = "passed"
            report["status"] = "passed"
    except (Exception, KeyboardInterrupt) as error:
        report['error'] = str(error)
        raise
    finally:
        try:
            if guest:
                guest.close()
                (output / "failed.serial.log").write_bytes(guest.output)
        except Exception as error:
            report['status'] = 'failed'
            report['close_error'] = str(error)
            raise
        finally:
            write_evidence(output, report, bindings)
    print(json.dumps({"status": report["status"], "backend": args.backend}))


if __name__ == "__main__":
    main()
