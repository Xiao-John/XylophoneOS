# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""The work-disk helper cache verifies sources and binary bytes per host."""
import hashlib
import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import work_disk  # noqa: E402


def main():
    with tempfile.TemporaryDirectory(prefix="xos_work_disk_cache_") as folder:
        folder = Path(folder)
        output = folder / "work_disk_host"
        stamp = folder / "work_disk_host.sha256"
        binary = b"compiled-helper"
        output.write_bytes(binary)
        digest = hashlib.sha256(binary).hexdigest()
        stamp.write_text("sources\n" + digest + "\n")
        assert work_disk._cache_valid(output, stamp, "sources")
        stamp.write_text("sources\n" + ("0" * 64) + "\n")
        assert not work_disk._cache_valid(output, stamp, "sources")
        stamp.write_text("other-sources\n" + digest + "\n")
        assert not work_disk._cache_valid(output, stamp, "sources")
        stamp.write_text("sources\n" + digest + "\n")
        link = folder / "link"
        link.symlink_to(output)
        assert not work_disk._cache_valid(link, stamp, "sources")
        # corrupt (non-UTF-8) stamp bytes must read as an invalid cache, not raise
        stamp.write_bytes(b"\xff\xfe\x00\x80broken-utf8")
        assert not work_disk._cache_valid(output, stamp, "sources")
        # '\' is a FatFs separator: transfer must reject it before any tool runs
        image = folder / "disk.img"
        image.write_bytes(b"fake-image-bytes")
        original_host_tool = work_disk.host_tool

        def _no_host_tool(*_args, **_kwargs):
            raise AssertionError("host_tool must not run for a rejected path")

        work_disk.host_tool = _no_host_tool
        try:
            for bad_path in (r"/safe\sub\XOSBAK.TMP", "/dir\\file.txt"):
                try:
                    work_disk.transfer(image, "mkdir", bad_path)
                except ValueError:
                    pass
                else:
                    raise AssertionError(f"backslash path accepted: {bad_path!r}")
        finally:
            work_disk.host_tool = original_host_tool
        assert image.read_bytes() == b"fake-image-bytes"
        # a corrupt stamp makes host_tool rebuild through the temp tree, not build/
        tree = folder / "tree"
        (tree / "scripts").mkdir(parents=True)
        (tree / "src/third_party/fatfs").mkdir(parents=True)
        (tree / "src/user/services").mkdir(parents=True)
        (tree / "src/shared/include/xos").mkdir(parents=True)
        (tree / "build").mkdir(parents=True)
        (tree / "scripts/work_disk_host.cpp").write_text("// stub\n")
        (tree / "src/third_party/fatfs/ff.c").write_text("/* stub */\n")
        (tree / "src/third_party/fatfs/ff.h").write_text("/* stub */\n")
        (tree / "src/user/services/fatfs_unicode.cpp").write_text("// stub\n")
        capacity = tree / "src/shared/include/xos/resource_capacity.h"
        capacity.write_bytes(b"original\n")
        profile = tree / "src/shared/include/xos/resource_profile.h"
        profile.write_bytes(b"profile\n")
        (tree / "build/work_disk_host").write_bytes(b"legacy-helper-for-another-host")

        captured_headers = []
        captured_profiles = []
        mutate_during_compile = False

        def _fake_compile(command, check):
            include = Path(command[command.index("-I") + 1])
            source_paths = [Path(part) for part in command if part.endswith((".c", ".cpp"))]
            assert source_paths and all(path.parent == include for path in source_paths)
            assert include != tree / "src/third_party/fatfs"
            captured = (include / "xos/resource_capacity.h").read_bytes()
            captured_headers.append(captured)
            captured_profiles.append((include / "xos/resource_profile.h").read_bytes())
            if mutate_during_compile:
                capacity.write_bytes(b"after\n")
            Path(command[command.index("-o") + 1]).write_bytes(b"rebuilt-helper:" + captured)

        with patch.object(work_disk, 'ROOT', tree), patch.object(work_disk.subprocess, 'run', _fake_compile):
            with patch.object(work_disk, 'HOST_CACHE', 'linux-aarch64'):
                linux = work_disk.host_tool()
                assert work_disk.host_tool(build=False) == linux
            with patch.object(work_disk, 'HOST_CACHE', 'darwin-arm64'):
                try:
                    work_disk.host_tool(build=False)
                except FileNotFoundError:
                    pass
                else:
                    raise AssertionError('prepared Linux helper accepted on macOS')
                rebuilt = work_disk.host_tool()
                assert rebuilt != linux
                rebuilt.with_suffix('.sha256').write_bytes(b"\xff\xfe\x00broken")
                assert work_disk.host_tool() == rebuilt
                capacity.write_bytes(b"before\n")
                mutate_during_compile = True
                assert work_disk.host_tool() == rebuilt
                assert rebuilt.read_bytes() == b"rebuilt-helper:before\n"
                try:
                    work_disk.host_tool(build=False)
                except FileNotFoundError:
                    pass
                else:
                    raise AssertionError('capacity header change accepted the previous snapshot')
                mutate_during_compile = False
                assert work_disk.host_tool() == rebuilt
                assert work_disk.host_tool(build=False) == rebuilt
                profile.write_bytes(b"new profile\n")
                try:
                    work_disk.host_tool(build=False)
                except FileNotFoundError:
                    pass
                else:
                    raise AssertionError('resource profile change accepted the previous snapshot')
                assert work_disk.host_tool() == rebuilt
        assert captured_headers == [b"original\n"] * 3 + [b"before\n", b"after\n", b"after\n"]
        assert captured_profiles == [b"profile\n"] * 5 + [b"new profile\n"]
        assert rebuilt.read_bytes() == b"rebuilt-helper:after\n"
        sources = [tree / "scripts/work_disk_host.cpp",
                   tree / "src/third_party/fatfs/ff.c",
                   tree / "src/user/services/fatfs_unicode.cpp"]
        headers = list((tree / "src/third_party/fatfs").glob("*.h"))
        snapshots = {path.name: path.read_bytes() for path in sources + sorted(headers)}
        snapshots["xos/resource_capacity.h"] = capacity.read_bytes()
        snapshots["xos/resource_profile.h"] = profile.read_bytes()
        tree_digest = hashlib.sha256(b"".join(name.encode() + b"\0" + hashlib.sha256(data).digest()
                                           for name, data in sorted(snapshots.items()))).hexdigest()
        assert work_disk._cache_valid(rebuilt, rebuilt.with_suffix(".sha256"), tree_digest)
    print("WORK_DISK_CACHE_OK")


if __name__ == "__main__":
    main()
