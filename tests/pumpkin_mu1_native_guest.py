#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Verify Pumpkin's MU1 launcher with the deterministic native multiwindow fixtures."""
import argparse
import json
import os
from pathlib import Path
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import pumpkin_user_login as operator
from pumpkin_generation_authority import generation_authority
from work_disk import transfer


def run(system, fixtures, output):
    binding = operator.bind_system(system)
    manifest = json.loads((system / "manifest.json").read_bytes())
    xsh = json.loads((fixtures / "report.json").read_bytes())
    images = {"/usr/bin/mobius.elf": "desktop.elf", "/usr/bin/mobius-session.elf": "session.elf",
              "/usr/bin/notes.elf": "app.elf", "/usr/bin/clarke.elf": "app.elf", "/bin/studio.elf": "app.elf",
              "/usr/bin/qt_demo.elf": "changed_demo.elf"}
    receipts = {path: operator.digest(fixtures / name) for path, name in images.items()}
    assert all(xsh["compiled"][name] == receipts[path] for path, name in images.items())
    assert manifest["pumpkin_mu1_controller"] == {"sha256": receipts["/usr/bin/mobius-session.elf"],
                                                  "bytes": (fixtures / "session.elf").stat().st_size}
    output.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed", "scope": "Pumpkin and production controller with native window fixtures",
              "system_build_id": binding[0], "system_manifest_sha256": binding[1], "artifacts": binding[2],
              "elf_sha256": receipts, "checks": []}
    try:
        with tempfile.TemporaryDirectory(prefix="mu1_native_login_") as directory:
            private = Path(directory)
            state, wallet = private / "installation", private / "wallet"
            operator.prepare(state)
            disk = state / "work.img"
            for name in ("/usr", "/usr/bin", "/bin"):
                transfer(disk, "mkdir", name)
            for path, name in images.items():
                transfer(disk, "import", path, fixtures / name)
            assert operator.operate(system, state, "enroll", wallet) == 1
            authority = generation_authority(state / "authority", operator.realm)
            mark = authority.read()
            assert mark.revision == 2
            report["checks"].append("authenticated enrollment")
            assert operator.operate(system, state, "desktop", wallet) == 1
            report["checks"].append("three native applications, fixture exit, authenticated logout and resource recovery")
            assert operator.operate(system, state, "login", wallet) == 1 and authority.read() == mark
            report["checks"].append("same account login after desktop exit")
            wrong = bytearray((fixtures / "session.elf").read_bytes())
            wrong[15] ^= 1
            mismatch = private / "changed.elf"
            mismatch.write_bytes(wrong)
            other = private / "changed_installation"
            other_wallet = private / "changed_wallet"
            operator.prepare(other)
            bad_disk = other / "work.img"
            for folder in ("/usr", "/usr/bin"):
                transfer(bad_disk, "mkdir", folder)
            transfer(bad_disk, "import", "/usr/bin/mobius-session.elf", mismatch)
            assert operator.operate(system, other, "enroll", other_wallet) == 1
            other_authority = generation_authority(other / "authority", operator.realm)
            before_refusal = other_authority.read()
            try:
                operator.operate(system, other, "desktop", other_wallet)
            except operator.login_error as error:
                assert str(error) == "Pumpkin MU1 failed during verified controller startup"
            else:
                raise AssertionError("Pumpkin accepted a changed controller")
            assert operator.operate(system, other, "login", other_wallet) == 1 and other_authority.read() == before_refusal
            report["checks"].append("same-size altered controller refused; account preserved")
            result = operator.operate(system, state, "desktop-admin", wallet, revoke_requested=lambda: True)
            assert result == operator.desktop_revoked and authority.read().revision == mark.revision + 1
            assert operator.operate(system, state, "login", wallet) == 2
            report["checks"].append("early admin revocation confirmed; subsequent login denied")
        assert operator.bind_system(system) == binding
        report["status"] = "passed"
    finally:
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("system", "fixtures", "output"):
        parser.add_argument("--" + arg, required=True, type=Path)
    args = parser.parse_args()
    os.environ.setdefault("XOS_QMP_TRANSPORT", "pipe")
    run(args.system.resolve(), args.fixtures.resolve(), args.output.resolve())
