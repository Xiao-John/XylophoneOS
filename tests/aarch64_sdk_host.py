#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Inspect real bootstrap ELF ranges and copied native SDK inputs on the host."""

import argparse
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

from aarch64_boot_smoke import ROOT, bind_native, sha256
from aarch64_cxx import TARGET, compiler, verify
from aarch64_users import BOOTSTRAP, segments
from build_aarch64 import COMMON


class native_inputs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.system = system
        cls.manifest = bind_native(system, platform=platform)

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.sdk = self.root / "native kit"
        shutil.copytree(self.system / "sdk", self.sdk)

    def test_exception_return_state(self):
        subprocess.run([compiler(), *TARGET, *COMMON, "-fsyntax-only", "tests/fixtures/aarch64/return_state.cpp"],
                       cwd=ROOT, check=True, timeout=30)

    def test_relocated_link_and_no_host_runtime(self):
        main = self.root / "main.cpp"
        helper = self.root / "helper.cpp"
        main.write_text('#include <xos/sdk.hpp>\nint answer();\n'
                        'extern "C" int xos_user_main(const xos::startup_info*) { return answer(); }\n')
        helper.write_text('int answer() { return 42; }\n')
        paths = [self.root / n for n in ("first.elf", "second.elf")]
        for path in paths:
            subprocess.run([sys.executable, self.sdk / "xos_cxx.py", main, helper, "-o", path],
                           cwd=self.root, check=True, timeout=45)
            entry, loads = segments(path.read_bytes())
            self.assertEqual(entry, 0x40000000)
            self.assertTrue(any(rights == 5 for *_, rights in loads))
        self.assertEqual(sha256(paths[0]), sha256(paths[1]))

    def test_rebuild_in_another_directory(self):
        # A fresh staging directory must not change DWARF, the kernel CRC or
        # the ESP while the sources, profile and tools remain identical.
        output = self.root / "rebuilt system"
        command = [sys.executable, ROOT / "scripts/build_aarch64.py", "--build-dir", output,
                   "--platform", platform]
        if self.manifest["trusted_virtio"]:
            command.append("--trusted-virtio")
        result = subprocess.run(command, cwd=self.root, capture_output=True, text=True, timeout=240)
        self.assertEqual(result.returncode, 0, result.stderr)
        rebuilt = bind_native(output, platform=platform)
        self.assertEqual(rebuilt["build_id"], self.manifest["build_id"])
        self.assertEqual(rebuilt["artifacts"].keys(), self.manifest["artifacts"].keys())
        for name, expected in self.manifest["artifacts"].items():
            with self.subTest(artifact=name):
                self.assertEqual(rebuilt["artifacts"][name], expected)
        self.assertEqual(sha256(output / "manifest.json"), sha256(self.system / "manifest.json"))

    def test_wrong_profile_and_modified_inventory(self):
        manifest_path = self.sdk / "manifest.json"
        profile = verify(self.sdk)
        self.assertEqual(profile["build_id"], self.manifest["build_id"])
        manifest_path.write_text(json.dumps(dict(profile, machine=62)))
        with self.assertRaisesRegex(ValueError, "AArch64"):
            verify(self.sdk)
        manifest_path.write_text(json.dumps(profile))
        extra = self.sdk / "include/extra.hpp"
        extra.write_text("extra")
        with self.assertRaisesRegex(ValueError, "inventory"):
            verify(self.sdk)
        extra.unlink()
        extra.symlink_to(self.sdk / "LICENSE")
        with self.assertRaisesRegex(ValueError, "symlink"):
            verify(self.sdk)
        extra.unlink()
        (self.sdk / "lib/libxos.a").write_bytes(b"truncated")
        with self.assertRaisesRegex(ValueError, "mismatch"):
            verify(self.sdk)

    def test_relocated_driver_checks_tool_options(self):
        profile = verify(self.sdk)
        for name, value in (("compile", profile["compile"] + ["--target=x86_64-none-elf"]),
                            ("link", [flag for flag in profile["link"] if flag != "-static"])):
            with self.subTest(field=name):
                (self.sdk / "manifest.json").write_text(json.dumps(dict(profile, **{name: value})))
                result = subprocess.run([sys.executable, self.sdk / "xos_cxx.py", "--verify"],
                                        cwd=self.root, capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 2)
                self.assertIn("compile or link options", result.stderr)

    def test_bootstrap_geometry(self):
        for name in BOOTSTRAP + (("xew_agent",) if platform == "apple_vz" else ()):
            with self.subTest(name=name):
                data = (self.system / f"user_{name}.elf").read_bytes()
                entry, loads = segments(data)
                info = self.manifest["user_images"][name]
                self.assertEqual(info["entry"], entry)
                self.assertEqual(info["segments"], [list(item) for item in loads])
                offset, = struct.unpack_from("<Q", data, 32)
                for pos, fmt, value in ((18, "H", 62), (24, "Q", entry + 1), (32, "Q", len(data)),
                                        (offset, "I", 3), (offset + 4, "I", 7),
                                        (offset + 8, "Q", len(data)), (offset + 16, "Q", 0x60000000),
                                        (offset + 16, "Q", 0x7ffdb000), (offset + 40, "Q", 1),
                                        (offset + 48, "Q", 3), (offset + 56 + 16, "Q", entry)):
                    damaged = bytearray(data)
                    struct.pack_into("<" + fmt, damaged, pos, value)
                    with self.assertRaises(ValueError, msg=f"field {pos}"):
                        segments(damaged)
        for length in range(64):
            with self.assertRaises(ValueError):
                segments(data[:length])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True)
    parser.add_argument("--platform", choices=("virt", "apple_vz"), default="virt")
    args = parser.parse_args()
    system, platform = args.system.resolve(), args.platform
    unittest.main(argv=[sys.argv[0]])
