#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check standalone Widgets tool selection and optional locked QtBase replay."""

import argparse
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src/ports/qt6/quick"))

import build_target
import quick_kit
from xypm_format import canonical
from xypm_sdk_profile import sdk_snapshot

sys.path.insert(0, str(ROOT / "src/ports/aurora_desktop/glibc"))
import widgets_kit


class WidgetsHost(unittest.TestCase):
    linux = bytes.fromhex("7f454c46 02010100 00000000 00000000 03003e00") + bytes(12)
    mac = bytes.fromhex("cffaedfe 0c000001 00000000 02000000") + bytes(16)

    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.prefix = Path(directory.name)
        (self.prefix / "libexec").mkdir()
        self.uic = self.prefix / "libexec/uic"

    def generators(self, header):
        for name in quick_kit.WIDGETS_GENERATORS:
            path = self.prefix / "libexec" / name
            path.write_bytes(header)
            path.chmod(0o755)

    def check_host(self, system, machine):
        with (patch.object(sys, "platform", system),
              patch.object(quick_kit.platform, "machine", return_value=machine)):
            return quick_kit.standalone_widgets_platform(self.prefix)

    def test_match_native_builders(self):
        self.generators(self.linux)
        self.assertEqual(self.check_host("linux", "x86_64"), "linux-x86_64")
        self.generators(self.mac)
        self.assertEqual(self.check_host("darwin", "arm64"), "darwin-arm64")

    def test_reject_wrong_format_architecture_and_object_type(self):
        for system, arch, header, wrong in (
            ("linux", "x86_64", self.linux, (self.mac, self.linux[:18] + b"\xb7\x00" + bytes(12),
                                            self.linux[:16] + b"\x01\x00" + self.linux[18:])),
            ("darwin", "arm64", self.mac, (self.linux, self.mac[:4] + b"\x07" + self.mac[5:],
                                          self.mac[:12] + b"\x06" + self.mac[13:])),
        ):
            self.generators(header)
            for malformed in (*wrong, header[:20]):
                with self.subTest(system=system, header=malformed.hex()):
                    self.uic.write_bytes(malformed)
                    with self.assertRaisesRegex(ValueError, "uic"):
                        self.check_host(system, arch)

    def test_target_receipt_must_match_the_staged_host(self):
        self.generators(self.mac)
        tree, files = sdk_snapshot(self.prefix)
        generators = {name: files["libexec/" + name] for name in quick_kit.WIDGETS_GENERATORS}
        common = {"qt_version": "6.8.3", "qtbase_prepared_tree_sha256": "1" * 64,
                  "qt_build_cache_sha256": "2" * 64, "sdk_manifest_sha256": "3" * 64,
                  "sdk_profile_file_sha256": "4" * 64}
        manifest = common | {"qtbase_archive_sha256": "5" * 64, "original_host_tree_sha256": tree,
                             "target_tools": {}, "files": {"target_tree_sha256": "6" * 64, "qt_inputs": generators}}
        receipt = common | {"status": "static_qt_widgets_target_installed",
                            "qtbase_features": {"widgets": "ON", "filedialog": "OFF"},
                            "sources": {"qtbase": "5" * 64}, "cross_tools": {}, "target_tree_sha256": "6" * 64,
                            "native_generators": generators, "host_platform": "darwin-arm64",
                            "host_qt_tree_sha256": tree}
        toolchain = widgets_kit.GLIBC_TOOLCHAIN
        receipt["recipes"] = {toolchain: widgets_kit.sha(ROOT / toolchain)}
        path = self.prefix.parent / (self.prefix.name + "_receipt.json")
        self.addCleanup(path.unlink, missing_ok=True)
        with patch.object(sys, "platform", "darwin"), patch.object(quick_kit.platform, "machine", return_value="arm64"):
            path.write_bytes(canonical(receipt))
            widgets_kit.verify_target_receipt(path, manifest, host=self.prefix)
            for changed in (receipt | {"host_platform": "linux-x86_64"}, receipt | {"host_qt_tree_sha256": "0" * 64},
                            {k: v for k, v in receipt.items() if k != "host_qt_tree_sha256"}):
                path.write_bytes(canonical(changed))
                with self.assertRaisesRegex(ValueError, "different standalone host tools"):
                    widgets_kit.verify_target_receipt(path, manifest, host=self.prefix)

    def test_reject_non_executable_link_and_unsupported_host(self):
        self.generators(self.mac)
        with self.assertRaisesRegex(ValueError, "Standalone Widgets"):
            self.check_host("darwin", "x86_64")
        self.uic.chmod(0o644)
        with self.assertRaisesRegex(ValueError, "uic"):
            self.check_host("darwin", "arm64")
        self.uic.unlink()
        self.uic.symlink_to("moc")
        with self.assertRaisesRegex(ValueError, "symlink"):
            self.check_host("darwin", "arm64")


def replay(archive, prepared_source):
    # Recreate the independent tree with production scripts and compare every
    # byte with the producer's tree before accepting the patch sequence.
    with TemporaryDirectory(dir=prepared_source.parent) as tmp:
        source = Path(tmp) / "qtbase_source"
        with build_target.stage_source(source) as staged:
            subprocess.run([sys.executable, "-B", quick_kit.QT_ROOT / "prepare_gui_source.py",
                            archive, staged], check=True, stdin=subprocess.DEVNULL)
            for file in build_target.BASE_PATCHES:
                subprocess.run(["patch", "--batch", "--fuzz=0", "-p1", "-i", file], cwd=staged, check=True)
        qmalloc = (source / "src/corelib/global/qmalloc.cpp").read_text()
        if qmalloc.splitlines().count("#include <QtCore/qglobal.h>") != 1 or any(source.rglob("*.rej")):
            raise ValueError("Expected one qmalloc patch and no rejected hunks")
        digest, files = sdk_snapshot(source)
        if (digest, files) != sdk_snapshot(prepared_source):
            raise ValueError("Replayed QtBase tree differs from the Widgets producer")
        print(f"Widgets source replay passed ({len(files)} files, SHA-256 {digest})")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qtbase", type=Path)
    parser.add_argument("--prepared-source", type=Path)
    args = parser.parse_args()
    if (args.qtbase is None) != (args.prepared_source is None):
        parser.error("Pass both --qtbase and --prepared-source for the real QtBase replay")
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(WidgetsHost)
    if not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful():
        raise SystemExit(1)
    if args.qtbase:
        replay(args.qtbase, args.prepared_source.resolve(strict=True))
