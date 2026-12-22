#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Install standalone XPKs, run both shells after cold boots, remove and recheck."""
import argparse
from contextlib import closing
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

here = Path(__file__).resolve().parent
root = here.parents[2]
sys.path[:0] = [str(root / "scripts"), str(root / "tests")]
from boot_smoke import Guest
from make_work_disk import create_fat32
from process_smoke import command, resources
from task_smoke import send_bytes
from xypm_format import load_json, require, sha_file, verify_package
from xypm_image import Disk, query_image

profile = load_json(here / "profile.json")
sentinel = b"local ports: user file\n"
phases = ("install", "xsh", "dash", "remove", "absent")


def save(path, data):
    path.write_text(json.dumps(data, sort_keys=True, indent=2) + "\n")


def import_test_files(fat, args, tmp):
    for tool in ("xypm", "dash"):
        fat.command("import", "/usr/bin/" + tool, getattr(args, tool))
    source = Path(tmp) / "note"
    source.write_bytes(sentinel)
    fat.command("import", "/user.txt", source)


def prepare(disk, args, packages):
    create_fat32(disk, 512)
    with tempfile.TemporaryDirectory() as tmp, Disk(disk, tmp) as fat:
        for path in ("/usr", "/usr/bin", "/packages"):
            fat.command("mkdir", path)
        import_test_files(fat, args, tmp)
        for index, package in enumerate(packages):
            fat.command("import", f"/packages/p{index}.xpk", package)
        fat.command("sync")


def xsh(guest, line, status=0, markers=()):
    output = command(guest, "exec-file " + line, b"xsh> ", timeout=240)
    require(re.findall(rb"\[wait\] pid=\d+ kind=exited code=(\d+)", output)
            == [str(status).encode()], repr(output))
    for marker in markers:
        require(marker.encode() in output.split(b"\n", 1)[1], repr(output))
    return output


def verify_disk(disk, archives, present):
    expected = {a["manifest"]["id"]: a["sha256"] for a in archives} if present else {}
    records = query_image(disk, profile, require_initialized=True)["packages"]
    require({r["id"]: r["sha256"] for r in records} == expected, "installed identities differ")
    count = query_image(disk, profile, "verify-installed", require_initialized=True)["files"]
    expected_files = sum(a["payload_files"] for a in archives) if present else 0
    require(count == expected_files, "unexpected ownership count")
    with tempfile.TemporaryDirectory() as tmp, Disk(disk, tmp, read_only=True) as fat:
        require(fat.export("/user.txt").read_bytes() == sentinel, "changed user file")
        if not present:
            for archive in archives:
                for item in archive["manifest"]["files"]:
                    require(fat.info("/" + item["path"]) is None, "still present: " + item["path"])
    return count


def exercise_phase(phase, guest, archives, ports):
    if phase in ("xsh", "dash"):
        from cases import exercise
        return exercise(phase, guest, ports, xsh)
    for index, archive in enumerate(archives):
        manifest = archive["manifest"]
        name, digest = manifest["id"], archive["sha256"]
        print(phase, name, flush=True)
        if phase == "absent":
            xsh(guest, "/usr/bin/xypm info " + name, 1, ["package not installed"])
            continue
        if phase == "install":
            arguments = f"install /packages/p{index}.xpk --sha256 {digest}"
        else:
            xsh(guest, "/usr/bin/xypm info " + name, 0, [
                "id: " + name, "version: " + manifest["upstream_version"],
                "revision: " + str(manifest["revision"]), "profile: " + profile["id"],
                "sha256: " + digest])
            arguments = "remove " + name
        output = command(guest, "maint-run /usr/bin/xypm " + arguments, b"xsh> ", timeout=1200)
        for marker in (f"xypm: {phase} {name} committed", "committed transaction cleaned",
                       "maintenance: completed"):
            require(marker.encode() in output, repr(output))
    return len(archives)


def run(phase, args, packages, archives, identity, disk):
    folder = args.output
    if phase == "install":
        folder.mkdir(parents=True, exist_ok=False)
        save(folder / "inputs.json", identity)
        prepare(disk, args, packages)
    else:
        require(load_json(folder / "inputs.json") == identity, "test inputs changed")
        previous = phases[phases.index(phase) - 1]
        if phase == "xsh" and args.phase == "offline":
            previous = "offline"
        require(load_json(folder / (previous + ".json"))["status"] == "passed",
                "prior phase incomplete")
        verify_disk(disk, archives, phase != "absent")
    if phase in ("xsh", "dash"):
        from cases import fixtures
        fixtures(phase, disk, args.ports)
    path = folder / (phase + ".json")
    require(not path.exists(), "use a new output directory")
    with closing(Guest(args.image, phase, iso=True, work_disk=disk, qmp_enabled=False,
                       log_dir=folder)) as guest:
        guest.expect(b"xos64> ", timeout=90)
        require(("build=" + identity["system_build"]).encode() in guest.output,
                "wrong booted system")
        send_bytes(guest, b"run\r")
        guest.expect_supervisor(trace=True, timeout=90)
        command(guest, "demo quiet", b"demo tasks")
        command(guest, "audio stop", b"xsh> ")
        baseline = resources(guest)
        start = len(guest.output)
        checks = exercise_phase(phase, guest, archives, args.ports)
        command(guest, "sync", b"[files] sync=ok", timeout=120)
        after = resources(guest)
        require(after == baseline, f"resources: {baseline} -> {after}")
        require(b"event=fault" not in guest.output[start:], "fault during application test")
    result = {"phase": phase, "checks": checks, "resources_before": baseline,
              "resources_after": after, "verified_files": verify_disk(
                  disk, archives, phase not in ("remove", "absent"))}
    if phase in ("xsh", "dash"):
        from cases import check_files
        result["files"] = check_files(phase, disk, args.ports)
    if phase == "absent":
        from cases import check_files
        for shell in ("xsh", "dash"):
            require(check_files(shell, disk, args.ports) == load_json(folder / (shell + ".json"))["files"],
                    "changed user output after removal: " + shell)
        result["user_outputs_verified"] = True
    result["status"] = "passed"
    save(path, result)
    print("passed", phase, result["verified_files"], "files", flush=True)


def offline(args, packages, archives, identity):
    """Install a complete selection with host xypm, then exercise that disk in both shells."""
    from batch import install

    folder = args.output
    folder.mkdir(parents=True, exist_ok=False)
    save(folder / "inputs.json", identity)
    with tempfile.TemporaryDirectory(prefix="local_ports_") as tmp:
        disk = Path(tmp) / "work.img"
        install(argparse.Namespace(image=None, output_image=disk), list(zip(packages, archives)))
        with Disk(disk, tmp) as fat:
            for path in ("/user.txt", "/usr/bin/xypm", "/usr/bin/dash"):
                require(fat.info(path) is None, "test file would replace package contents: " + path)
            import_test_files(fat, args, tmp)
            fat.command("sync")
        count = verify_disk(disk, archives, True)
        save(folder / "offline.json", {"phase": "offline", "status": "passed",
                                       "verified_files": count, "packages": len(archives)})
        for phase in ("xsh", "dash"):
            run(phase, args, packages, archives, identity, disk)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("image", "xypm", "dash", "packages", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--phase", choices=phases + ("all", "offline"), default="all",
                        help="offline uses host xypm then cold-boots xsh and dash on the same disk")
    parser.add_argument("ports", nargs="+")
    args = parser.parse_args()
    require(len(set(args.ports)) == len(args.ports), "duplicate port")
    packages, archives = [], []
    for name in args.ports:
        require(re.fullmatch("[a-z][a-z0-9_]*", name), "invalid port name")
        port = load_json(here.parent / name / "port.json")
        package = port["package"]
        filename = f"{package['id']}-{port['upstream_version']}.xpk"
        path = args.packages / name / filename
        archive = verify_package(path, profile, package["xpk_sha256"])
        require(archive["manifest"]["id"] == package["id"] and
                archive["manifest"]["upstream_version"] == port["upstream_version"],
                "package identity differs from port")
        packages.append(path)
        archives.append(archive)
    system = json.loads(args.image.with_name("manifest.json").read_text())
    image_sha = sha_file(args.image)
    require(system["artifacts"][args.image.name]["sha256"] == image_sha, "ISO digest mismatch")
    identity = {"system_build": system["build_id"], "image_sha256": image_sha,
                "dash_sha256": sha_file(args.dash), "xypm_sha256": sha_file(args.xypm),
                "qemu": subprocess.check_output(["qemu-system-x86_64", "--version"],
                                                text=True).splitlines()[0],
                "profile": profile["id"], "profile_sha256": sha_file(here / "profile.json"),
                "ports": args.ports, "packages": [
                    {"id": a["manifest"]["id"], "sha256": a["sha256"], "bytes": a["archive_size"]}
                    for a in archives]}
    if args.phase == "offline":
        offline(args, packages, archives, identity)
    elif args.phase == "all":
        # Only serial transcripts and small JSON records survive a complete run.
        with tempfile.TemporaryDirectory(prefix="local_ports_") as tmp:
            for phase in phases:
                run(phase, args, packages, archives, identity, Path(tmp) / "work.img")
    else:
        run(args.phase, args, packages, archives, identity, args.output / "work.img")


if __name__ == "__main__":
    main()
