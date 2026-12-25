#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Verify deterministic boot media, staged updates, rollback and failure boundaries."""

import argparse
import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import boot_manager as bm  # noqa: E402
import grub_efi  # noqa: E402


class boot_package_tests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def cli(self, *args):
        subprocess.run([sys.executable, ROOT / "scripts/boot_manager.py", *args], check=True)

    def test_grub_reproducibility(self):
        files, targets = bm.collect(inputs, bm.TAGS, "grub", "B", 1)
        first = bm.package(self.root / "one", files, targets, "grub")
        second = bm.package(self.root / "two", dict(reversed(files.items())), targets, "grub")
        self.assertEqual(first, second)
        self.assertEqual(bm.verify(self.root / "one")[0], files)
        self.assertIn(b'set default=xos_b', files["EFI/DEBIAN/GRUB.CFG"])
        self.assertEqual(len(targets), 2)
        for arch in bm.TAGS:
            tag = bm.TAGS[arch]
            self.assertEqual(bm.digest(files[f"EFI/BOOT/BOOT{tag}.EFI"]),
                             grub_efi.LOCK[arch]["efi_sha256"])

    def test_staged_update_rollback_and_export(self):
        files, targets = bm.collect(inputs, bm.TAGS, "direct", "A", 0)
        original = bm.package(self.root / "base", files, targets, "direct")
        folder = self.root / "candidate"
        folder.mkdir()
        # Modify a non-loaded trailing byte to distinguish both images.
        data = files["AA64A.ELF"] + b"candidate"
        (folder / "kernel.elf").write_bytes(data)
        (folder / "manifest.json").write_text(json.dumps({
            "build_id": "fixture", "artifacts": {"kernel.elf": {"bytes": len(data), "sha256": bm.digest(data)}}}))
        self.cli("update", self.root / "base", "--arch", "aarch64", "--from-build", folder,
                 "--activate", "--output", self.root / "next")
        updated, receipt = bm.verify(self.root / "next")
        self.assertEqual(updated["AA64A.ELF"], files["AA64A.ELF"])
        self.assertEqual(updated["AA64B.ELF"], data)
        self.assertEqual(updated["X64.CFG"], files["X64.CFG"])
        self.assertEqual(receipt["targets"]["aarch64"]["default"], "B")
        self.cli("select", self.root / "next", "--arch", "aarch64", "--default", "A",
                 "--output", self.root / "rollback")
        self.assertEqual(bm.verify(self.root / "rollback")[1]["targets"]["aarch64"]["default"], "A")
        self.assertEqual(original, bm.verify(self.root / "base")[1])
        self.cli("export", self.root / "rollback", "--output", self.root / "tree")
        self.assertEqual((self.root / "tree/AA64B.ELF").read_bytes(), data)

    def test_refuse_mixed_targets_and_damage(self):
        files, targets = bm.collect(inputs, ["aarch64"], "direct", "A", 0)
        with self.assertRaises(ValueError):
            bm.check_pe(files["EFI/BOOT/BOOTAA64.EFI"], "x86_64")
        with self.assertRaises(ValueError):
            bm.check_kernel(files["AA64A.ELF"], "x86_64")
        invalid = copy.deepcopy(targets)
        invalid["aarch64"]["seconds"] = 31
        with self.assertRaises(ValueError):
            bm.package(self.root, files, invalid, "direct")
        receipt = bm.package(self.root, files, targets, "direct")
        path = self.root / bm.IMAGE
        blob = bytearray(path.read_bytes())
        blob[510] ^= 1
        path.write_bytes(blob)
        with self.assertRaisesRegex(ValueError, "digest"):
            bm.verify(self.root)
        receipt["sha256"] = bm.digest(blob)
        (self.root / bm.RECEIPT).write_text(json.dumps(receipt))
        with self.assertRaisesRegex(ValueError, "FAT"):
            bm.verify(self.root)

    def test_invalid_names_capacity_and_directories(self):
        for name in ("..", "A.", "A/B", "bad name", "TOOLONGGG", ".hidden", "a.b.c", "ß"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                bm.build_fat32_esp_image(self.root / "bad", {(name,): b"x"})
        for paths in ({("abc",): b"a", ("ABC",): b"b"},
                      {("ABC",): b"a", ("ABC", "A"): b"b"},
                      {("ABC", "A"): b"b", ("ABC",): b"a"},
                      {("FULL",): bytes(36 * bm.MIB)}):
            with self.assertRaises(ValueError):
                bm.build_fat32_esp_image(self.root / "bad", paths)
        offsets = bm.build_fat32_esp_image(self.root / "long", {
            ("EFI", "BOOT", f"TEST{i}"): bytes([i]) for i in range(40)})
        data = (self.root / "long").read_bytes()
        self.assertEqual([data[offsets[f"EFI/BOOT/TEST{i}"]] for i in range(40)], list(range(40)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--inputs", type=Path, default=bm.DEFAULT_INPUTS)
    inputs = parser.parse_args().inputs
    unittest.main(argv=[sys.argv[0]])
