#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise Notes-style Files operations using an existing XEW build and its SDK."""
import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

source = Path(__file__).resolve().parent / "fixtures/arm64_desktop_files/save_copy.cpp"
original = b"existing\r\n"
payload = b"\xef\xbb\xbf" + b"a" * 4092 + "你好，XOS\r\n".encode() + b"b" * 4096 + "λ\r\n".encode()


def sha(file):
    with file.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def require(condition, detail):
    if not condition:
        raise RuntimeError(detail)


def run(binary, scratch):
    system = binary.parent / "xew_guest"
    sdk = system / "sdk"
    manifest = json.loads((system / "manifest.json").read_bytes())
    host = json.loads((system / "host.json").read_bytes())
    require(manifest["arch"] == "aarch64" and manifest["platform"] == "apple_vz" and
            host["profile"] == "apple_vz_aarch64_v1", "expected AArch64 Apple VZ")
    require(host["binary"] == sha(binary) and host["guest_manifest"] == sha(system / "manifest.json")
            and host["template"] == sha(system / "work_template.img"), "stale XEW bundle")
    for name in ("kernel.elf", "xos-uefi-esp.img", "sdk/manifest.json", "user_files.elf", "user_xew_agent.elf"):
        require(manifest["artifacts"][name]["sha256"] == sha(system / name), "stale " + name)
    image = scratch / "save_copy.elf"
    subprocess.run([sys.executable, sdk / "xos_cxx.py", source, "-o", image], check=True)
    require(image.stat().st_size <= 61440, "probe exceeds the XEW transfer limit")
    (scratch / "control").write_bytes(original)
    env = dict(os.environ, XEW_INSTANCE=str(scratch / "instance"), XEW_SYSTEM=str(system), XEW_TRACE="0")

    def cli(*arguments, data=b""):
        result = subprocess.run([binary, *arguments], input=data, capture_output=True, env=env,
                                cwd=scratch, timeout=60)
        require(result.returncode == 0, f"{arguments[0]} returned {result.returncode}: "
                f"{result.stderr!r} {result.stdout!r}")
        return result.stdout

    generations = []

    @contextmanager
    def boot():
        start = cli("start")
        try:
            match = re.search(rb"state=running generation=([A-Fa-f0-9-]+) ", start)
            require(match and match[1] not in generations, "expected a fresh VM")
            generations.append(match[1])
            query = cli("query").split()
            require(b"isa=aarch64" in query and b"profile=apple_vz_aarch64_v1" in query and
                    b"build=" + manifest["build_id"].encode() in query, "wrong running system")
            yield
        finally:
            stopped = cli("stop")
            last = cli("last-exit")
            require(b"sync=confirmed" in stopped and b"reason=agent_stop sync=confirmed vm_status=0" in last
                    and generations and b"generation=" + generations[-1] in last, "unconfirmed shutdown")

    with boot():
        cli("import", "save_copy.elf", "copy")
        cli("import", "control", "original.txt")
        require(cli("exec", "-i", "copy", "save", data=payload) == b"saved copy, collision preserved\n",
                "collision or publication failed")
    with boot():
        require(cli("exec", "-i", "copy", "reopen", data=payload) == b"reopened copy and original\n",
                "reopen failed")
        for name, expected in [("original.txt", original), ("result.txt", payload)]:
            cli("export", name, name)
            require((scratch / name).read_bytes() == expected, "persistent mismatch in " + name)
    return {"build_id": manifest["build_id"], "profile": host["profile"], "cold_boots": len(generations),
            "confirmed_shutdowns": 2, "saved_bytes": len(payload), "preserved_bytes": len(original),
            "sha256": {"host": host["binary"], "manifest": host["guest_manifest"],
                       "sdk": sha(sdk / "manifest.json"), "source": sha(source), "runner": sha(Path(__file__)),
                       "image": sha(image), "result": sha(scratch / "result.txt"),
                       "original": sha(scratch / "original.txt")}, "status": "passed"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--xew", type=Path, required=True, help="path to the built XEW executable")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    # Keep the per-instance Unix socket path short on macOS.
    with TemporaryDirectory(prefix="notes_", dir="/tmp") as temp:
        result = run(args.xew.resolve(strict=True), Path(temp).resolve())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("x") as out:
        json.dump(result, out, sort_keys=True, indent=2)
        out.write("\n")
    print(f"PASS {result['build_id']} saved and reopened {len(payload)} bytes, preserved existing file")


if __name__ == "__main__":
    main()
