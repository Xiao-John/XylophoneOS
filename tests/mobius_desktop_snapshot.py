#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Replay the MU5/MU6 and Apple VZ desktop candidates from their source histories."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tarfile
import tempfile

from f31_snapshot_host import ROOT, merged_tree, require

FILES = "7aff6881f9664a990af178f183aca143b8bfd10c"
NOTIFICATIONS = "f535d82943d287612eafcac9d70b2834c7cefc8d"
PINYIN = "671ec50bfda687d54e3a66da012eb76e7a56f699"
HAN = "9b5194cee94400656018dc5861455fe23f5a81eb"
APPEARANCE = "46b7d58b094adf574d02b0316a52920fa9bc4d73"
CONTRACT = "8f0a2f8c1ca36854abbb3699ef7d80ab45e8794f"
XEW = "4307d37ed3e2d03d5542b42204b078bfce9f6688"
APPLE_DESKTOPS = {
    "xew_initial": "644f368380fce7a3fd94e8d256b36c8104d1e23c",
    "xew": "82121b1bd9b884c5e77d8216f61c7c92bdd98f43",
}
TREES = {
    "files": "748dd8eef54438b97531695194e17e794b2b9cdc",
    "pinyin_initial": "9457881a2d3466275090d4fa9b4a7c6f080f25ff",
    "pinyin": "e84e1fece3f7b8a60f2671eafff4ae0d9d2deb1c",
    "appearance": "0c5bf128936fadc8020e622a87d7b23337d3427f",
    "xew_initial": "ed56dec817fc982e20cd17c0093c30afc9d4d4e4",
    "xew": "ad09f60d3f8137578fd4598b0687d919f36cd86e",
}
ARCHIVE = ("Makefile", "VERSION", "LICENSE", "NOTICE", "src", "scripts", "tests",
           "config", "licenses", "docs/contracts/abi_registry.md")


def reconstruct(stage, env):
    def git(*args, data=None):
        return subprocess.check_output(["git", *args], cwd=ROOT, env=env, input=data)

    def overlay(commit, *paths):
        entries = git("ls-tree", "-rz", commit, "--", *paths)
        require(entries, "missing overlay " + commit)
        git("update-index", "-z", "--index-info", data=entries)

    def store(name, data):
        blob = git("hash-object", "-w", "--stdin", data=data).decode().strip()
        git("update-index", "--add", "--cacheinfo", f"100644,{blob},{name}")

    def reached(key):
        tree = git("write-tree").decode().strip()
        require(tree == TREES[key], f"unexpected {key} tree {tree}")
        print(f"PASS {key} {tree}")
        return key == stage

    def changes(commit, *paths):
        return git("diff", "--name-only", commit + "^", commit, "--", *paths).decode().splitlines()

    git("read-tree", merged_tree(env))
    overlay(FILES, "src/shared/include/xos/interactium_abi.hpp",
            "src/user/include/xos/interactium_client.hpp", "src/user/interactium",
            "tests/interactium_admission_host.py", "tests/interactium_shell_windows_test.cpp")
    overlay(NOTIFICATIONS, "src/kernel/arch/x86_64/interrupts.asm", "src/user/loader/load.cpp",
            "src/user/programs/interactium_service.cpp", "src/ports/aurora_desktop/glibc/build.py",
            "src/ports/aurora_desktop/glibc/mu1_app/CMakeLists.txt", "src/ports/qt6/qpa/qxos.cpp",
            "src/ports/qt6/aurora/shell/resident_session.cpp", "src/ports/qt6/aurora/shell/session_notifications.h",
            "src/ports/qt6/editor/main.cpp", "src/ports/qt6/editor/file_picker.hpp",
            "src/ports/qt6/editor/picker_files.hpp", "tests/fixtures/interactium_peers.hpp",
            "tests/interactium_clipboard_test.cpp", "tests/mobius_mu4_guest.py",
            "tests/mobius_mu5_files_guest.py", "tests/mobius_notifications_guest.py",
            "tests/smp_dispatch_stack_guest.py", "tests/x86_64_dispatch_stack_test.cpp",
            "tests/x86_64_dispatch_stack_test.py")
    exceptions = "src/kernel/arch/x86_64/exceptions.cpp"
    source = git("show", NOTIFICATIONS + ":" + exceptions)
    store(exceptions, source.replace(b"info.rip = frame->rip;", b"info.rip = frame->instruction;"))
    if reached("files"):
        return

    overlay(PINYIN, *changes(PINYIN, "src/ports"))
    # The first font trial preceded the extra Git whitespace attribute.
    attrs = "src/ports/qt6/input_method/.gitattributes"
    store(attrs, b"".join(git("show", HAN + ":" + attrs).splitlines(keepends=True)[:2]))
    if reached("pinyin_initial"):
        return

    overlay(HAN, "src/ports/qt6/input_method", "src/ports/qt6/qpa/qxos.cpp",
            "src/ports/qt6/editor/main.cpp", "src/ports/qt6/editor/file_picker.hpp")
    if reached("pinyin"):
        return

    overlay(APPEARANCE, *changes(APPEARANCE, "src/ports", "tests"),
            "docs/contracts/mobius_appearance.md", "scripts/interactium_manifest.py",
            "src/shared/include/xos/interactium_abi.hpp", "src/user/include/xos/interactium_client.hpp",
            "src/user/interactium", "tests/interactium_admission_host.py",
            "tests/interactium_appearance_test.cpp", "tests/interactium_shell_windows_test.cpp")
    patch = git("diff", CONTRACT + "^", CONTRACT, "--", "docs/contracts/abi_registry.md")
    git("apply", "--cached", "-", data=patch)
    inventory = "licenses/components.json"
    data = json.loads(git("show", ":" + inventory))
    additions = json.loads(git("show", HAN + ":" + inventory))["components"][-2:]
    require([entry["name"].split()[0] for entry in additions] == ["AOSP", "Mobius"], "wrong notices")
    data["components"].extend(additions)
    store(inventory, (json.dumps(data, indent=2, ensure_ascii=False) + "\n").encode())
    reached("appearance")


def snapshot(stage, output):
    objects = subprocess.check_output(["git", "rev-parse", "--path-format=absolute", "--git-path", "objects"],
                                     cwd=ROOT, text=True).strip()
    with tempfile.TemporaryDirectory() as scratch:
        env = dict(os.environ, GIT_NO_LAZY_FETCH="1", GIT_OBJECT_DIRECTORY=scratch,
                   GIT_ALTERNATE_OBJECT_DIRECTORIES=objects, GIT_INDEX_FILE=str(Path(scratch) / "index"))
        paths = ARCHIVE
        if stage in APPLE_DESKTOPS:
            tree = merged_tree(env, APPLE_DESKTOPS[stage], XEW, TREES[stage])
            print(f"PASS {stage} {tree}")
            paths += ("tools/xew_macos",)
        else:
            reconstruct(stage, env)
        if output is None:
            return
        output.mkdir(parents=True, exist_ok=False)
        with subprocess.Popen(["git", "archive", TREES[stage], "--", *paths],
                              stdout=subprocess.PIPE, cwd=ROOT, env=env) as process:
            with tarfile.open(fileobj=process.stdout, mode="r|") as archive:
                archive.extractall(output, filter="data")
            require(process.wait() == 0, "could not extract the desktop source archive")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", choices=TREES, default="appearance")
    parser.add_argument("--output", type=Path, help="extract the verified source into a fresh directory")
    args = parser.parse_args()
    snapshot(args.stage, args.output)
