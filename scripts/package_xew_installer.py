#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Create an Apple Silicon Installer product from the verified paired CLI and guest."""

import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
from xml.etree import ElementTree as xml

from package_xew import inventory, root, sha256, system
from release_version import read_release_version

identifier = "org.xylophoneos.xew"
base = "usr/local/libexec/xew"
command = "usr/local/bin/xew"


def contents(version):
    guest = json.loads((system / "manifest.json").read_text())
    members = inventory()
    profile = json.loads(members["profile.json"])
    if (guest["version"] != version or guest["build_id"] != profile["build_id"]
            or any(b"/Users/" in data or b"/home/" in data for data in members.values())):
        raise ValueError("Rebuild XEW for the current release")
    files = {base + "/" + name: data for name, data in members.items()}
    files[command] = (f'''#!/bin/sh
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
if [ "$#" = 1 ] && [ "$1" = "--version" ]; then
    echo "XOS Everywhere {version} | XylophoneOS {version} | arm64 {guest['build_id']}"
    exit 0
fi
exec "$(/usr/bin/dirname "$0")/../libexec/xew/xew" "$@"
''').encode()
    return files


def verify(product, files, version, folder):
    expanded = folder / "expanded"
    subprocess.run(["pkgutil", "--expand-full", product, expanded], check=True)
    info = list(expanded.glob("*/PackageInfo"))
    if len(info) != 1:
        raise ValueError("expected one Installer component")
    receipt = xml.parse(info[0]).getroot()
    if (receipt.get("identifier"), receipt.get("version"), receipt.get("install-location")) != (
            identifier, version, "/"):
        raise ValueError("wrong component or install location")
    payload = info[0].parent / "Payload"
    paths = list(payload.rglob("*"))
    if any(p.is_symlink() for p in paths) or {
            p.relative_to(payload).as_posix() for p in paths if not p.is_dir()} != set(files):
        raise ValueError("unexpected installer contents")
    for name, data in files.items():
        path = payload / name
        if path.read_bytes() != data or path.stat().st_mode & 0o777 != mode(name):
            raise ValueError(f"packaged file changed: {name}")
    subprocess.run(["codesign", "--verify", "--strict", payload / base / "xew"], check=True)
    subprocess.run([payload / command, "--version"], check=True)
    return payload / command


def mode(name):
    return 0o755 if name in (command, base + "/xew") else 0o644


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--sign", help="Developer ID Installer identity for productbuild")
    args = parser.parse_args()
    version = read_release_version(root / "VERSION")
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
        raise ValueError("expected a three-part numeric release version")
    files = contents(version)
    output = args.output.absolute()
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as folder:
        temp = Path(folder)
        for name, data in files.items():
            dest = temp / "payload" / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(data)
            dest.chmod(mode(name))
        subprocess.run(["pkgbuild", "--root", temp / "payload", "--identifier", identifier,
                        "--version", version, "--install-location", "/", "--ownership", "recommended",
                        temp / "core.pkg"], check=True)
        resources = temp / "resources"
        resources.mkdir()
        (resources / "welcome.html").write_text(f"""<!DOCTYPE html><meta charset="utf-8">
<style>body {{font: 14px -apple-system; line-height: 1.5}} h1 {{font-size: 23px}}</style>
<h1>XOS Everywhere {version}</h1>
<p>此安装包包含 Apple Silicon 版 XylophoneOS {version}、命令行工具和独立的 AArch64 SDK。</p>
<p>安装前请用 <b>xew stop</b> 停止正在运行的实例。安装后打开终端，运行
<b>xew</b> 进入 Xsh，或运行 <b>xew exec hello</b> 测试客体。首次启动会在你的个人目录创建工作盘。</p>
<p>命令安装到 /usr/local/bin/xew。系统、使用说明和许可文件位于 /usr/local/libexec/xew。</p>
<p>Requires Apple Silicon and macOS 13 or newer. Run <b>xew --version</b> in Terminal to verify installation.</p>""")
        spec = temp / "distribution.xml"
        spec.write_text(f"""<installer-gui-script minSpecVersion="2">
<title>XOS Everywhere {version}</title>
<welcome file="welcome.html"/>
<options customize="never" hostArchitectures="arm64" require-scripts="false"/>
<domains enable_anywhere="false" enable_currentUserHome="false" enable_localSystem="true"/>
<volume-check><allowed-os-versions><os-version min="13.0"/></allowed-os-versions></volume-check>
<choices-outline><line choice="xew"/></choices-outline>
<choice id="xew" visible="false"><pkg-ref id="{identifier}"/></choice>
<pkg-ref id="{identifier}" version="{version}">core.pkg</pkg-ref>
</installer-gui-script>""")
        product = temp / "product.pkg"
        sign = ["--sign", args.sign] if args.sign else []
        subprocess.run(["productbuild", "--distribution", spec, "--resources", resources,
                        "--package-path", temp, *sign, product], check=True)
        verify(product, files, version, temp)
        if args.sign:
            subprocess.run(["pkgutil", "--check-signature", product], check=True)
        product.replace(output)
    print(f"{output.name} files={len(files)} sha256={sha256(output)}")


if __name__ == "__main__":
    main()
