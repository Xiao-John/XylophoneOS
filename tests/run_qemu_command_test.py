#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""QEMU launch arguments for development, packaged desktop and captured traffic."""

import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from run_qemu import qemu_command
from release_launcher import build_command, image_backend, install_storage_matches


class work_disk_test(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.image = self.root / "xos-install-dash.iso"
        self.disk = self.root / "work_disk.img"
        self.ata = {"backend": "ata_primary_master", "pci_instance": 0}
        self.virtio = {"backend": "virtio_blk_modern", "pci_instance": 49}
        lookup = patch("run_qemu.shutil.which", return_value="qemu-system-x86_64")
        lookup.start()
        self.addCleanup(lookup.stop)

    def write_metadata(self, name, storage):
        (self.root / name).write_text(json.dumps({"storage_backend": storage}))

    def check_launchers(self, virtio):
        for command in (qemu_command(self.image, iso=True, work_disk=self.disk),
                        build_command("qemu", self.image, self.disk, None)):
            self.assertTrue(any(str(self.image) in part for part in command))
            self.assertEqual(sum(str(self.disk) in part for part in command), 1)
            self.assertEqual(any("if=ide,index=0" in part for part in command), not virtio)
            devices = [part for part in command if part.startswith("virtio-blk-pci,")]
            self.assertEqual(len(devices), int(virtio))
            if virtio:
                for prop in ("drive=xoswork", "addr=06.0", "disable-legacy=on", "disable-modern=off"):
                    self.assertIn(prop, devices[0].split(","))

    def test_iso_default_and_installer_identity(self):
        self.check_launchers(True)
        self.write_metadata("manifest.json", self.ata)
        self.check_launchers(False)
        self.write_metadata("install_manifest.json", self.virtio)
        self.check_launchers(True)
        self.assertEqual(image_backend(self.root / "xos-install.iso"), "ata")

    def test_historical_release_and_sdk(self):
        self.assertTrue(install_storage_matches({"storage_backend": self.ata}, {}))
        self.assertFalse(install_storage_matches({"storage_backend": self.virtio}, {}))
        self.assertFalse(install_storage_matches({"storage_backend": self.virtio}, {"storage_backend": self.ata}))
        (self.root / "install_manifest.json").write_text('{"format":1,"build_id":"legacy"}')
        self.check_launchers(False)
        self.write_metadata("system-manifest.json", self.ata)
        self.assertEqual(image_backend(self.root / "xos-install.iso"), "ata")
        self.assertEqual(image_backend(self.root / "xos-uefi-esp.img"), "ata")

    def test_invalid_placement_and_explicit_override(self):
        for storage in (None, {}, dict(self.virtio, pci_instance=41),
                        dict(self.ata, pci_instance=False), dict(self.virtio, backend="unknown")):
            with self.subTest(storage=storage):
                self.write_metadata("manifest.json", storage)
                with self.assertRaises(ValueError):
                    qemu_command(self.image, iso=True, work_disk=self.disk)
                with self.assertRaises(ValueError):
                    build_command("qemu", self.image, self.disk, None)
        args = qemu_command(self.image, iso=True, work_disk=self.disk, work_disk_backend="virtio-transitional")
        self.assertTrue(any("disable-legacy=off" in part for part in args))

    def test_nvme_stays_on_q35(self):
        self.write_metadata("manifest.json", {"backend": "nvme_pcie_nvm", "pci_instance": 49})
        args = qemu_command(self.image, iso=True, work_disk=self.disk, dma_remapping=True)
        self.assertIn("pc-q35-10.0", args)
        self.assertTrue(any("intel-iommu" in part for part in args))
        with self.assertRaises(ValueError):
            build_command("qemu", self.image, self.disk, None)

    def test_nic_does_not_share_the_virtio_disk_irq(self):
        for storage, nic, pcm in ((self.virtio, "07.0", "05.0"), (self.ata, "05.0", "07.0")):
            self.write_metadata("manifest.json", storage)
            args = qemu_command(self.image, iso=True, work_disk=self.disk, network=True,
                                pcm_capture=self.root / "out.wav")
            for device, slot in (("virtio-net-pci", nic), ("virtio-sound-pci", pcm)):
                value, = [part for part in args if part.startswith(device + ",")]
                self.assertIn("addr=" + slot, value.split(","))


class CaptureArgumentTest(unittest.TestCase):
    @patch("run_qemu.shutil.which", return_value="qemu-system-x86_64")
    def test_capture_path_is_a_single_qemu_property_value(self, _which):
        prefix = "filter-dump,id=xos_capture,netdev=xosnet,file="
        for name, encoded in (("review.pcap", "review.pcap"),
                              ("net,review.pcap", "net,,review.pcap"),
                              ("net,,review.pcap", "net,,,,review.pcap")):
            with self.subTest(name=name):
                command = qemu_command("boot.iso", iso=True, network=True,
                                       network_capture=Path(name))
                self.assertEqual(command[command.index("-object") + 1], prefix + encoded)


if __name__ == "__main__":
    unittest.main()
