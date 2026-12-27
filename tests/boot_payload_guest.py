#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Install PC payloads from real dual-ISA EFI media and check the offline work volume."""

import argparse
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

from boot_manager_smoke import bm, create_fat32, guest, sha256, snapshot
from make_boot_disk import REFERENCE_PATH
from shell_launch_support import bind_tool
from work_disk import transfer
from xypm_image import Disk
import xos_bundle as xb

ROOT = Path(__file__).resolve().parents[1]
ARCHES = ("x86_64", "aarch64")
MODES = {"direct": "direct", "grub": "grub_efi"}
RELEASED = "[files] boot installer released maintenance session"
INCOMPLETE = "[files] boot installation incomplete"
STATUS = [b"maint-status\r", "maintenance: owner=0 worker=0 error=0", "xsh> "]
SYNC = [b"sync\r", "[files] sync=ok", "xsh> "]
DASH = "/usr/bin/dash"
PROBE = "/usr/bin/probe"


def require(ok, message):
    if not ok:
        raise ValueError(message)


def reference(data):
    path = REFERENCE_PATH.encode("ascii")
    return struct.pack("<8sIIQII32s64s", b"XOSBREF1", 1, 128, len(data), len(path), 0,
                       bytes.fromhex(bm.digest(data)), path)


def fresh_disk(folder, name, seed=None):
    disk = folder / (name + ".img")
    create_fat32(disk, 512)
    if seed:
        path, data = seed
        for parent in reversed(Path(path).parents):
            if str(parent) != "/":
                transfer(disk, "mkdir", str(parent))
        source = folder / (name + ".seed")
        source.write_bytes(data)
        transfer(disk, "import", path, source)
    return disk


def boot(folder, output, records, cases, name, package, mode, arch, disk, payload,
         actions, forbidden, expected):
    files, manifest = bm.verify(package)
    require(manifest["mode"] == mode and files.get("DASH.ELF") == payload, "wrong boot medium")
    for target in ARCHES:
        for slot, info in manifest["targets"][target]["slots"].items():
            bound = records[f"{target}_{slot}"]
            require(info["build_id"] == bound["build_id"] and info["sha256"] == bound["kernel"],
                    "slot differs from selected inputs")
    build = records[arch + "_A"]["build_id"]
    steps = [f"XOS GRUB {arch} slot A"] if mode == "grub" else []
    steps.extend(["[uefi] XOS UEFI loader starting", "[bootmgr] slot=A", "[uefi] exiting boot services",
                  f"arch={arch} build={build}", "[boot] event=runtime_checked bss=zero data=valid"])
    deny = ["BOOT_ERROR:", "[bootmgr] fallback", "boot installer unavailable", *forbidden]
    if arch == "x86_64" and payload is not None:
        steps.append(f"[boot] payload_bytes={len(payload)}")
    else:
        deny.extend(["[boot] payload_bytes=", RELEASED, "[files] dash installed bytes="])
    steps.append("[boot] result=ready stage=E04")
    steps.extend(["xos64> ", b"run\r"] if arch == "x86_64" else ["[virt] pl011 owner=el0"])
    log = output / (name + ".log")
    row = cases[name] = dict(status="failed", arch=arch, build_id=build, log=log.name,
                             image_sha256=manifest["sha256"], offline={})
    if payload is not None:
        row["module_sha256"] = bm.digest(payload)
    command = bm.launch(package, arch, disk, 1, None)
    row["serial_sha256"] = guest(command, [*steps, *actions], log, deny, timeout=30)
    require(sha256(log) == row["serial_sha256"] and bm.verify(package)[1] == manifest,
            f"{name}: serial or ESP changed")
    with Disk(disk, folder, read_only=True) as volume:
        for path, data in expected.items():
            if data is None:
                require(volume.info(path) is None, f"{name}: unexpected {path}")
                row["offline"][path] = "absent"
            else:
                found = volume.export(path).read_bytes()
                require(found == data, f"{name}: wrong bytes for {path}")
                row["offline"][path] = bm.digest(found)
    row["status"] = "passed"
    print(f"[boot-payload] {name} PASS", flush=True)
    return row


def exercise(inputs, rescue, output, folder, records, cases, dash):
    def pack(mode, data):
        module = folder / "module"
        module.write_bytes(data)
        package = folder / "medium"
        subprocess.run([sys.executable, ROOT / "scripts/boot_manager.py", "pack", "--inputs", inputs,
                        "--rescue-inputs", rescue, "--mode", mode, "--seconds", "0", "--dash", module,
                        "--output", package], check=True, stdout=subprocess.PIPE)
        return package

    def check(*args):
        return boot(folder, output, records, cases, *args)

    for mode, plain in MODES.items():
        package = pack(mode, dash)
        disk = fresh_disk(folder, mode)
        for phase, source in (("install", package), ("reboot", inputs / plain)):
            tag = f"XOS_{mode}_{phase}".upper()
            install = phase == "install"
            markers = [f"[files] dash installed bytes={len(dash)}", RELEASED] if install else []
            row = check(f"{mode}_pc_{phase}", source, mode, "x86_64", disk, dash if install else None,
                        [*markers, "xsh> ", b"demo quiet\r", "demo tasks", "xsh> ", *STATUS,
                         b"mkdir /usr/bin/ordinary\r", "[files] mkdir error=-16", "xsh> ",
                         b"exec boot_install\r", "boot installer requires a maintenance session",
                         "program exited with status 1", "xsh> ", b"type dash\r", "dash -> /usr/bin/dash",
                         "xsh> ", b"dash -i\r", "$ ", f"echo {tag}\r".encode(), f"\n{tag}\n", "$ ",
                         b"exit\r", "xsh> ", *SYNC], [INCOMPLETE, "maintenance: retained"],
                        {DASH: dash, "/usr/bin/ordinary": None})
            row.update(installed_sha256=row["offline"][DASH], shell_output=tag)
        check(mode + "_arm", package, mode, "aarch64", fresh_disk(folder, mode + "_arm"), dash,
              ["xsh> ", b"demo quiet\r", "demo tasks", "xsh> ", b"ls\r", "hello.elf size=", "xsh> ",
               b"exec-file hello.elf\r", "hello from file", "xsh> ", *SYNC],
              ["usr/ size=", INCOMPLETE], {"/usr": None})

    probe = (inputs / "x86_64/user_hello.image.elf").read_bytes()
    bundle = xb.build([(xb.TYPE_DASH, "dash", dash), (xb.TYPE_TOOL, "probe", probe)])
    package = pack("direct", bundle)
    disk = fresh_disk(folder, "bundle")
    for phase, action in (("first", "installed"), ("repeat", "already present")):
        check("bundle_" + phase, package, "direct", "x86_64", disk, bundle,
              [f"bundle {action}: {DASH}", f"bundle {action}: {PROBE}", "XOSBND1 bundle processed members=2",
               RELEASED, "xsh> ", *STATUS, b"exec-file /usr/bin/probe\r", "hello from file", "xsh> ", *SYNC],
              [INCOMPLETE], {DASH: dash, PROBE: probe})

    conflict = bytes([dash[0] ^ 1]) + dash[1:]
    denied = ["bundle installed:", "XOSBND1 bundle processed", "[files] dash installed bytes="]
    check("bundle_conflict", package, "direct", "x86_64", fresh_disk(folder, "conflict", (DASH, conflict)),
          bundle, [f"bundle conflict: {DASH} digest", INCOMPLETE, RELEASED, "xsh> ", *STATUS, *SYNC],
          denied, {DASH: conflict, PROBE: None})
    marker = "/var/lib/xypm/transaction"
    sentinel = b"pending recovery"
    check("recovery_first", package, "direct", "x86_64", fresh_disk(folder, "recovery", (marker, sentinel)),
          bundle, ["maintenance: persistent recovery required", "xsh> ", b"ls\r", "var/ size=", "xsh> ",
                   b"exec hello\r", "command blocked", "xsh> "],
          [*denied, RELEASED, INCOMPLETE, "[files] ready hello.elf"],
          {marker: sentinel, "/usr": None, "/hello.elf": None})

    bad = bytearray(bundle)
    bad[xb.HEADER_SIZE + xb.ENTRY_SIZE + 32] ^= 1
    check("bundle_bad_second_digest", pack("direct", bad), "direct", "x86_64", fresh_disk(folder, "bad"),
          bad, [f"bundle digest mismatch: {PROBE}", INCOMPLETE, RELEASED, "xsh> ", *STATUS, *SYNC],
          denied, {"/usr": None, "/var": None})

    descriptor = reference(dash)
    package = pack("direct", descriptor)
    for valid, data in ((True, dash), (False, conflict)):
        name = "reference_valid" if valid else "reference_changed"
        markers = ([f"boot payload source=file bytes={len(dash)}", f"dash installed bytes={len(dash)}"]
                   if valid else ["boot payload source rejected", INCOMPLETE])
        expected = {DASH: dash} if valid else {"/usr": None}
        check(name, package, "direct", "x86_64", fresh_disk(folder, name, (REFERENCE_PATH, data)),
              descriptor, [*markers, RELEASED, "xsh> ", *STATUS, *SYNC],
              [INCOMPLETE] if valid else denied, {REFERENCE_PATH: data, **expected})


def run(inputs, rescue, output):
    output.mkdir(parents=True, exist_ok=True)
    require(not any(output.iterdir()), "choose an empty evidence directory")
    rescues = {arch: rescue / arch for arch in ARCHES}
    records = snapshot(inputs, ARCHES, rescues)
    report = dict(status="failed", inputs=records, runner=sha256(Path(__file__)), cases={})
    try:
        sdk = inputs / "x86_64/sdk"
        receipt = output / "dash_receipt.json"
        subprocess.run([sys.executable, ROOT / "scripts/build_dash.py", "--sdk", sdk, "--receipt", receipt],
                       cwd=ROOT, check=True, stdout=subprocess.PIPE)
        binary, binding = bind_tool(receipt, "dash_c3", sdk)
        meta = json.loads(receipt.read_text())
        require(meta["load_segments_unchanged"] and binary.stat().st_size == meta["bytes"],
                "dash load image or size differs")
        shutil.copyfile(binary, output / "dash.elf")
        fields = ("profile", "version", "sha256", "bytes", "sdk_manifest_sha256")
        report["payload"] = {key: meta[key] for key in fields}
        report["payload"].update(build_receipt_sha256=binding["receipt_sha256"],
                                 source_archive_sha256=sha256(ROOT / "src/ports/dash/upstream/dash-0.5.13.5.tar.gz"),
                                 source_files=len(meta["inputs"]))
        with tempfile.TemporaryDirectory(dir=output) as tmp:
            exercise(inputs, rescue, output, Path(tmp), records, report["cases"], binary.read_bytes())
        require(records == snapshot(inputs, ARCHES, rescues) and report["runner"] == sha256(Path(__file__))
                and (binary, binding) == bind_tool(receipt, "dash_c3", sdk)
                and sha256(output / "dash.elf") == meta["sha256"], "inputs changed during payload checks")
        report["status"] = "passed"
    finally:
        (output / "report.json").write_text(json.dumps(report, sort_keys=True, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--inputs", type=Path, required=True)
    parser.add_argument("--rescue-inputs", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    run(args.inputs.resolve(), args.rescue_inputs.resolve(), args.output.resolve())
