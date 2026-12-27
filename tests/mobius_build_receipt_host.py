#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Host regression for the portable Mobius package recipe digest."""

from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from mobius_build_receipt import packaged_build_binding


def receiver_receipt(root):
    source = f"{root}/checkout"
    locations = {"source": source, "build": f"{source}/build/mobius", "sdk": f"{root}/sdk",
                 "widgets": f"{root}/qt", "profile": f"{root}/sdk/selected.json",
                 **{tool: f"{root}/tools/x86_64-elf-{tool}" for tool in ("gcc", "g++", "ar", "ranlib")}}
    return {
        "widgets_kit_manifest_sha256": "1" * 64,
        "commands": [["cmake", "-S", f"{source}/port", "-B", locations["build"],
                      f'-DXOS_QT_PREFIX={locations["widgets"]}/target',
                      f'-DXOS_GLIBC_CXX={locations["g++"]}'],
                     ["cmake", "--build", locations["build"], "--parallel", "1"]],
        "inputs": {f"{source}/port/main.cpp": "2" * 64, f'{locations["sdk"]}/manifest.json': "3" * 64,
                   f'{locations["widgets"]}/manifest.json': "1" * 64, locations["profile"]: "4" * 64},
        "relocation_paths": locations,
    }


class receipt_tests(unittest.TestCase):
    def test_relocated_recipe(self):
        first = receiver_receipt("/a")
        second = receiver_receipt("/longer/b")
        expected = packaged_build_binding(first, "a" * 64)
        self.assertEqual(expected, packaged_build_binding(second, "b" * 64))
        second["commands"][1][-1] = "2"
        self.assertNotEqual(expected, packaged_build_binding(second, "b" * 64))
        second["commands"][1][-1] = "1"
        second["inputs"][second["relocation_paths"]["profile"]] = "f" * 64
        self.assertNotEqual(expected, packaged_build_binding(second, "b" * 64))

    def test_out_of_tree_application(self):
        def with_demo(root):
            receipt = receiver_receipt(root)
            app = f"{root}/applications/demo.elf"
            receipt["relocation_paths"]["mu1_demo"] = app
            receipt["inputs"][app] = "d" * 64
            receipt["commands"][0].append(f"-DXOS_MU1_DEMO={app}")
            return receipt, app

        first, _ = with_demo("/a")
        second, app = with_demo("/receiver/b")
        expected = packaged_build_binding(first, "a" * 64)
        self.assertEqual(expected, packaged_build_binding(second, "b" * 64))
        second["inputs"][app] = "e" * 64
        self.assertNotEqual(expected, packaged_build_binding(second, "b" * 64))
        del second["inputs"][app]
        with self.assertRaisesRegex(ValueError, "Unbound Mobius application"):
            packaged_build_binding(second, "b" * 64)

    def test_unknown_absolute_path_rejected(self):
        receipt = receiver_receipt("/a")
        receipt["commands"][0].append("-DCMAKE_PREFIX_PATH=/a/qt-other")
        with self.assertRaisesRegex(ValueError, "no recipe root"):
            packaged_build_binding(receipt, "a" * 64)

    def test_catalogue_order_and_relocation(self):
        def selected(root):
            receipt = receiver_receipt(root)
            receipt["commands"][0].extend(["-DXOS_RESIDENT_SHELL=ON", "-DXOS_INSTALLED_CATALOG=ON"])
            receipt["catalog_packages"] = ["5" * 64, "6" * 64]
            receipt["inputs"][receipt["relocation_paths"]["build"] + "/mobius_approved.hpp"] = "7" * 64
            for i, pin in enumerate(receipt["catalog_packages"]):
                package = f"{root}/releases/tiles-{i}.xpk"
                receipt["relocation_paths"][f"catalog_{i}"] = package
                receipt["inputs"][package] = pin
            return receipt

        first, second = selected("/a"), selected("/receiver/b")
        expected = packaged_build_binding(first, "a" * 64)
        self.assertEqual(expected, packaged_build_binding(second, "b" * 64))
        second["catalog_packages"].reverse()
        with self.assertRaisesRegex(ValueError, "Mismatched"):
            packaged_build_binding(second, "b" * 64)
        for change in (lambda r: r["catalog_packages"].clear(),
                       lambda r: r["catalog_packages"].extend(["7" * 64] * 15),
                       lambda r: r["commands"][0].pop(),
                       lambda r: r["relocation_paths"].pop("catalog_0"),
                       lambda r: r["inputs"].pop(r["relocation_paths"]["build"] + "/mobius_approved.hpp")):
            candidate = selected("/a")
            change(candidate)
            with self.assertRaises(ValueError):
                packaged_build_binding(candidate, "a" * 64)
        del first["relocation_paths"]
        self.assertEqual(packaged_build_binding(first, "a" * 64), {"build_receipt_sha256": "a" * 64})
        del first["inputs"]["/a/releases/tiles-1.xpk"]
        with self.assertRaisesRegex(ValueError, "Unbound"):
            packaged_build_binding(first, "a" * 64)

    def test_original_receipt_digest(self):
        digest = "a" * 64
        self.assertEqual(packaged_build_binding({}, digest), {"build_receipt_sha256": digest})


if __name__ == "__main__":
    unittest.main()
