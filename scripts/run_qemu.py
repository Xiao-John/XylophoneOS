# SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
# Historical MIT base and pre-migration Apache-2.0 grants are retained.
"""Run XOS on the one supported virtual machine configuration."""

import argparse
import json
import os
from pathlib import Path
import shutil
import select
import stat
import subprocess
import time

from release_launcher import image_backend

ROOT = Path(__file__).resolve().parents[1]
MACHINE = "pc-i440fx-10.0"


class QmpPipe:
    """Private local FIFOs for runners without Unix-domain sockets."""
    def __init__(self, prefix, *, create=True):
        prefix = str(prefix)
        self.read_fd = self.write_fd = None
        self.buffer = bytearray()
        try:
            if create:
                for suffix in ('.in', '.out'):
                    os.mkfifo(prefix + suffix, 0o600)
            # RDWR keeps the private endpoints open while QEMU starts. All
            # protocol I/O remains bounded even when it exits before greeting.
            self.read_fd = os.open(prefix + '.out', os.O_RDWR | os.O_NONBLOCK | os.O_NOFOLLOW)
            self.write_fd = os.open(prefix + '.in', os.O_RDWR | os.O_NONBLOCK | os.O_NOFOLLOW)
            if any(not stat.S_ISFIFO(os.fstat(fd).st_mode) for fd in (self.read_fd, self.write_fd)):
                raise ValueError('QMP pipe endpoints must be FIFOs')
        except BaseException:
            self.close()
            raise

    def readline(self, *, deadline=None):
        if deadline is None:
            deadline = time.monotonic() + 5
        while b'\n' not in self.buffer:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([self.read_fd], [], [], remaining)[0]:
                raise TimeoutError('QMP pipe response timed out')
            data = os.read(self.read_fd, 4096)
            if not data:
                raise EOFError('QMP pipe closed')
            self.buffer.extend(data)
            if len(self.buffer) > 65536:
                raise ValueError('QMP pipe response exceeds 64 KiB')
        end = self.buffer.index(b'\n') + 1
        value = bytes(self.buffer[:end])
        del self.buffer[:end]
        return value

    def write(self, data, *, deadline=None):
        if deadline is None:
            deadline = time.monotonic() + 5
        offset = 0
        while offset < len(data):
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([], [self.write_fd], [], remaining)[1]:
                raise TimeoutError('QMP pipe request timed out')
            try:
                offset += os.write(self.write_fd, data[offset:])
            except BlockingIOError:
                continue
        return offset

    def close(self):
        for name in ('read_fd', 'write_fd'):
            fd = getattr(self, name)
            if fd is not None:
                os.close(fd)
                setattr(self, name, None)


def pipe_qmp_command(prefix, execute, arguments=None, *, timeout=8):
    """One bounded command on a private, shared Pumpkin monitor connection.

    A pipe has one greeting for its lifetime. Observers and the operator's final
    quit therefore share negotiation state and serialize complete exchanges.
    The creator keeps a QmpPipe open until QEMU exits; each caller only attaches.
    Guest's single-owner QMP connection continues to negotiate itself.
    """
    import fcntl

    prefix = str(prefix)
    deadline = time.monotonic() + timeout
    marker = b'xos-qmp-pipe-v1\n'
    lock = os.open(prefix + '.lock', os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW, 0o600)
    with os.fdopen(lock, 'r+b', buffering=0):
        if not stat.S_ISREG(os.fstat(lock).st_mode):
            raise ValueError('QMP pipe lock must be a regular file')
        while True:
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except BlockingIOError:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise TimeoutError('QMP pipe monitor is busy')
                time.sleep(min(remaining, 0.01))
        pipe = QmpPipe(prefix, create=False)
        try:
            identity = f'{os.getpid()}-{time.monotonic_ns()}'

            def request(name, identifier, parameters=None):
                packet = {'execute': name, 'id': identifier}
                if parameters is not None:
                    packet['arguments'] = parameters
                pipe.write(json.dumps(packet).encode() + b'\n', deadline=deadline)
                for _ in range(16):
                    response = json.loads(pipe.readline(deadline=deadline))
                    if not isinstance(response, dict):
                        raise ValueError('Invalid QMP pipe response')
                    if response.get('id') != identifier:
                        continue
                    if 'error' in response:
                        raise AssertionError(response)
                    if 'return' in response:
                        return response['return']
                raise ValueError('QMP pipe response bound exceeded')

            try:
                negotiated = os.open(prefix + '.negotiated', os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW)
            except FileNotFoundError:
                greeting = json.loads(pipe.readline(deadline=deadline))
                if not isinstance(greeting, dict) or 'QMP' not in greeting:
                    raise ValueError('Invalid QMP pipe greeting')
                request('qmp_capabilities', identity + '-capabilities')
                negotiated = os.open(prefix + '.negotiated',
                                     os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
                with os.fdopen(negotiated, 'wb') as output:
                    output.write(marker)
            else:
                with os.fdopen(negotiated, 'rb') as state:
                    if not stat.S_ISREG(os.fstat(negotiated).st_mode):
                        raise ValueError('QMP pipe negotiation state must be a regular file')
                    if state.read(len(marker) + 1) != marker:
                        raise ValueError('Invalid QMP pipe negotiation state')
            return request(execute, identity, arguments)
        finally:
            pipe.close()


def find_ovmf_code():
    env = os.environ.get("XOS_OVMF_CODE")
    if env and Path(env).is_file():
        return env
    for candidate in (
        "/opt/homebrew/share/qemu/edk2-x86_64-code.fd",
        "/usr/local/share/qemu/edk2-x86_64-code.fd",
        "/usr/share/OVMF/OVMF_CODE.fd",
        "/usr/share/edk2/ovmf/OVMF_CODE.fd",
        "/usr/share/qemu/edk2-x86_64-code.fd",
    ):
        if Path(candidate).is_file():
            return candidate
    raise SystemExit("OVMF firmware not found; set XOS_OVMF_CODE=/path/to/edk2-x86_64-code.fd")


def pc_driver_instances(work_disk_backend):
    # i440fx routes slots 5 and 6 to the same IRQ. The NIC requires exclusive
    # delivery, whereas the sound driver polls and can share the disk's line.
    return (57, 41) if work_disk_backend in ("virtio", "virtio-transitional") else (41, 57)


def qemu_command(image, *, vga=False, display=None, qmp=None, qmp_transport="unix", debug_port=None,
                 cpu="qemu64,+rdrand", work_disk=None, iso=False, uefi=False, network=False, network_capture=None,
                 network_peer_port=None, network_device_id=None, qtest_pipe=None,
                 work_disk_backend=None, work_disk_read_only=False, work_disk_logical_bytes=512,
                 disk_boot=False, boot_disk_backend="ata", cpus=1, pcm_capture=None, dma_remapping=False):
    if work_disk_backend is None:
        work_disk_backend = image_backend(image) if work_disk is not None else "ata"
    if work_disk_backend not in ("ata", "virtio", "virtio-transitional", "nvme"):
        raise ValueError("unknown work-disk backend")
    if (isinstance(work_disk_logical_bytes, bool) or not isinstance(work_disk_logical_bytes, int) or
            work_disk_logical_bytes not in (512, 4096) or
            (work_disk_logical_bytes != 512 and (work_disk_backend != "nvme" or work_disk is None))):
        raise ValueError("4096-byte logical blocks require an explicit NVMe work disk")
    if isinstance(cpus, bool) or cpus not in (1, 2, 4):
        raise ValueError("CPU count must be 1, 2, or 4")
    if not isinstance(dma_remapping, bool) or (dma_remapping and work_disk_backend != "nvme"):
        raise ValueError("the isolated NVMe profile requires the NVMe work backend")
    if not isinstance(work_disk_read_only, bool):
        raise ValueError("work_disk_read_only must be a boolean")
    if not isinstance(uefi, bool) or (uefi and (disk_boot or iso)):
        raise ValueError("UEFI ESP boot is a distinct profile from BIOS disk/optical boot")
    if not isinstance(disk_boot, bool) or (disk_boot and iso):
        raise ValueError("disk boot and optical boot are distinct profiles")
    if boot_disk_backend not in ("ata", "virtio", "virtio-transitional"):
        raise ValueError("unknown boot-disk backend")
    if disk_boot and work_disk is not None and Path(image).resolve() == Path(work_disk).resolve():
        raise ValueError("the boot disk must not be attached twice")
    if network_capture is not None and not network:
        raise ValueError("network_capture requires the explicit network profile")
    if network_peer_port is not None and (not network or isinstance(network_peer_port, bool) or
                                         not isinstance(network_peer_port, int) or not 0 < network_peer_port < 65536):
        raise ValueError("network_peer_port requires the network profile and a valid loopback TCP port")
    if network_device_id is not None and (not network or not isinstance(network_device_id, str) or
            not network_device_id or len(network_device_id) > 32 or
            any(character not in 'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_' for character in network_device_id)):
        raise ValueError("network_device_id requires the network profile and a bounded QEMU identifier")
    configured_qemu = os.environ.get("QEMU", "qemu-system-x86_64")
    qemu = shutil.which(configured_qemu)
    if not qemu and "QEMU" not in os.environ and os.name == "nt":
        installed = Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "qemu" / "qemu-system-x86_64.exe"
        if installed.is_file():
            qemu = str(installed)
    if not qemu:
        raise SystemExit("QEMU not found; install it or set QEMU=/path/to/qemu-system-x86_64")
    command = [
        qemu, "-machine", "pc-q35-10.0" if work_disk_backend == "nvme" else MACHINE, "-accel", "tcg", "-cpu", cpu,
        "-m", "512M", "-smp", str(cpus), "-nic", "none", "-vga", "std",
        "-rtc", "base=utc,clock=host",
    ]
    if uefi:
        ovmf = find_ovmf_code().replace(",", ",,")
        esp_path = str(image).replace(",", ",,")
        command += [
            "-drive", f"if=pflash,format=raw,readonly=on,file={ovmf}",
            "-drive", f"file={esp_path},format=raw,if=none,id=xosesp,snapshot=on",
            "-device", "ide-hd,drive=xosesp,bus=ide.0,unit=1,bootindex=1",
            "-no-reboot",
        ]
    elif disk_boot:
        boot_path = str(image).replace(",", ",,")
        command += ["-drive", f"file={boot_path},format=raw,if=none,id=xosboot,cache=writeback"]
        if boot_disk_backend == "ata":
            unit = 1 if work_disk is not None and work_disk_backend == "ata" else 0
            command += ["-device", f"ide-hd,drive=xosboot,bus=ide.0,unit={unit},bootindex=1"]
        else:
            if work_disk is not None and work_disk_backend != "ata":
                raise ValueError("two sealed Virtio work disks require distinct explicit instance assignments")
            legacy = "on" if boot_disk_backend == "virtio" else "off"
            command += ["-device", f"virtio-blk-pci,drive=xosboot,disable-legacy={legacy},disable-modern=off,addr=06.0,bootindex=1"]
        command += ["-boot", "order=c,strict=on", "-no-reboot"]
    elif iso:
        if work_disk_backend == "nvme":
            # The existing BIOS ISO loader uses secondary-master ATAPI PIO.
            # Q35's built-in SATA controller is AHCI, so expose that actual
            # legacy boot interface separately from the NVMe work device.
            optical_path = str(image).replace(",", ",,")
            # Preserve the sound profile's sealed PCI slot when both are used.
            optical_slot = "08.0" if pcm_capture is not None else "07.0"
            command += ["-device", f"piix3-ide,id=xosbootide,addr={optical_slot}",
                        "-drive", f"file={optical_path},format=raw,if=none,id=xosbootcd,media=cdrom,readonly=on",
                        "-device", "ide-cd,drive=xosbootcd,bus=xosbootide.1,unit=0,bootindex=1"]
        else:
            command += ["-cdrom", str(image)]
        command += ["-boot", "order=d,strict=on", "-no-reboot"]
    else:
        command += ["-drive", f"file={image},format=raw,if=floppy,index=0,readonly=on",
                    "-boot", "order=a,strict=on", "-no-reboot"]
    command += [
        "-monitor", "none", "-serial", "stdio",
        "-display", display or ("sdl" if vga else "none"),
    ]
    if work_disk is not None:
        disk_path = str(work_disk).replace(",", ",,")
        read_only = ",readonly=on" if work_disk_read_only else ""
        if work_disk_backend == "ata":
            command += ["-drive", f"file={disk_path},format=raw,if=ide,index=0,media=disk,cache=writeback{read_only}"]
        elif work_disk_backend == "nvme":
            command += ["-drive", f"file={disk_path},format=raw,if=none,id=xoswork,cache=writeback{read_only}",
                        "-device", "nvme,id=xosnvme,serial=xos-storage,addr=06.0",
                        "-device", f"nvme-ns,bus=xosnvme,drive=xoswork,nsid=1,logical_block_size={work_disk_logical_bytes},physical_block_size={work_disk_logical_bytes}"]
        else:
            legacy = "on" if work_disk_backend == "virtio" else "off"
            command += ["-drive", f"file={disk_path},format=raw,if=none,id=xoswork,cache=writeback{read_only}",
                        "-device", f"virtio-blk-pci,drive=xoswork,disable-legacy={legacy},disable-modern=off,addr=06.0"]
    if dma_remapping:
        command += ["-device", "intel-iommu,intremap=off,caching-mode=on,device-iotlb=off,aw-bits=39"]
    nic, sound = pc_driver_instances(work_disk_backend if work_disk is not None and network else "ata")
    if pcm_capture is not None:
        # Explicit finite WAV capture; never select a host speaker backend.
        capture_path = str(pcm_capture).replace(",", ",,")
        command += ["-audiodev", f"wav,id=xospcm,path={capture_path},out.frequency=48000,out.channels=2,out.format=s16",
                    "-device", f"virtio-sound-pci,audiodev=xospcm,streams=1,addr={(sound-1)//8:02x}.0,id=xossound"]
    if network:
        backend = ("user,id=xosnet" if network_peer_port is None else
                   f"socket,id=xosnet,connect=127.0.0.1:{network_peer_port}")
        device = f"virtio-net-pci,disable-legacy=on,romfile=,netdev=xosnet,addr={(nic-1)//8:02x}.0,mac=52:54:00:12:34:56"
        if network_device_id is not None:
            device += ',id=' + network_device_id
        command += ["-netdev", backend, "-device", device]
        if network_capture is not None:
            capture_path = str(network_capture).replace(",", ",,")
            command += ["-object", f"filter-dump,id=xos_capture,netdev=xosnet,file={capture_path}"]
    if qmp:
        if qmp_transport == "unix":
            command += ["-qmp", f"unix:{qmp},server=on,wait=off"]
        elif qmp_transport == "pipe":
            command += ["-qmp", f"pipe:{qmp}"]
        else:
            raise ValueError("QMP transport must be unix or pipe")
    if qtest_pipe is not None:
        # Explicit host hardware fixture only; normal runs expose no qtest.
        command += ["-qtest", f"pipe:{qtest_pipe}"]
    if debug_port is not None:
        command += ["-S", "-gdb", f"tcp:127.0.0.1:{debug_port}"]
    return command


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vga", action="store_true", help="open an SDL VGA window")
    parser.add_argument("--display", help="QEMU display backend (for example sdl, gtk, or none)")
    parser.add_argument("--network", action="store_true", help="enable Virtio-net (instance 57 with Virtio work disk, otherwise 41)")
    parser.add_argument("--real-mode", action="store_true", help="run the original 16-bit exercise")
    parser.add_argument("--debug-port", type=int, help="pause at reset and listen on loopback for LLDB/GDB")
    parser.add_argument("--work-disk", type=Path, help="existing work disk image matching the sealed storage profile")
    parser.add_argument("--work-disk-backend", choices=("ata", "virtio", "virtio-transitional", "nvme"),
                        help="override image manifest selection (QEMU PC default: Virtio at 06.0)")
    parser.add_argument("--dma-remapping", action="store_true", help="enable Q35 Intel VT-d for the matching NVMe kernel profile")
    parser.add_argument("--cpus", type=int, choices=(1, 2, 4), default=1)
    parser.add_argument("--work-disk-read-only", action="store_true")
    parser.add_argument("--work-disk-logical-bytes", type=int, choices=(512, 4096), default=512,
                        help="NVMe namespace geometry; 4096-byte media requires an application-only volume")
    parser.add_argument("--disk-boot", action="store_true", help="boot an explicit BIOS/EDD system disk without an optical drive")
    parser.add_argument("--boot-disk-backend", choices=("ata", "virtio", "virtio-transitional"), default="ata")
    parser.add_argument("--image", type=Path,
                        help="explicit boot image; .iso files boot with -cdrom, others as floppy")
    parser.add_argument("--iso-file", action="store_true", help="boot the file-backed build/xos-install.iso")
    parser.add_argument("--install-iso", action="store_true", help="boot build/xos-install-dash.iso")
    parser.add_argument("--uefi", action="store_true", help="boot build/xos-uefi-esp.img under OVMF UEFI firmware")
    args = parser.parse_args()
    image = args.image.resolve() if args.image else ROOT / "build" / (
        "real_mode.img" if args.real_mode else
        "xos-uefi-esp.img" if args.uefi else
        "xos-install-dash.iso" if args.install_iso else
        "xos-install.iso")
    if not image.is_file():
        raise SystemExit("Run make uefi first" if args.uefi else "Run make build first")
    # .iso images boot via -cdrom; raw images (real_mode.img) keep the floppy path.
    iso_boot = image.suffix.lower() == ".iso" and not args.disk_boot and not args.uefi
    work_disk = args.work_disk
    if work_disk is None and not args.real_mode and not args.disk_boot:
        work_disk = ROOT / "work_disk.img"
        if not work_disk.is_file():
            raise SystemExit("Work disk missing; run 'make disk' once, or pass --work-disk")
    if args.debug_port is not None:
        print(f"Guest paused at reset; debugger listening on 127.0.0.1:{args.debug_port}", flush=True)
    try:
        subprocess.run(qemu_command(image, vga=args.vga, display=args.display,
                                    debug_port=args.debug_port,
                                    work_disk=None if args.real_mode else work_disk,
                                    work_disk_backend=args.work_disk_backend,
                                    work_disk_read_only=args.work_disk_read_only,
                                    work_disk_logical_bytes=args.work_disk_logical_bytes,
                                    network=args.network,
                                    iso=iso_boot, uefi=args.uefi, disk_boot=args.disk_boot,
                                    boot_disk_backend=args.boot_disk_backend,
                                    cpus=args.cpus, dma_remapping=args.dma_remapping), check=True)
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
