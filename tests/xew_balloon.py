#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Verify balloon ACKs, page accounting and sleep on a signed Apple VZ bundle."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time

from aarch64_native_smoke import require, sha256
from build_xew import root, system
from xew_macos_smoke import binding


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    source = root / "tests/fixtures/xew/balloon.cpp"
    archive = root / "build/xew_apple_silicon.zip"
    report = dict(system=binding(), archive=sha256(archive), runner=sha256(Path(__file__)),
                  source=sha256(source), cycles=[])
    with tempfile.TemporaryDirectory() as tmp:
        scratch = Path(tmp)
        subprocess.run(["ditto", "-x", "-k", archive, scratch], check=True)
        bundle = scratch / "xew_apple_silicon"
        subprocess.run(["shasum", "-a", "256", "-c", "SHA256SUMS"], cwd=bundle,
                       check=True, stdout=subprocess.DEVNULL)
        host = bundle / "xew"
        subprocess.run(["codesign", "--verify", "--strict", host], check=True)
        guest = bundle / "xew_guest"
        probe = scratch / "probe.elf"
        subprocess.run(["python3", guest / "sdk/xos_cxx.py", source, "-o", probe], check=True)
        report["elf"] = sha256(probe)
        env = {k: v for k, v in os.environ.items() if not k.startswith("XEW_")}
        env.update(XEW_INSTANCE=str(scratch / "vm"), XEW_MEMORY_MIB="6144", XEW_IDLE_SECONDS="0")

        def run(*command, rc=0):
            p = subprocess.run([host, *command], env=env, capture_output=True, timeout=55)
            require(p.returncode == rc, f"{command}: {p.stdout!r} {p.stderr!r}")
            return p.stdout.decode().strip()

        def memory(*args):
            row = dict(kv.split("=") for kv in run("memory", *args).split())
            require(row.pop("balloon") == "on", "missing balloon")
            return {k: int(v) for k, v in row.items()}

        def sleep():
            end = time.monotonic() + 12
            while time.monotonic() < end:
                if run("status").startswith("state=asleep "):
                    return
                time.sleep(.1)
            raise AssertionError("balloon sleep timeout")

        try:
            ready = run("start")
            run("import", probe, "probe")
            run("memory", "511", rc=2)
            run("memory", "6145", rc=1)
            require(memory()["memory_mib"] == 6144, "invalid target changed VM")
            last = 6144
            for target in (6143, 6144, 512, 6144, 512, 1025, 6144):
                before = time.monotonic_ns()
                row = memory(str(target))
                row["host_ns"] = time.monotonic_ns() - before
                require(row["memory_mib"] == row["working_mib"] == target and
                        row["loan_pages"] == (6144 - target) * 256 and
                        row["free_after"] - row["free_before"] == (target - last) * 256, "page mismatch")
                report["cycles"].append(row)
                last = target
                require(run("exec", "probe") == "memory pass" and run("status") == ready, "probe failed")
            require(report["cycles"][0]["free_before"] == report["cycles"][-1]["free_after"], "page leak")
            require("sync=confirmed" in run("stop"), "failed stop")
            env.update(XEW_IDLE_SECONDS="1", XEW_IDLE_MEMORY_MIB="640")
            ready = run("start")
            memory("2048")
            sleep()
            report["asleep"] = memory()
            require(report["asleep"]["memory_mib"] == 640 and run("status").startswith("state=asleep "), "sleep")
            require(run("exec", "probe") == "memory pass" and run("status") == ready, "automatic wake")
            report["awake"] = memory()
            require(report["awake"]["memory_mib"] == 2048, "wrong restored target")
            sleep()
            run("pause")
            run("resume")
            require(memory()["memory_mib"] == 2048, "manual wake")
            require("sync=confirmed" in run("stop"), "manual stop")
            (guest / "balloon_v1").unlink()
            run("start")
            require("balloon=off" in run("memory"), "unpaired marker")
            run("memory", "512", rc=1)
            require(run("exec", "hello") == "hello from file" and "sync=confirmed" in run("stop"), "fallback")
            report["status"] = "passed"
        finally:
            subprocess.run([host, "stop", "--force"], env=env, capture_output=True, timeout=15)
    require(report["system"] == binding() and report["archive"] == sha256(archive), "inputs changed")
    args.output.write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
