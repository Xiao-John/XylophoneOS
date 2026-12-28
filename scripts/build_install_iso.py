# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the install ISO with a segmented kernel ELF and streaming payload."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from install_dash import latest_manifest, project_root


def sha256(path):
    digest = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dash-manifest", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--manifest", type=Path)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build")
    parser.add_argument("--member", action="append", default=[],
                        metavar="TYPE:NAME=PATH",
                        help="XOSBND1 member; TYPE 2=xypm 3=daily 4=aux (dash is always type 1)")
    args = parser.parse_args()
    build = args.build_dir.resolve()
    args.output = args.output or build / "xos-install-dash.iso"
    args.manifest = args.manifest or build / "install_manifest.json"
    boot = build / "boot_sector_iso.bin"
    loader = build / "kernel_loader_iso_file.bin"
    system = json.loads((build / "manifest.json").read_text())
    kernel_name = system.get("boot_kernel", "kernel.bin")
    kernel_iso_name = system.get("boot_kernel_iso_name", "KERNEL.BIN")
    kernel = build / kernel_name
    for path in (boot, loader, kernel):
        if not path.is_file():
            raise SystemExit(f"missing build artifact: {path}; run make build first")
    manifest = (args.dash_manifest or latest_manifest()).resolve(strict=True)
    dash_data = json.loads(manifest.read_text())
    dash = (project_root(manifest) / dash_data["elf"]).resolve(strict=True)
    if sha256(dash) != dash_data["sha256"]:
        raise SystemExit("dash ELF does not match its manifest")
    configuration = system["configuration"]
    if not 0 < kernel.stat().st_size <= configuration.get("iso_file_max_bytes", configuration.get("kernel_max_file_bytes", 0)):
        raise SystemExit("kernel exceeds the qualified ISO file budget")
    if not 0 < dash.stat().st_size <= configuration.get("iso_file_max_bytes", configuration.get("iso_payload_max_bytes", 0)):
        raise SystemExit("dash payload exceeds the qualified ISO payload budget")
    bundle_members = None
    if args.member:
        import xos_bundle
        bundle_members = [(xos_bundle.TYPE_DASH, "dash", dash)]
        for spec in args.member:
            try:
                type_s, rest = spec.split(":", 1)
                name, path_s = rest.split("=", 1)
                bundle_members.append((int(type_s), name, Path(path_s)))
            except ValueError as exc:
                raise SystemExit(f"bad --member {spec!r}: {exc}")
        bundle_path = build / "xos_boot_bundle.bin"
        xos_bundle.build_files(bundle_members, bundle_path)
        if bundle_path.stat().st_size > configuration.get("iso_file_max_bytes", configuration.get("iso_payload_max_bytes", 0)):
            raise SystemExit("bundle exceeds the qualified ISO payload budget")
        dash = bundle_path
    for name, path in ((kernel_name, kernel), ("boot_sector_iso.bin", boot), ("kernel_loader_iso_file.bin", loader)):
        expected = system["artifacts"].get(name)
        if expected is not None and sha256(path) != expected["sha256"]:
            raise SystemExit("stale system artifact: " + name)
    metadata = {
        "format": 1,
        "version": system.get("version", (ROOT/"VERSION").read_text().strip()),
        "build_id": system["build_id"],
        "storage_backend": system["storage_backend"],
        "kernel_sha256": sha256(kernel),
        "kernel_artifact": kernel_name,
        "kernel_iso_name": kernel_iso_name,
        "dash_sha256": sha256(dash),
        "dash_bytes": dash.stat().st_size,
    }
    if bundle_members is not None:
        import xos_bundle as _xb
        info = _xb.parse_file(dash)
        metadata["boot_bundle"] = {
            "format": "XOSBND1",
            "container_sha256": sha256(dash),
            "container_bytes": dash.stat().st_size,
            "members": [
                {"type": m["type"], "name": m["name"],
                 "data_len": m["data_len"], "sha256": m["sha256"].hex()}
                for m in info["members"]
            ],
        }
    args.manifest.parent.mkdir(parents=True, exist_ok=True)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.manifest.write_text(json.dumps(metadata, indent=2, sort_keys=True) + "\n")
    text = build / "ISO_MANIFEST.TXT"
    text.write_text("".join(f"{key}={value}\n" for key, value in metadata.items()))
    empty = build / "empty.bin"
    empty.write_bytes(b"")
    subprocess.run([
        sys.executable, str(ROOT / "scripts/make_iso.py"),
        "--boot", str(boot), "--loader", str(loader), "--kernel", str(empty),
        "--loader-slot", str(configuration.get("iso_loader_slot_bytes", 4096)),
        "--output", str(args.output),
        "--file", f"{kernel_iso_name}={kernel}",
        "--file", f"DASH.ELF={dash}",
        "--file", f"MANIFEST.TXT={text}",
    ], check=True)
    print(json.dumps({**metadata, "iso": str(args.output),
                      "iso_sha256": sha256(args.output)}, indent=2, sort_keys=True))


if __name__ == "__main__":
    main()
