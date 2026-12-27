# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Guest file identity/cwd/fork/exec and real near-full FAT16 acceptance."""
from pathlib import Path
import argparse
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile

repo_root = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(repo_root / "scripts"), str(repo_root / "tests")]
from boot_smoke import Guest
from dash_b2_smoke import build_probe
from f20_files_resource_observation_guest import operator_sample
from make_work_disk import make_image
from process_smoke import command, resources
from shell_launch_support import bind_system, boot_guest, check_result
from task_smoke import pump
from work_disk import transfer


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, default=repo_root / "build")
    parser.add_argument("--dash-elf", type=Path, help="explicit freshly built dash for the second shell entrance")
    focus = parser.add_mutually_exclusive_group()
    focus.add_argument("--retain-pin-only", action="store_true",
                       help="run retained-pin and page-source checks in one ordinary Xsh boot")
    focus.add_argument("--rename-noreplace-only", action="store_true",
                       help="run move, open-description and competing-destination checks")
    parser.add_argument("--legacy-root", type=Path,
                        help="optional older checkout with its bound build/ to check op45 refusal")
    parser.add_argument("--cpus", type=int, choices=(1, 2, 4), default=1)
    parser.add_argument("--report", type=Path, default=repo_root / "build/file_identity_guest_report.json")
    args = parser.parse_args()
    if (args.retain_pin_only or args.rename_noreplace_only) and args.dash_elf is not None:
        parser.error("--dash-elf applies to the full guest suite")
    if args.legacy_root is not None and args.retain_pin_only:
        parser.error("--legacy-root requires the rename checks")
    system = args.system.resolve()
    manifest = json.loads((system / "manifest.json").read_text())
    report = {"status": "failed", "build_id": manifest["build_id"],
              "image_sha256": sha(system / "xos-install.iso"), "cpus": args.cpus, "checks": [],
              "dash": "not_run_no_explicit_dash" if args.dash_elf is None else "pending"}
    args.report.parent.mkdir(parents=True, exist_ok=True)
    guest = None
    try:
        bound = bind_system(system)
        if bound != manifest:
            raise AssertionError("system manifest changed before verification")
        sdk_manifest = system / "sdk/manifest.json"
        report["sdk_manifest_sha256"] = sha(sdk_manifest)
        if not args.retain_pin_only:
            identity = json.loads(sdk_manifest.read_text()).get("file_identity", {})
            if identity.get("wire_version") != 2 or identity.get("rename_noreplace_operation") != 45:
                raise AssertionError("SDK does not advertise Files v2 rename_noreplace")
        with tempfile.TemporaryDirectory(prefix="xos_file_identity_guest_") as temporary:
            folder = Path(temporary)
            probe = folder / "file_identity.elf"
            source = repo_root / "tests/fixtures/file_semantics/file_identity_guest.cpp"
            report["probe_source_sha256"] = sha(source)
            build_probe(source, probe, system / "sdk", extra_flags=("-fno-exceptions", "-fno-rtti"))
            report["probe_sha256"] = sha(probe)
            base = folder / "base.img"
            base.write_bytes(make_image())
            transfer(base, "mkdir", "/bin")
            transfer(base, "import", "/bin/file_identity.elf", probe)
            if args.rename_noreplace_only:
                runs = []
            elif args.retain_pin_only:
                runs = [("retain_pin", "exec-file /bin/file_identity.elf retain_pin",
                         b"FILE_IDENTITY_RETAIN_PIN_OK", base)]
            else:
                transfer(base, "import", "/hello.elf", system / "user_hello.image.elf")
                if args.dash_elf is not None:
                    transfer(base, "import", "/bin/dash", args.dash_elf)
                    report["dash_sha256"] = sha(args.dash_elf)
                    transfer(base, "mkdir", "/dash_cwd")
                    scripts = {
                        "identity.sh": (
                            "cd /dash_cwd || exit 41\n"
                            "/bin/file_identity.elf cwd_move /dash_cwd /dash_moved || exit $?\n"
                            "/bin/dash /identity_nested.sh || exit $?\n"
                            "echo FILE_IDENTITY_DASH_CWD_OK\n"
                            "exec /bin/file_identity.elf run\n"
                        ),
                        "identity_nested.sh": (
                            "/bin/file_identity.elf cwd_child /dash_moved || exit $?\n"
                            "exec /bin/dash /identity_exec.sh\n"
                        ),
                        "identity_exec.sh": "exec /bin/file_identity.elf cwd_child /dash_moved\n",
                    }
                    for name, text in scripts.items():
                        script = folder / name
                        script.write_text(text)
                        transfer(base, "import", "/" + name, script)
                preparer = folder / "prepare_near_full"
                subprocess.run([shutil.which("c++") or "c++", "-std=c++17", "-O1", "-w",
                                "-I" + str(repo_root / "src/third_party/fatfs"),
                                "-I" + str(repo_root / "src/user/include"),
                                "-I" + str(repo_root / "src/shared/include"),
                                str(repo_root / "tests/fixtures/file_semantics/prepare_near_full.cpp"),
                                str(repo_root / "src/third_party/fatfs/ff.c"),
                                str(repo_root / "src/user/loader/elf.cpp"),
                                str(repo_root / "src/user/services/fatfs_unicode.cpp"), "-o", str(preparer)], check=True)
                near_full = folder / "near_full.img"
                subprocess.run([preparer, base, near_full], check=True)
                runs = [("xsh", "exec-driver /bin/file_identity.elf run", b"FILE_IDENTITY_GUEST_OK", base),
                        ("near_full", "exec-driver /bin/file_identity.elf near_full", b"FILE_IDENTITY_NEAR_FULL_OK", near_full)]
                if args.dash_elf is not None:
                    runs.append(("dash", "exec-driver /bin/dash /identity.sh", b"FILE_IDENTITY_GUEST_OK", base))
            if not args.retain_pin_only:
                runs.append(("rename_noreplace", "exec-driver /bin/file_identity.elf rename_noreplace",
                             b"FILE_IDENTITY_RENAME_NOREPLACE_OK races=4", base))
            if args.legacy_root is not None:
                legacy_root = args.legacy_root.resolve(strict=True)
                legacy = legacy_root / "build"
                old_manifest = bind_system(legacy, workspace=legacy_root)
                report["legacy"] = {"build_id": old_manifest["build_id"],
                                    "image_sha256": sha(legacy / "xos-install.iso")}
                runs.append(("rename_legacy", "exec-file /bin/file_identity.elf rename_legacy",
                             b"FILE_IDENTITY_RENAME_LEGACY_OK", base))
            for label, line, marker, prepared in runs:
                disk = prepared
                if not args.retain_pin_only:
                    disk = folder / ("run_" + label + ".img")
                    shutil.copyfile(prepared, disk)
                image_root = legacy if label == "rename_legacy" else system
                guest = Guest(image_root / "xos-install.iso", "file_identity_" + label, work_disk=disk, iso=True,
                              log_dir=args.report.parent, cpus=args.cpus)
                boot_guest(guest)
                # A near-full disk may postpone audio startup until the probe frees space.
                command(guest, "audio stop", b"audio: service stopped")
                before = resources(guest)
                observe_files = label in ("retain_pin", "rename_noreplace", "rename_legacy")
                files_before = operator_sample(guest) if observe_files else None
                output = command(guest, line, b"kind=", timeout=240)
                markers = (marker,)
                if label in ("xsh", "dash", "retain_pin"):
                    markers += (b"FILE_IDENTITY_RETAINED_PAGE_SOURCE_OK",)
                if label in ("xsh", "dash"):
                    markers += (b"FILE_IDENTITY_REALPATH_OK",)
                if label == "dash":
                    markers += (b"FILE_IDENTITY_DASH_CWD_OK",)
                check_result(output, 0, markers)
                if b"[file identity] FAILED" in output:
                    raise AssertionError(output[-6000:])
                command(guest, "sync", b"[files] sync=ok")
                after = resources(guest)
                report.setdefault("process_reclaim", {})[label] = {"before": before, "after": after}
                if after != before:
                    raise AssertionError(label + " did not reclaim process resources")
                if files_before is not None:
                    pump(guest, 0.5)
                    files_after = operator_sample(guest)
                    key = "files_reclaim" if label == "retain_pin" else label + "_files_reclaim"
                    report[key] = {"before": files_before, "after": files_after}
                    fields = ("used", "closing", "pinned", "mounted", "recovery_failed")
                    if any(files_before[name] != files_after[name] for name in fields):
                        raise AssertionError(label + " did not restore the Files resource counters")
                guest.close()
                guest = None
                report["checks"].append(label + "_public_api_and_resource_reclaim")
                if label in ("xsh", "dash", "retain_pin"):
                    report["checks"].append(label + "_retained_page_source")
                if label in ("xsh", "dash"):
                    report["checks"].append(label + "_native_realpath")
                if label == "dash":
                    report["checks"].append("dash_nested_cwd_after_rename_and_recreate")
            if args.legacy_root is not None and bind_system(legacy, workspace=legacy_root) != old_manifest:
                raise AssertionError("legacy system changed during verification")
            if bind_system(system) != manifest or sha(source) != report["probe_source_sha256"]:
                raise AssertionError("system or guest source changed during verification")
            report["status"] = "passed"
            if args.dash_elf is not None:
                report["dash"] = "passed"
    except Exception as error:
        report["error"] = str(error)
        raise
    finally:
        if guest is not None:
            guest.close()
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=2) + "\n")
    print("PASS file identity guest: " + ", ".join(report["checks"]))


if __name__ == "__main__":
    main()
