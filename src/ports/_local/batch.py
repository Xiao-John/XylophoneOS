#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build, verify or install a selection of local guest-only ports offline."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

here = Path(__file__).resolve().parent
root = here.parents[2]
sys.path.insert(0, str(root / "scripts"))
import ports
from xypm_format import load_json, require, sha_file, verify_package

groups = load_json(here / "groups.json")
names = [name for group in groups.values() for name in group]
profile_path = here / "profile.json"
profile = load_json(profile_path)


def selection(request):
    chosen = request or names
    require(len(set(chosen)) == len(chosen), "duplicate port")
    require(all(name in names and ports.ID.fullmatch(name) for name in chosen),
            "choose ports from " + ", ".join(names))
    # The installed SDK supplies its profile separately from the OS release registry.
    report, seen, packages = ports.Report(), set(), set()
    profiles = ports.profile_ids() | {profile["id"]}
    for name in chosen:
        ports.check_port(here.parent / name, report, profiles, seen, packages)
    require(not report.errors, "\n".join(report.errors))
    for name in chosen:
        directory = here.parent / name
        port = load_json(directory / "port.json")
        lock = load_json(directory / "source_lock.json")
        require(port["package"]["target_profile"] == profile["id"] and
                port["integration"]["guest_only"] and lock["version"] == port["upstream_version"],
                "inconsistent port: " + name)
        yield name, port, lock


def package_path(folder, port):
    name = port["package"]["id"] + "-" + port["upstream_version"] + ".xpk"
    require(Path(name).name == name, "invalid package name")
    return folder / port["id"] / name


def check_package(folder, port, lock):
    path = package_path(folder, port)
    package = port["package"]
    digest = package["xpk_sha256"]
    require(digest, "no frozen XPK digest: " + port["id"])
    result = verify_package(path, profile, digest)
    manifest = result["manifest"]
    directory = here.parent / port["id"]
    receipt_path = path.with_name("build_receipt.json")
    receipt = load_json(receipt_path)
    require(manifest["id"] == package["id"] == receipt["package_id"] and
            manifest["upstream_version"] == port["upstream_version"] == receipt["upstream_version"]
            and manifest["revision"] == receipt["revision"] == 0, "identity mismatch: " + path.name)
    require(receipt.pop("outputs") == {"xpk": path.name, "sha256": digest, "size": result["archive_size"]}
            and receipt["status"] == "packed_guest_not_run", "wrong build output: " + path.name)
    inputs = {k: lock[k] for k in ("archive", "url", "sha256")}
    if "commit" in receipt["input"]:
        inputs["commit"] = lock["commit"]
    require(receipt["input"] == inputs
            and receipt["license"] == port["license"]
            and receipt["helper_sha256"] == sha_file(here / "local_port.py")
            and receipt["lock_sha256"] == sha_file(directory / "source_lock.json")
            and receipt["recipe_sha256"] == sha_file(directory / port["build"]["recipe"])
            and receipt["patches"] == {p: sha_file(directory / p) for p in port["build"]["patches"]},
            "build inputs changed: " + path.name)
    sdk = receipt["sdk"]
    require(sdk["target_profile"] == profile["id"] and all(
        sdk[key] == profile["sdk_binding"][key] for key in ("sdk_tree_sha256", "sdk_manifest_sha256")),
        "SDK binding mismatch: " + path.name)
    # local_port writes the build receipt first and then adds the completed XPK hash externally.
    receipt["status"] = "cross_built_guest_not_run"
    expected = (json.dumps(receipt, sort_keys=True, indent=2) + "\n").encode()
    require(manifest["build_receipt"]["sha256"] == sha256(expected).hexdigest(),
            "receipt mismatch: " + path.name)
    binaries = {item["path"]: (item["size"], item["sha256"]) for item in receipt["binaries"]}
    require(binaries and binaries == {
        item["path"]: (item["size"], item["sha256"]) for item in manifest["files"]
        if item["role"] == "executable"}, "binary mismatch: " + path.name)
    return path, result


def build(args, name, port, lock):
    archives = args.archives.resolve()
    directory = here.parent / name
    out = (args.packages / name).resolve()
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, XOS_GLIBC_PROFILE=str(profile_path), XOS_OUT=str(out),
               XOS_SOURCE_ARCHIVE=str(archives / lock["archive"]))
    if "jpeg_archive" in lock:
        env["XOS_JPEG_ARCHIVE"] = str(archives / lock["jpeg_archive"])
    subprocess.run([sys.executable, directory / port["build"]["recipe"]], env=env, check=True)


def install(args, rows):
    from make_work_disk import create_fat32
    from xypm_image import query_image, transact
    output = args.output_image
    require(not output.exists() and not output.is_symlink(), "use a fresh output path")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".local_ports_", dir=output.parent) as tmp:
        current = args.image
        if current is None:
            current = Path(tmp) / "blank.img"
            create_fat32(current, 512)
        for index, (package, record) in enumerate(rows):
            print(f"Installing {index + 1}/{len(rows)} {record['manifest']['id']}", flush=True)
            candidate = Path(tmp) / f"step_{index}.img"
            transact(current, candidate, profile, "install", package, expected_sha256=record["sha256"])
            if current != args.image:
                current.unlink()
            current = candidate
        verified = query_image(current, profile, "verify-installed", require_initialized=True)
        installed = query_image(current, profile, require_initialized=True)
        ids = {item["id"]: item["sha256"] for item in installed["packages"]}
        require(all(ids.get(row["manifest"]["id"]) == row["sha256"] for _, row in rows),
                "installed package mismatch")
        os.link(current, output)
        print(f"Installed {len(rows)} packages, verified {verified['files']} files in {output}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    for action in ("list", "build", "verify", "install"):
        cmd = sub.add_parser(action)
        if action != "list":
            cmd.add_argument("--packages", type=Path, required=action == "build",
                             default=root / "build/local_ports/packages")
        if action == "build":
            cmd.add_argument("--archives", type=Path, default=root / ".cache/xos_seed/local_ports")
        if action == "install":
            source = cmd.add_mutually_exclusive_group(required=True)
            source.add_argument("--image", type=Path, help="offline source image")
            source.add_argument("--blank", action="store_true", help="start with an empty FAT32 disk")
            cmd.add_argument("--output-image", type=Path, required=True)
        cmd.add_argument("ports", nargs="*", help="port names, default all")
    args = parser.parse_args()
    rows, paths = [], set()
    binaries = size = 0
    for name, port, lock in selection(args.ports):
        if args.action == "list":
            print(name, port["upstream_version"], port["package"]["id"], port["note"])
            continue
        if args.action == "build":
            build(args, name, port, lock)
        path, record = check_package(args.packages, port, lock)
        for item in record["manifest"]["files"]:
            key = item["path"].casefold()
            require(key not in paths, "overlapping payload: " + key)
            paths.add(key)
            binaries += item["role"] == "executable"
        size += record["archive_size"]
        rows.append((path, record))
        print(record["sha256"], path.name, flush=True)
    if rows:
        print(f"{len(rows)} packages, {binaries} commands, {len(paths)} files, {size} XPK bytes")
    if args.action == "install":
        install(args, rows)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        raise SystemExit("local ports: " + str(error)) from error
