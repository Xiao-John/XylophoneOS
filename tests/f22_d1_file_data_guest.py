#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Qualify the same approved main ELF with eager and retained D1 file data."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
from time import monotonic

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "scripts"), str(ROOT / "tests")]
from boot_smoke import Guest
from build_dynamic_program import inspect_native_sdk
from dynamic_artifacts import INTERPRETER, elf_metadata
from f22_file_pager_guest import require, sample, wait_for
from make_work_disk import create_fat32
from process_smoke import command
from sdk_receipt import verify_sdk
from shell_launch_support import bind_system, relative_file
from task_smoke import pump, send_bytes
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer
from xypm_sdk_profile import inspect_sdk

from build_dynamic_launcher import sha

ARTIFACT = "user_file_page_cache.image.elf"
BOOTSTRAP = Path(INTERPRETER).with_name("bootstrap").as_posix()
HELPER = "/usr/bin/file_page_cache"
TRUNCATE = "/usr/bin/f22_d1_truncate"
FIXTURES = "tests/fixtures/glibc_d1"
SOURCES = (
    "tests/f22_d1_file_data_guest.py", f"{FIXTURES}/file_paged_main.c",
    f"{FIXTURES}/file_paged_truncate.cpp", "tests/f22_file_pager_guest.py",
    "tests/boot_smoke.py", "tests/process_smoke.py", "tests/task_smoke.py",
    "tests/shell_launch_support.py", "scripts/build_dynamic_program.py",
    "scripts/build_dynamic_launcher.py", "scripts/dynamic_artifacts.py", "scripts/make_work_disk.py",
    "scripts/work_disk.py",
)
PAGE_SIZE = 4096


def encode_output(output):
    return output.decode(errors="replace")


def bootstrap_load_bytes(path):
    pages = set()
    for kind, _, _, address, _, _, size, _ in elf_metadata(path)["programs"]:
        if kind == 1 and size:
            pages.update(range(address // PAGE_SIZE, (address + size + PAGE_SIZE - 1) // PAGE_SIZE))
    require(pages, "approved bootstrap has no loadable pages")
    return len(pages) * PAGE_SIZE


def build_truncator(system, output):
    sdk = system / "sdk"
    compiler = tool("g++")
    obj = output / "truncate.o"
    image = output / "truncate.elf"
    with (output / "truncate_build.log").open("w") as log:
        subprocess.run([compiler, *COMMON_FLAGS, *X86_FLAGS, "-I", sdk / "include", "-c",
                        ROOT / FIXTURES / "file_paged_truncate.cpp", "-o", obj],
                       check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
        subprocess.run([compiler, *X86_FLAGS, "-nostdlib", "-static", "-no-pie",
                        "-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096",
                        "-T", sdk / "user.ld", sdk / "crt0.o", obj, sdk / "lib/libxos.a", "-o", image],
                       check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
    obj.unlink()
    return image, {"compiler": sha(compiler), "elf": sha(image)}


def settled(guest, baseline):
    for _ in range(12):
        actual = sample(guest)
        if actual == baseline:
            return actual
        pump(guest, 0.1)
    raise AssertionError(f"resource reclamation mismatch: {actual!r} versus {baseline!r}")


def live_processes(guest):
    output = command(guest, "ps", b"xsh> ")
    return {int(pid): name for pid, name in re.findall(rb"pid=(\d+) name=([^ \r\n]+) state=", output)}


def revoke(guest, main_path, baseline):
    gate = "/apps/d1_revoke_gate"
    before = live_processes(guest)
    start = len(guest.output)
    launched = command(guest, f"spawn-command dynamic-run 0 {main_path} revoke {gate}",
                       b"xsh> ", timeout=30)
    controllers = re.findall(rb"\[loader\] started pid=(\d+)", launched)
    require(len(controllers) == 1, "missing background controller PID")
    controller = int(controllers[0])
    guest.expect(b"F22_D1_DATA_WARM ", start=start, timeout=150)
    # Wait for the complete line before reading the PID and exact cold address.
    for _ in range(10):
        warm = re.findall(rb"F22_D1_DATA_WARM (\d+) ([0-9a-f]+)\r?\n", bytes(guest.output)[start:])
        if warm:
            break
        pump(guest, 0.1)
    require(len(warm) == 1, "missing exact warm main PID and cold address")
    client, cold = int(warm[0][0]), int(warm[0][1], 16)
    live = live_processes(guest)
    start_rows = re.findall(rb"\[process\] event=started pid=(\d+) parent=(\d+)\r?\n",
                           bytes(guest.output)[start:])
    provider = [int(pid) for pid, parent in start_rows if int(parent) == client and
                live.get(int(pid)) == b"/usr/bin/fi"]
    require((str(client).encode(), str(controller).encode()) in start_rows and len(provider) == 1 and
            set(live) - set(before) == {controller, client, provider[0]},
            "no uniquely traced direct helper of the just-started approved main")
    provider = provider[0]
    live_usage = sample(guest)
    require(live_usage["files"]["pinned"] == baseline["files"]["pinned"] + 1,
            "revocation subject did not own exactly one independent content pin")
    command(guest, f"kill {provider}", b"kill: accepted")
    require(provider not in live_processes(guest), "revocation provider is still alive")
    command(guest, f"mkdir {gate}", b"[files] directory created")
    guest.expect(b"F22_D1_DATA_WARM_SURVIVED", start=start, timeout=30)
    waited = command(guest, f"wait {controller}", b"xsh> ", timeout=30)
    output = bytes(guest.output)[start:]
    decoded = encode_output(output)
    faults = re.findall(fr"\[task\] event=fault pid={client} vector=14 rip=[^ ]+ "
                        fr"cr2=((?:0x)?[0-9a-fA-F]+) result=killed", decoded)
    require(len(faults) == 1 and int(faults[0], 16) == cold and
            re.search(fr"DYNAMIC_RUN_EXIT slot=0 generation=\d+ pid={client} outcome=2 code=0", decoded) and
            f"[wait] pid={controller} kind=exited code=126".encode() in waited and
            b"F22_D1_DATA_FAIL" not in output, "original cold address did not fault after provider revocation")
    return {"controller": controller, "main": client, "provider": provider, "cold_fault_address": cold,
            "output": encode_output(output), "after": settled(guest, baseline)}


def boot(iso, output, mode, installed, main_path, row, revoke_provider):
    directory = output / mode
    directory.mkdir()
    retired = f"{Path(main_path).parent}/retired_main"
    row["installed"] = {path: sha(source) for path, source in installed.items()}
    with TemporaryDirectory(prefix="d1_file_data_", dir=directory) as scratch:
        disk = Path(scratch) / "work.img"
        create_fat32(disk, 512)
        parents = sorted({str(parent) for path in installed for parent in Path(path).parents
                          if str(parent) != "/"}, key=lambda path: (path.count("/"), path))
        for parent in parents:
            transfer(disk, "mkdir", parent)
        for path, source in installed.items():
            transfer(disk, "import", path, source)

        guest = Guest(iso, f"d1_file_data_{mode}", work_disk=disk, iso=True,
                      qmp_enabled=False, log_dir=directory)
        try:
            qemu = guest.command[0]
            row["qemu"] = {"sha256": sha(qemu),
                           "version": subprocess.check_output([qemu, "--version"], text=True,
                                                              timeout=10).splitlines()[0]}
            guest.expect(b"xos64> ", timeout=60)
            send_bytes(guest, b"run\r")
            guest.expect_supervisor(trace=True, timeout=60)
            command(guest, "demo quiet", b"demo tasks")
            command(guest, "audio stop", b"xsh> ")
            baseline = sample(guest)
            row["baseline"] = baseline
            if mode == "paged":
                denied = command(guest, f"dynamic-run --without-create 0 {main_path} {mode} {retired}",
                                 b"xsh> ", timeout=150)
                row["denied_without_create"] = encode_output(denied)
                launched = re.findall(rb"\[loader\] started pid=(\d+)", denied)
                started = re.findall(rb"\[process\] event=started pid=(\d+) parent=(\d+)", denied)
                require(len(launched) == 1 and len(started) == 2 and launched[0] == started[0][0] and
                        launched[0] == started[1][1], "the denied bootstrap unexpectedly created another process")
                require(re.search(rb"dynamic-run: spawn error=-1\r?\n", denied) and
                        b"F22_D1_DATA_CONSOLE" not in denied and b"kind=exited code=126" in denied,
                        "the no-create control did not reject mapping with the transported denial")
                row["after_denied"] = settled(guest, baseline)
                if revoke_provider:
                    row["revocation"] = revoke(guest, main_path, baseline)
            started = monotonic()
            try:
                serial = command(guest, f"dynamic-run 0 {main_path} {mode} {retired}", b"xsh> ", timeout=150)
            finally:
                row["launch_and_exit_seconds"] = round(monotonic() - started, 3)
            row["program"] = encode_output(serial)
            require(b"F22_D1_DATA_FAIL" not in serial and b"F22_D1_DATA_PASS" in serial and
                    re.search(rb"DYNAMIC_RUN_EXIT slot=0 generation=\d+ pid=\d+ outcome=1 code=0", serial),
                    f"{mode} approved GNU main failed")
            vm_rows = re.findall(rb"F22_D1_DATA_VM (\w+) (\d+) (\d+) (\d+) (\d+)", serial)
            require(len(vm_rows) == (3 if mode == "paged" else 2), "incomplete VM samples")
            row["vm"] = {name.decode(): list(map(int, values)) for name, *values in vm_rows}
            row["after_program"] = settled(guest, baseline)
            if mode == "paged":
                pin = re.findall(rb"F22_D1_DATA_PIN (\d+) (\d+)", serial)
                require(len(pin) == 1, "missing locked original inode")
                inode, size = map(int, pin[0])
                row["live_pin"] = {"inode": inode, "bytes": size}
                launched = command(guest, f"spawn-file {TRUNCATE} {retired}", b"xsh> ", timeout=30)
                match = re.search(rb"\[loader\] started pid=(\d+)", launched)
                require(match is not None, "missing native truncation probe PID")
                guest.expect(f"F22_D1_DATA_TRUNCATED {inode}".encode(), timeout=30)
                wait_for(guest, int(match[1]), "exited")
                row["after_truncate"] = settled(guest, baseline)
                row["truncated_original_inode"] = inode
        finally:
            guest.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("system", "system-source", "runtime-build", "launcher-source", "eager",
                 "eager-controller", "paged", "paged-controller", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--revoke-provider", action="store_true",
                        help="also stop the traced approved main's own provider and compare warm/cold access")
    args = parser.parse_args()
    out = args.output.resolve()
    if out.is_relative_to(args.system.resolve()) or args.system.resolve().is_relative_to(out):
        raise ValueError("output overlaps system")
    out.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed", "checks": {}, "inputs": {},
              "scope": "ordinary Xsh, approved GNU startup-only single-thread main",
              "not_run": ["concurrent GNU dlopen", "physical ECS"]}
    if not args.revoke_provider:
        report["not_run"].append("live provider revocation in the approved closure")
    inputs = report["inputs"]
    all_inputs = {}

    def bind(path, expected=None):
        path = Path(path).resolve(strict=True)
        actual = sha(path)
        require(expected is None or actual == expected, f"bound bytes differ: {path}")
        require(all_inputs.setdefault(path, actual) == actual, "inputs changed during admission")
        return actual

    def read(path):
        bind(path)
        return json.loads(Path(path).read_bytes())

    def prepare(program, launcher, mode):
        staged = read(program / "manifest.json")
        controller = read(launcher / "receipt.json")
        require(staged["status"] == controller["status"] == "built_not_run" and staged["public_startup"]
                and not staged.get("online_libraries") and staged["native_abi"] == runtime["native_abi"],
                "selected program is not the matching GNU startup-only runtime")
        require(staged["sdk_binding"] == controller["c_sdk_binding"] == c_sdk and
                staged["native_sdk_binding"] == native_sdk and
                controller["native_sdk_binding"] == sdk_receipt and
                controller["native_system_build_id"] == system["build_id"], "SDK or launcher binding changed")
        require(inspect_native_sdk(program / "native_sdk_snapshot") == native_sdk and
                inspect_sdk("glibc", launcher / "sdk_snapshot")["binding"] == c_sdk and
                verify_sdk(launcher / "native_sdk_snapshot", system) == sdk_receipt, "copied SDK differs")
        require(bool(staged.get("file_paged_main")) == (mode == "paged"), "wrong bootstrap profile")
        bind(args.system / "manifest.json", controller["native_system_manifest_sha256"])
        for path, expected in staged["inputs"].items():
            bind(path, expected)
        for name, expected in controller["sources"].items():
            bind(relative_file(args.launcher_source, name), expected)
        for name, expected in controller["artifacts"].items():
            bind(relative_file(launcher, name), expected)
        root = controller["approved_generations"][0]
        generation = staged["generation"]
        require(len(controller["approved_generations"]) == 1 and all(generation[key] == root[other]
                 for key, other in (("id", "id"), ("sha256", "sha256"), ("guest", "manifest"))),
                "the selected generator was not approved by the launcher")
        files = {}
        for name, item in staged["files"].items():
            require(re.fullmatch(r"/[A-Za-z0-9_./+\-]+", name) and
                    not any(part in ("", ".", "..") for part in name[1:].split("/")), "invalid guest path")
            source = relative_file(program, item["local"])
            bind(source, item["sha256"])
            files[name] = source
        files[generation["guest"]] = relative_file(program, generation["local"])
        bind(files[generation["guest"]], generation["sha256"])
        files["/usr/bin/dynamic-run"] = relative_file(launcher, "dynamic-run.elf")
        files[HELPER], files[TRUNCATE] = helper, truncator
        main_path = root["main"]
        require(main_path in files, "approved main missing from program")
        return staged, files, main_path

    try:
        inputs["source_sha256"] = {name: bind(ROOT / name) for name in SOURCES}
        system = bind_system(args.system, args.system_source)
        require(not system.get("vm1_probe"), "only ordinary native system is admitted")
        inputs["native_build_id"] = system["build_id"]
        inputs["system_manifest_sha256"] = bind(args.system / "manifest.json")
        iso = relative_file(args.system, "xos-install.iso")
        inputs["iso_sha256"] = bind(iso, system["artifacts"]["xos-install.iso"]["sha256"])
        helper = relative_file(args.system, ARTIFACT)
        inputs["helper_sha256"] = bind(helper, system["artifacts"][ARTIFACT]["sha256"])
        native_sdk = inspect_native_sdk(args.system / "sdk")
        sdk_receipt = verify_sdk(args.system / "sdk", system)
        runtime = read(args.runtime_build / "manifest.json")
        inputs["gnu_runtime_manifest_sha256"] = bind(args.runtime_build / "manifest.json")
        c_sdk = inspect_sdk("glibc", args.runtime_build / "sdk_snapshot")["binding"]
        require(runtime["status"] == "public_runtime_built_not_run" and runtime["public_startup"] and
                runtime["sdk_binding"] == c_sdk, "unbound GNU runtime")
        for name, expected in runtime["artifacts"].items():
            bind(relative_file(args.runtime_build, name), expected)
        truncator, inputs["truncate_probe"] = build_truncator(args.system, out)
        eager = prepare(args.eager, args.eager_controller, "eager")
        paged = prepare(args.paged, args.paged_controller, "paged")
        metadata = paged[0]["file_paged_main"]
        # The section owns 3073 pages. The LOAD boundary policy can leave
        # at most its first and last pages eager.
        lazy_pages, residue = divmod(metadata["bytes"], PAGE_SIZE)
        require(residue == 0 and 3071 <= lazy_pages <= 3073,
                "approved range does not cover the 12 MiB file-data fixture")
        require(metadata["helper_sha256"] == inputs["helper_sha256"] and
                metadata["helper_bytes"] == helper.stat().st_size, "wrong bound helper receipt")
        inputs["main_sha256"] = bind(paged[1][paged[2]], metadata["main_sha256"])
        bind(eager[1][eager[2]], inputs["main_sha256"])
        inputs["authorized_file_slice"] = metadata
        bootstrap_bytes = {mode: bootstrap_load_bytes(files[BOOTSTRAP])
                           for mode, (_, files, _) in (("eager", eager), ("paged", paged))}
        inputs["bootstrap_load_bytes"] = bootstrap_bytes
        for mode, (_, files, main_path) in (("eager", eager), ("paged", paged)):
            row = report["checks"][mode] = {"status": "failed"}
            boot(iso, out, mode, files, main_path, row, args.revoke_provider)
            row["status"] = "passed"
        eager_vm = report["checks"]["eager"]["vm"]["initial"]
        paged_vm = report["checks"]["paged"]["vm"]["initial"]
        bootstrap_extra = bootstrap_bytes["paged"] - bootstrap_bytes["eager"]
        require(eager_vm[0] - paged_vm[0] == metadata["bytes"] and
                paged_vm[1] - eager_vm[1] == metadata["bytes"] + bootstrap_extra and
                paged_vm[2] - eager_vm[2] == bootstrap_extra and paged_vm[3] - eager_vm[3] == 1,
                "paired binaries do not show the complete cold range absent from residency")
        report["initial_deferred_file_bytes"] = metadata["bytes"]
        report["initial_resident_savings_bytes"] = metadata["bytes"] - bootstrap_extra
        require(all(sha(path) == expected for path, expected in all_inputs.items()) and
                bind_system(args.system, args.system_source) == system and
                inspect_native_sdk(args.system / "sdk") == native_sdk and
                inspect_sdk("glibc", args.runtime_build / "sdk_snapshot")["binding"] == c_sdk,
                "bound inputs changed during guest run")
        report["status"] = "passed"
    except (Exception, KeyboardInterrupt) as error:
        report["error"] = str(error)
        raise
    finally:
        (out / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print("PASS F22 approved D1 main file-data residency and pin lifecycle")


if __name__ == "__main__":
    main()
