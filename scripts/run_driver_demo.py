#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Boot an Xsh PC image with a disposable disk, Virtio NIC and Virtio sound."""
import argparse
from pathlib import Path
import subprocess
import tempfile

from make_work_disk import create_fat32
from run_qemu import pc_driver_instances, qemu_command
from release_launcher import image_backend


def main():
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, default=root / 'build/driver_lab/trusted')
    args = parser.parse_args()
    image = args.system.resolve() / 'xos-install.iso'
    if not image.is_file():
        parser.error(f'No xos-install.iso in {image.parent}. Build the driver demo first.')
    with tempfile.TemporaryDirectory(prefix='xos_driver_demo_') as folder:
        disk = Path(folder) / 'work.img'
        create_fat32(disk, 512)
        backend = image_backend(image)
        nic, pcm = pc_driver_instances(backend)
        command = qemu_command(image, iso=True, work_disk=disk, network=True, work_disk_backend=backend,
                               pcm_capture=Path(folder) / 'capture.wav')
        print(f'Enter run, then demo quiet, driver scan and driver list. NIC {nic}, PCM {pcm}. Ctrl-C exits QEMU.')
        print('The work disk and WAV capture are temporary.', flush=True)
        try:
            subprocess.run(command, check=True)
        except KeyboardInterrupt:
            pass


if __name__ == '__main__':
    main()
