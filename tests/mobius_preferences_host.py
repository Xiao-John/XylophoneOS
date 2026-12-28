#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the v1 and v2 Mobius codecs, Files pins and staged saves under host Qt."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests/fixtures/mobius_preferences"
CODEC = ROOT / "src/ports/qt6/aurora/shell/preferences_codec.h"
EDITOR = ROOT / "src/ports/qt6/editor/safe_file.hpp"
CLIENT = ROOT / "src/user/sdk/file_client.cpp"
GROUPS = [
    "versions_and_choices", "media_and_escapes", "strict_format_and_duplicate_keys",
    "encoded_size_boundary", "missing_empty_and_paths", "newer_format_read_only",
    "pinned_snapshot_and_size_boundary", "pin_errors_and_short_reads", "explicit_save_and_reopen",
    "save_probe_and_staging_failures", "unknown_commit_sync_and_readback",
]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def snapshot():
    inputs = [Path(__file__).resolve(), CODEC, EDITOR, CLIENT, *FIXTURE.glob("*")]
    for folder in ("src/user/include/xos", "src/shared/include/xos"):
        inputs.extend((ROOT / folder).glob("*.h*"))
    return {p: digest(p) for p in inputs if p.is_file()}


def compiled_sources(out, before):
    dependencies = subprocess.check_output(["ninja", "-C", out, "-t", "deps"], text=True)
    inputs = {Path(__file__).resolve(), FIXTURE / "CMakeLists.txt"}
    for row in dependencies.splitlines():
        if not row.startswith(" "):
            continue
        path = Path(row.strip())
        if path.is_absolute() and path.is_relative_to(ROOT):
            inputs.add(path.resolve())
    if not {CODEC, EDITOR, CLIENT, FIXTURE / "preferences_host.cpp", FIXTURE / "mock_files.hpp"} <= inputs:
        raise RuntimeError("incomplete Ninja dependency list")
    if any(before.get(path) != digest(path) for path in inputs):
        raise RuntimeError("a build input changed or was not in the source snapshot")
    return {str(path.relative_to(ROOT)): before[path] for path in sorted(inputs)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--jobs", type=int, default=1)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("use a positive job count")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    before = snapshot()
    report = {"status": "failed", "sanitize": args.sanitize, "versions": {},
              "scope": "host Qt Core, production Files SDK with mock IPC service and private QFile readback"}
    try:
        subprocess.run(["cmake", "-S", FIXTURE, "-B", out, "-G", "Ninja",
                        "-DPREFERENCES_SANITIZE=" + ("ON" if args.sanitize else "OFF")], check=True)
        subprocess.run(["cmake", "--build", out, "--parallel", str(args.jobs)], check=True)
        for version in ("v1", "v2"):
            result = subprocess.run([out / ("preferences_" + version)], cwd=out, text=True, timeout=120,
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env={
                                        **os.environ, "ASAN_OPTIONS": "detect_leaks=0",
                                        "UBSAN_OPTIONS": "halt_on_error=1"})
            (out / (version + ".log")).write_text(result.stdout)
            print(result.stdout, end="")
            result.check_returncode()
            rows = [line[5:] for line in result.stdout.splitlines() if line.startswith("PASS ")]
            if rows[:-1] != GROUPS or not rows[-1].startswith(f"preferences {version} Qt "):
                raise RuntimeError("incomplete checks for " + version)
            report["versions"][version] = {"checks": rows[:-1], "qt": rows[-1].split()[-1]}
        report["sources"] = compiled_sources(out, before)
        report["status"] = "passed"
    finally:
        (out / "report.json").write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")


if __name__ == "__main__":
    main()
