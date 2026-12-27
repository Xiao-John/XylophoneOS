#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Extract the local XEW zip with macOS ditto and run the relocated application."""

import argparse
import filecmp
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
import tempfile

import aarch64_native_smoke as native
import package_xew as package
from aarch64_native_smoke import require, sha256, xsh
from shell_launch_support import write_report
from xew_agent_checks import child_output, proof
from xew_console_checks import terminal
from xew_macos_smoke import binding, session


def run(output, report):
    report["system"] = binding()
    report["runner"] = sha256(Path(__file__))
    report["packager"] = sha256(Path(package.__file__))
    files = package.inventory()
    package.verify_archive(package.archive, files)
    report.update(archive=sha256(package.archive), archive_bytes=package.archive.stat().st_size,
                  members=len(files), unpacked_bytes=sum(map(len, files.values())))
    with tempfile.TemporaryDirectory(prefix="xew_install_") as folder:
        scratch = Path(folder)
        copy = scratch / "again.zip"
        package.write_archive(copy, files)
        require(sha256(copy) == report["archive"], "nondeterministic package")
        location = scratch / "独立 XOS 工具"
        subprocess.run(["/usr/bin/ditto", "-x", "-k", copy, location], check=True, timeout=60)
        bundle = location / package.bundle_name
        installed = bundle / "xew"
        guest = bundle / "xew_guest"
        require(os.access(installed, os.X_OK) and sha256(installed) == report["system"]["binary"],
                "CLI changed or lost executable mode")
        subprocess.run(["codesign", "--verify", "--strict", installed], check=True)
        subprocess.run(["shasum", "-a", "256", "-c", "SHA256SUMS"], cwd=bundle,
                       stdout=subprocess.DEVNULL, check=True, timeout=45)
        profile = json.loads((bundle / "profile.json").read_text())
        system = report["system"]
        require(profile == {"version": 1, "profile": system["profile"], "build_id": system["build_id"],
                            "work_bytes": 512 << 20, "work_template_sha256": system["disk_template"],
                            "guest_manifest_sha256": system["manifest"], "host_manifest_sha256": system["host_manifest"],
                            "signature": "ad_hoc"}, "package identity mismatch")
        require({"LICENSE", "NOTICE", "licenses/mit_legacy.txt", "licenses/apache_2_0_legacy.txt",
                 "licenses/legacy_mit_files.json", "licenses/mitnc_exceptions.json",
                 "licenses/fatfs.txt"} <= files.keys(), "missing package notices")
        require(not any(Path(path).name in {"machine.id", "efi.store", "work.img", "last_exit.json"}
                        for path in files), "shipped instance data")
        require(native.verify_sdk(guest / "sdk")["build_id"] == report["system"]["build_id"], "SDK mismatch")
        require(not (guest / "work_template.img").exists(), "raw template shipped")
        env = {k: v for k, v in os.environ.items() if not k.startswith("XEW_")}
        instance = scratch / "new instance"
        env["XEW_INSTANCE"] = str(instance)
        runtime = dict(env, PATH="/usr/bin:/bin:/usr/sbin:/sbin")

        def cli(*args, rc=0, error=None, data=b""):
            p = subprocess.run([installed, *args], env=runtime, cwd=scratch, capture_output=True,
                               input=data, timeout=35)
            require(p.returncode == rc and (not p.stderr if error is None else error in p.stderr),
                    f"relocated {args[0]} rc={p.returncode} stderr={p.stderr[-512:]!r}")
            return p.stdout

        def passed(name):
            report["checks"].append({"name": name, "status": "passed"})
            print(f"[xew-package] {name} PASS", flush=True)

        passed("reproducible_zip_inventory_signature_and_sdk")
        seed = guest / "work_template.seed"
        original = seed.read_bytes()
        for damaged in (bytes([original[0] ^ 1]) + original[1:], original[:-1]):
            seed.write_bytes(damaged)
            cli("ping", rc=1, error=b"invalid_config")
            require(not instance.exists(), "invalid seed published an instance")
        seed.unlink()
        seed.symlink_to(guest / "user_hello.elf")
        cli("ping", rc=1, error=b"missing_image")
        require(not instance.exists(), "linked seed published an instance")
        seed.unlink()
        seed.write_bytes(original)
        # A sparse file with a nonzero tail cannot be represented by the seed.
        tail = scratch / "late.img"
        with tail.open("wb") as stream:
            stream.seek(package.disk_size - 1)
            stream.write(b"X")
        try:
            package.compact_disk(tail, "unused")
        except ValueError as error:
            require("outside" in str(error), f"wrong tail rejection: {error}")
        else:
            raise AssertionError("lost data outside the seed")
        passed("corrupted_short_linked_seed_and_nonzero_tail_rejected")
        require(cli("ping") == b"pong\n", "first command")
        disk = instance / "work.img"
        report.update(logical_bytes=disk.stat().st_size, allocated_bytes=disk.stat().st_blocks * 512,
                      restored_sha256=sha256(disk))
        require(report["logical_bytes"] == package.disk_size and report["allocated_bytes"] <= 8 << 20 and
                report["restored_sha256"] == report["system"]["disk_template"] and
                filecmp.cmp(disk, package.system / "work_template.img", shallow=False), "raw disk mismatch")
        passed("first_run_sparse_and_exact_work_disk")
        # Only the copied SDK, this example and the external compiler are used.
        probe = scratch / "probe.elf"
        subprocess.run([sys.executable, guest / "sdk/xos_cxx.py", bundle / "examples/command_probe.cpp",
                        "-o", probe], cwd=scratch, env=env, timeout=90, check=True)
        report["probe"] = sha256(probe)
        copied = scratch / "cat.elf"
        subprocess.run([sys.executable, guest / "sdk/xos_cxx.py", bundle / "examples/cat.cpp",
                        "-o", copied], cwd=scratch, env=env, timeout=90, check=True)
        require(sha256(copied) == sha256(guest / "user_cat.elf") == system["cat"],
                "SDK example differs from the packaged binary")
        sample = bytes(range(256)) * 240
        ready = cli("start")
        try:
            require(re.fullmatch(rb"state=running generation=[0-9A-F-]{36} pid=\d+ activity=idle\n", ready),
                    f"background service not ready: {ready!r}")
            require(cli("status") == ready and report["system"]["build_id"].encode() in cli("query"),
                    "unexpected resident identity")
            require(cli("exec", "hello") == b"hello from file\n", "preinstalled hello")
            require(b"arg[1]=from archive\n" in cli("exec", "demo", "from archive", rc=42,
                                                    error=b"[demo] stderr=valid"), "preinstalled demo")
            cli("import", probe, "probe")
            require(cli("exec", "probe", "normal") == child_output, "user program failed")
            report["terminals"] = []
            with terminal(runtime, output, report["terminals"], "relocated_attach",
                          executable=installed, cwd=scratch, bare=True) as shell:
                shell.expect(b"xsh> ")
                shell.command("cat /xew/proof.txt", proof.rstrip())
                require(cli("status") == ready.replace(b"activity=idle", b"activity=console"),
                        "relocated CLI did not attach to the original VM")
            require(cli("status") == ready.replace(b"activity=idle", b"activity=detached"),
                    "terminal detach restarted the VM")
            require(cli("exec", "-i", "cat", data=sample) == sample and cli("status") == ready,
                    "relocated stdin command after Xsh handoff")
            passed("relocated_resident_terminal_handoff")
            cli("import", copied, "mycat")
            require(cli("exec", "-i", "mycat", data=sample) == sample and
                    cli("exec", "mycat", data=sample) == b"", "rebuilt filter did not honor stdin mode")
            passed("relocated_sdk_stdin_filter_and_default_eof")
            require(b"sync=confirmed" in cli("stop"), "missing shutdown ack")
        finally:
            subprocess.run([installed, "stop", "--force"], cwd=scratch, env=runtime,
                           stdin=subprocess.DEVNULL, capture_output=True, timeout=15)
        require(b"mode=resident reason=agent_stop sync=confirmed" in cli("last-exit"), "exit record")
        target = scratch / "read back.txt"
        cli("export", "proof.txt", target)
        require(target.read_bytes() == proof, "program file after cold boot")
        passed("relocated_sdk_command_import_export_and_reboot")
        # Move the entire installation after first use. The instance must
        # survive independently of the template and the old install path.
        managed = [instance / name for name in ("machine.id", "efi.store", "work.img")]
        identity = [path.stat().st_ino for path in managed]
        bundle = bundle.rename(scratch / "移动后的 XEW")
        installed = bundle / "xew"
        seed = bundle / "xew_guest/work_template.seed"
        saved = seed.rename(scratch / "unused.seed")
        try:
            require(cli("exec", "hello") == b"hello from file\n", "existing instance required a new seed")
            require(cli("exec", "-i", "mycat", data=sample) == sample, "cold filter after relocation")
            require([path.stat().st_ino for path in managed] == identity, "existing instance replaced")
        finally:
            saved.rename(seed)
        passed("moved_install_reuses_existing_instance_without_seed")
        with session(output, report, runtime, "relocated", executable=installed, cwd=scratch) as (guest_vm, _):
            xsh(guest_vm, "cat /xew/proof.txt", proof)
            xsh(guest_vm, "sync", b"[files] sync=ok")
        passed("relocated_xsh_cold_readback")
        require(all((bundle / name).read_bytes() == data for name, data in files.items()), "bundle input mutated")
    require(binding() == report["system"] and sha256(package.archive) == report["archive"] and
            sha256(Path(__file__)) == report["runner"] and sha256(Path(package.__file__)) == report["packager"],
            "package inputs changed")
    report["status"] = "passed"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if (platform.system(), platform.machine()) != ("Darwin", "arm64"):
        parser.error("expected Apple Silicon")
    output = args.output.resolve() if args.output else Path(tempfile.mkdtemp(prefix="package_checks_", dir=package.system))
    output.mkdir(parents=True, exist_ok=True)
    if any(output.iterdir()):
        parser.error("use a fresh output directory")
    print(f"[xew-package] receipts: {output}", flush=True)
    report = {"status": "failed", "boots": [], "checks": []}
    try:
        run(output, report)
    except (Exception, KeyboardInterrupt) as error:
        report["error"] = str(error)
        raise
    finally:
        write_report(output / "report.json", report)


if __name__ == "__main__":
    main()
