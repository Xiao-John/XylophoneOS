#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the production MU3 XPK selector and desktop snapshot reader."""
import copy
from hashlib import sha256
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

ROOT = Path(__file__).resolve().parents[1]
PORT = ROOT / "src/ports/aurora_desktop"
sys.path[:0] = [str(ROOT / "scripts"), str(PORT / "glibc")]
from installed_apps import declaration, generate
from xypm_format import canonical, pack_package, PackageError
from xypm_image import index_bytes

PROFILE = {"id": "xos-host-fixture", "features": ["threads"]}
DB = "var/lib/xypm/db.json"
INDEX = "var/lib/xypm/index.tsv"
ID = "friends.tiles"
DESCRIPTOR = f"usr/share/{ID}/mobius.json"
ICON = f"usr/share/{ID}/mobius.rgba"
PROGRAM = f"usr/bin/{ID}.elf"


def digest(data):
    return sha256(data).hexdigest()


def build_fixture(root, name, revision):
    # Minimal ELF layout fixture, never executed. The guest uses two real Qt links.
    elf = bytearray(128)
    elf[:7] = b"\x7fELF\x02\x01\x01"
    struct.pack_into("<HHIQQ", elf, 16, 2, 62, 1, 0x40000078, 64)
    struct.pack_into("<IHHH", elf, 48, 0, 64, 56, 1)
    struct.pack_into("<IIQQQQQQ", elf, 64, 1, 5, 0, 0x40000000, 0, 128, 128, 4096)
    elf[127] = revision
    assets, program = "usr/share/" + name, f"usr/bin/{name}.elf"
    app = {"version": 1, "id": name, "name": "Tiles", "executable": program,
           "argv": ["--name", "a b", "café", "$HOME; *"], "icon": assets + "/mobius.rgba"}
    files = {assets + "/mobius.json": canonical(app), app["icon"]: b"\x3c\x00\x14\xff" * 1024,
             program: elf, assets + "/LICENSE": b"test\n", assets + "/receipt.json": b"{}\n"}
    manifest = {"format_version": 1, "id": name, "upstream_version": "1\\a\t \n4", "revision": revision,
                "target_profile": PROFILE["id"], "required_features": ["threads"], "runtime_dependencies": [],
                "licenses": [assets + "/LICENSE"], "files": [], "source": "host fixture",
                "build_receipt": {"path": assets + "/receipt.json", "sha256": digest(b"{}\n")}}
    for filename, data in files.items():
        target = root / filename
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        manifest["files"].append({"path": filename, "type": "file", "size": len(data), "sha256": digest(data),
                                  "role": "executable" if filename == program else "data"})
    xpk = root / f"{name}_{revision}.xpk"
    result = pack_package(root, manifest, xpk)
    return (xpk, result["sha256"]), {"manifest": manifest, "sha256": result["sha256"]}, files, app


class catalog_cases(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = TemporaryDirectory(prefix="mobius_catalog_")
        cls.addClassCleanup(cls.temp.cleanup)
        cls.root = Path(cls.temp.name)
        cls.releases = [build_fixture(cls.root, name, rev) for name, rev in
                        ((ID, 1), (ID, 2), ("friends.other", 1), ("friends.unknown", 1))]
        cls.pins = [item[0] for item in cls.releases[:3]]
        generate(PROFILE, cls.pins, cls.root / "mobius_approved.hpp")
        cls.binaries = []
        for variant, options in (("plain", ["-O2"]), ("sanitized", ["-O1", "-fsanitize=address,undefined",
                                                                     "-fno-sanitize-recover=all"])):
            out = cls.root / variant
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            *options, "-I", cls.root, "-I", PORT, "-I", ROOT / "src/shared/include",
                            "-idirafter", ROOT / "src/user/include", PORT / "session_catalog.cpp",
                            Path(__file__).with_suffix(".cpp"), "-o", out],
                           check=True)
            cls.binaries.append(out)

    def setUp(self):
        self.disk = self.root / "disk"
        self.disk.mkdir()
        self.addCleanup(shutil.rmtree, self.disk)
        self.install(0)

    def write(self, name, data):
        file = self.disk / name
        file.parent.mkdir(exist_ok=True, parents=True)
        file.write_bytes(data)

    def install(self, *indices):
        self.db = {"format_version": 1, "target_profile": PROFILE["id"], "packages": {},
                   "created_directories": ["usr", "usr/bin", "usr/share"]}
        for index in indices:
            _, record, files, _ = self.releases[index]
            self.db["packages"][record["manifest"]["id"]] = copy.deepcopy(record)
            for filename, data in files.items():
                self.write(filename, data)
        self.publish()

    def publish(self, index=None):
        view = index if index is not None else index_bytes(self.db)
        self.db["index_sha256"] = digest(view)
        self.write(DB, canonical(self.db))
        self.write(INDEX, view)

    def scan(self, change=""):
        outputs = [subprocess.check_output([binary, self.disk, change], text=True) for binary in self.binaries]
        self.assertEqual(outputs[0], outputs[1])
        return outputs[0]

    def test_two_releases_same_label_and_unapproved(self):
        for revision in (1, 2):
            self.install(revision - 1, 2, 3)
            result = self.scan()
            self.assertIn("ok 3\nfriends.other 0 1 1 Tiles", result)
            self.assertIn(f"{ID} 0 1 {revision} Tiles {PROGRAM} [--name] [a b] [café] [$HOME; *]", result)
            self.assertIn("friends.unknown 1 0\n", result)
        self.install()
        self.assertEqual(self.scan(), "ok 0\n")

    def test_file_changes_and_icon_fallback(self):
        (self.disk / ICON).unlink()
        self.assertIn(ID + " 0 0 1 Tiles", self.scan())
        self.write(ICON, bytes(4096))
        self.assertIn(ID + " 0 0 1 Tiles", self.scan())
        self.write(DESCRIPTOR, (self.disk / DESCRIPTOR).read_bytes().replace(b"Tiles", b"Tiled"))
        self.assertEqual(self.scan(), "ok 1\n" + ID + " 2 0\n")
        self.install(0)
        (self.disk / PROGRAM).unlink()
        self.assertIn(ID + " 2 0", self.scan())
        self.write(PROGRAM, b"short")
        self.assertIn(ID + " 2 0", self.scan())
        self.install(0)
        self.db["packages"][ID]["manifest"]["files"][2]["sha256"] = "d" * 64
        self.publish()
        self.assertIn(ID + " 2 0", self.scan())

    def test_approval_and_profile(self):
        self.db["packages"][ID]["sha256"] = "4" * 64
        self.publish()
        self.assertIn(ID + " 1 0", self.scan())
        self.db["target_profile"] = "other"
        self.publish()
        self.assertIn("error Installed SDK profile differs", self.scan())
        self.install(0)
        self.db["packages"][ID]["manifest"]["target_profile"] = "another"
        self.publish()
        self.assertTrue(self.scan().startswith("error "))

    def test_recovery_and_concurrent_publication(self):
        for name in ("transaction", "transaction_commit", "txdata"):
            marker = "var/lib/xypm/" + name
            self.write(marker, b"")
            self.assertIn("error Package recovery", self.scan())
            (self.disk / marker).unlink()
            self.assertIn("error Package database changed", self.scan("/" + marker))
        for name in (DB, INDEX):
            self.assertIn("error Package database changed", self.scan("/" + name))
        self.write("var/lib/xpm/db.json", b"{}")
        self.assertIn("error Package recovery", self.scan())

    def test_projection_ownership_and_limits(self):
        self.write(INDEX, b"xypm-index-v1\n")
        self.assertIn("error Package index digest", self.scan())
        self.publish(b"xypm-index-v1\n")
        self.assertIn("error Package index differs", self.scan())
        self.install(0, 2)
        self.db["packages"]["friends.other"]["manifest"]["files"][2]["path"] = PROGRAM.replace("tiles", "TILES")
        self.publish()
        self.assertIn("error Duplicate package file ownership", self.scan())
        self.write(DB, b" " * (1024 * 1024 + 1))
        self.assertIn("error Cannot read", self.scan())
        self.write(DB, b'{"id":null,"id":null}')
        self.assertIn("error duplicate JSON key", self.scan())
        (self.disk / DB).unlink()
        self.assertIn("error Incomplete", self.scan())
        (self.disk / INDEX).unlink()
        self.assertEqual(self.scan(), "ok 0\n")

    def test_declaration_rejections(self):
        _, record, files, app = self.releases[0]
        invalid = [b"\xff", b'{"id":1,"id":2}', b" " * 4097, b'{"version":1.0}']
        for key, item in (("version", True), ("id", "unrelated"), ("name", " Log out"), ("name", "b\u202ee"),
                          ("name", "界" * 22), ("executable", "usr/bin/../tiles"), ("executable", "/usr/bin/t"),
                          ("executable", "usr/share/foo"), ("argv", ["x"] * 8), ("argv", ["x" * 128]),
                          ("argv", [""]), ("argv", ["a\nb"]), ("icon", DESCRIPTOR), ("extra", 1)):
            invalid.append(canonical({**app, key: item}))
        for data in invalid:
            with self.subTest(data=data[:64]), self.assertRaises(PackageError):
                declaration(data, record["manifest"])
        self.assertEqual(declaration(files[DESCRIPTOR], record["manifest"]), app)
        for selection in ([], self.pins * 6, self.pins * 2, [(self.pins[0][0], "0" * 64)]):
            with self.assertRaises(PackageError):
                generate(PROFILE, selection, self.root / "bad.hpp")
        with self.assertRaisesRegex(PackageError, "profile mismatch"):
            generate({"id": "old", "features": []}, self.pins, self.root / "bad.hpp")


if __name__ == "__main__":
    unittest.main()
