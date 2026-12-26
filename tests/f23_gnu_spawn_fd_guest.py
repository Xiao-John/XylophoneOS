#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Qualify the GNU descriptor handoff through ordinary static or approved shared posix_spawn."""
import argparse
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "scripts"), str(ROOT / "tests")]

from boot_smoke import Guest
from build_dynamic_program import inspect_native_sdk
from f22_file_pager_guest import assert_reclaimed, sample
from make_work_disk import create_fat32
from process_smoke import command
from sdk_receipt import verify_sdk
from shell_launch_support import bind_system, relative_file, sha
from task_smoke import send_bytes
from work_disk import transfer
from xypm_sdk_profile import elf_sections, inspect_sdk, require_stdio_marker

SOURCE = ROOT / "tests/fixtures/f23_gnu_spawn_fd/spawn_fd.c"
STATIC = "/bin/gnu_spawn_fd"
LEGACY = "/bin/gnu_spawn_fd_legacy"
LAUNCHER = "/usr/bin/dynamic-run"
DATA = "/data/f23_spawn_fd"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_bound(path, inputs, expected=None):
    path = path.resolve(strict=True)
    digest = sha(path)
    require(expected is None or digest == expected, f"SHA-256 differs: {path}")
    require(inputs.setdefault(path, digest) == digest, f"input changed: {path}")
    return digest


def manifest(path, inputs):
    read_bound(path, inputs)
    return json.loads(path.read_bytes())


def capacity(sdk, inputs):
    return manifest(sdk / "manifest.json", inputs)["resource_capacity"]["descriptors"]


def static_fixture(args, output, inputs):
    sdk = args.glibc_sdk.resolve(strict=True)
    limit = capacity(sdk, inputs)
    binding = inspect_sdk("glibc", sdk, features=("stdio_transfer",))["binding"]
    profile, image = output / "profile.json", output / "spawn_fd.elf"
    invocations = (
        [ROOT / "scripts/create_xypm_profile.py", "create", "--runtime-family", "glibc",
         "--sdk-build", sdk, "--id", "xos-x86_64-glibc-f23-spawn-fd",
         "--feature", "stdio_transfer", "--output", profile],
        [ROOT / "scripts/build_glibc_program.py", "--sdk", sdk / "sysroot",
         "--profile", profile, "--stdio-transfer", "--source", SOURCE, "--output", image],
    )
    for index, invocation in enumerate(invocations):
        with (output / f"static_build_{index}.log").open("w") as log:
            subprocess.run([sys.executable, *map(str, invocation)], cwd=ROOT,
                           check=True, stdout=log, stderr=subprocess.STDOUT)
    receipt = manifest(output / "spawn_fd.elf.build/manifest.json", inputs)
    require(receipt["status"] == "static_program_linked" and
            receipt["sdk_manifest_sha256"] == binding["sdk_manifest_sha256"] and
            receipt["sources"] == {str(SOURCE): read_bound(SOURCE, inputs)},
            "static program compilation differs from the bound fixture and SDK")
    read_bound(profile, inputs)
    read_bound(image, inputs, receipt["elf_sha256"])
    return {STATIC: image}, STATIC, limit, binding


def shared_fixture(args, system, inputs):
    staged = manifest(args.dynamic_stage / "manifest.json", inputs)
    controller = manifest(args.dynamic_launcher / "receipt.json", inputs)
    runtime = manifest(args.dynamic_runtime / "manifest.json", inputs)
    sdk = args.dynamic_runtime / "sdk_snapshot"
    limit = capacity(sdk, inputs)
    binding = inspect_sdk("glibc", sdk)["binding"]
    require(runtime["status"] == "public_runtime_built_not_run" and runtime["public_startup"] and
            staged["status"] == controller["status"] == "built_not_run" and staged["public_startup"] and
            staged["native_abi"] == runtime["native_abi"] and
            not staged.get("online_libraries") and not staged.get("file_paged_main"),
            "select the approved public GNU startup-only composition")
    require(binding == runtime["sdk_binding"] == staged["sdk_binding"] == controller["c_sdk_binding"] and
            binding == inspect_sdk("glibc", args.dynamic_launcher / "sdk_snapshot")["binding"] and
            staged["native_sdk_binding"] == inspect_native_sdk(args.system / "sdk") and
            controller["native_sdk_binding"] == verify_sdk(args.system / "sdk", system) and
            controller["native_system_build_id"] == system["build_id"],
            "launcher, program and runtime use different SDK or system bindings")
    read_bound(args.system / "manifest.json", inputs, controller["native_system_manifest_sha256"])
    for name, expected in controller["sources"].items():
        read_bound(relative_file(args.launcher_source, name), inputs, expected)
    for name, expected in runtime["artifacts"].items():
        read_bound(relative_file(args.dynamic_runtime, name), inputs, expected)
    for path, expected in staged["inputs"].items():
        read_bound(Path(path), inputs, expected)
    fixture_hashes = [expected for path, expected in staged["inputs"].items()
                      if Path(path).parts[-4:] == SOURCE.parts[-4:]]
    require(fixture_hashes == [read_bound(SOURCE, inputs)], "approved main is not this C fixture")
    for name, expected in controller["artifacts"].items():
        read_bound(relative_file(args.dynamic_launcher, name), inputs, expected)

    roots = controller["approved_generations"]
    generation = staged["generation"]
    require(len(roots) == 1 and all(generation[field] == roots[0][key]
            for field, key in (("id", "id"), ("sha256", "sha256"), ("guest", "manifest"))),
            "the exact fixture generation must be approved")
    files = {name: relative_file(args.dynamic_stage, entry["local"])
             for name, entry in staged["files"].items()}
    for name, source in files.items():
        read_bound(source, inputs, staged["files"][name]["sha256"])
    files[generation["guest"]] = relative_file(args.dynamic_stage, generation["local"])
    read_bound(files[generation["guest"]], inputs, generation["sha256"])
    files[LAUNCHER] = relative_file(args.dynamic_launcher, "dynamic-run.elf")
    main = roots[0]["main"]
    require(main in files, "approved GNU main is missing")
    return files, main, limit, binding


def install_legacy(args, files, inputs):
    read_bound(args.legacy_target, inputs, args.legacy_target_sha256)
    data = args.legacy_target.read_bytes()
    require_stdio_marker(data, str(args.legacy_target))
    require(struct.unpack_from("<HH", data, 16) == (2, 62), "legacy target must be x86-64 ET_EXEC")
    sections = elf_sections(data, str(args.legacy_target))
    names_index = struct.unpack_from("<H", data, 62)[0]
    start, size = sections[names_index][4:6]
    names = data[start:start + size]
    require(not any(names[section[0]:].split(b"\0", 1)[0] == b".xos.fd" for section in sections),
            "legacy target already advertises the new GNU FD capacity")
    files[LEGACY] = args.legacy_target


def run_guest(iso, output, files, line, limit, legacy, shared, report):
    with TemporaryDirectory(prefix="f23_spawn_fd_", dir=output) as scratch:
        disk = Path(scratch) / "work.img"
        create_fat32(disk, 512)
        parents = sorted({str(parent) for path in files for parent in Path(path).parents
                          if str(parent) != "/"}, key=lambda path: (path.count("/"), path))
        for directory in parents:
            transfer(disk, "mkdir", directory)
        for name, source in files.items():
            require(re.fullmatch(r"/[A-Za-z0-9_./+\-]+", name) and
                    not any(part in ("", ".", "..") for part in name[1:].split("/")), "invalid guest path")
            transfer(disk, "import", name, source)

        guest = Guest(iso, "f23_gnu_spawn_fd", work_disk=disk, iso=True,
                      qmp_enabled=False, log_dir=output)
        try:
            qemu = guest.command[0]
            report["qemu"] = {"sha256": sha(qemu),
                              "version": subprocess.check_output([qemu, "--version"], text=True,
                                                                 timeout=10).splitlines()[0]}
            guest.expect(b"xos64> ", timeout=60)
            send_bytes(guest, b"run\r")
            guest.expect_supervisor(trace=True, timeout=60)
            command(guest, "demo quiet", b"demo tasks")
            command(guest, "audio stop", b"xsh> ")
            baseline = sample(guest)
            report["baseline"] = baseline
            captured = command(guest, line, b"xsh> ", timeout=150)
            report["program_output"] = captured.decode(errors="replace")
            markers = [b"GNU_SPAWN_FD_PACKING error=E2BIG"]
            if legacy:
                markers[:0] = [
                    b"GNU_SPAWN_FD_LEGACY rows=32 limit_rejection=ENOTSUP",
                    b"GNU_SPAWN_FD_LEGACY_SPARSE fd_rejection=ENOTSUP object_rejection=ENOTSUP",
                ]
            for rows, mixed in ((32, 1), (33, 1), (limit, 0)):
                markers.append(f"GNU_SPAWN_FD_PASS rows={rows} high={limit - 1} mixed={mixed}".encode())
            markers.append(b"GNU_SPAWN_FD_OK")
            require(re.findall(rb"GNU_SPAWN_FD_(?:LEGACY|PACKING|PASS|OK)[^\r\n]*", captured) == markers and
                    b"GNU_SPAWN_FD_FAIL" not in captured, captured[-6000:])
            outcome = (rb"DYNAMIC_RUN_EXIT slot=0 generation=\d+ pid=\d+ outcome=1 code=(-?\d+)"
                       if shared else rb"\[wait\] pid=\d+ kind=exited code=(-?\d+)")
            require(re.findall(outcome, captured) == [b"0"], captured[-6000:])
            report["reclaimed"] = assert_reclaimed(guest, baseline)
        finally:
            guest.close()
            (output / "serial.log").write_bytes(guest.output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("system", "system-source", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--glibc-sdk", type=Path)
    mode.add_argument("--dynamic-stage", type=Path)
    for name in ("dynamic-runtime", "dynamic-launcher", "launcher-source", "legacy-target"):
        parser.add_argument("--" + name, type=Path)
    parser.add_argument("--legacy-target-sha256")
    args = parser.parse_args()
    shared = args.dynamic_stage is not None
    dynamic_inputs = (args.dynamic_runtime, args.dynamic_launcher, args.launcher_source)
    if shared != all(dynamic_inputs) or (not shared and any(dynamic_inputs)):
        parser.error("shared mode requires --dynamic-runtime, --dynamic-launcher and --launcher-source")
    if (bool(args.legacy_target) != bool(args.legacy_target_sha256) or
            args.legacy_target and (shared or not re.fullmatch(r"[a-f0-9]{64}", args.legacy_target_sha256))):
        parser.error("legacy qualification requires static mode, --legacy-target and --legacy-target-sha256")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    inputs = {}
    report = {"status": "failed", "mode": "approved_shared" if shared else "static",
              "legacy_target": str(args.legacy_target) if args.legacy_target else None}
    try:
        for path in (SOURCE, Path(__file__)):
            read_bound(path, inputs)
        system = bind_system(args.system, args.system_source)
        require(not system.get("vm1_probe"), "select an ordinary native system build")
        read_bound(args.system / "manifest.json", inputs)
        iso = relative_file(args.system, "xos-install.iso")
        read_bound(iso, inputs, system["artifacts"]["xos-install.iso"]["sha256"])
        if shared:
            files, main, limit, binding = shared_fixture(args, system, inputs)
        else:
            files, main, limit, binding = static_fixture(args, output, inputs)
        require(limit in (256, 512) and system["resource_capacity"]["descriptors"] == limit,
                "system and GNU SDK descriptor profiles must match at 256 or 512")
        if args.legacy_target:
            install_legacy(args, files, inputs)
        line = f"{'dynamic-run 0 ' if shared else ''}{main} parent {limit}"
        if args.legacy_target:
            line += f" {LEGACY}"
        fixture_file = output / "file_seed"
        fixture_file.write_bytes(b"ABCDE")
        files[DATA] = fixture_file
        report.update(system_build_id=system["build_id"], sdk_binding=binding,
                      descriptor_capacity=limit, command=line,
                      installed={path: read_bound(source, inputs) for path, source in files.items()})
        run_guest(iso, output, files, line, limit, args.legacy_target is not None, shared, report)
        for path, expected in list(inputs.items()):
            read_bound(path, inputs, expected)
        require(bind_system(args.system, args.system_source) == system, "system changed during the guest")
        report["status"] = "passed"
    finally:
        report["inputs"] = {str(path): digest for path, digest in inputs.items()}
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
