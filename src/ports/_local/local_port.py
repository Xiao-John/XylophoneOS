# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Offline recipes for standalone C applications on the static glibc SDK."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parents[2] / "scripts"))
from port_glibc import GlibcPort
from xypm_format import (identifier, load_json, pack_package, path_name, require,
                         sha_file, verify_package)


def required_path(name):
    value = os.environ.get(name)
    require(value, name + " is required")
    return Path(value).resolve()


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2, sort_keys=True) + "\n")


def unpack(archive, lock, work):
    # Check exactly the bytes extracted, even if the supplied path is replaced.
    frozen = work / "source.tar"
    shutil.copyfile(archive, frozen)
    require(sha_file(frozen) == lock["sha256"], "archive digest differs from source_lock.json")
    root = work / "source"
    with tarfile.open(frozen) as tar:
        tar.extractall(root, filter="data")
    frozen.unlink()
    if "source_dir" in lock:
        source = (root / lock["source_dir"]).resolve()
    else:
        source, = root.iterdir()
    require(source.is_relative_to(root) and source.is_dir() and not source.is_symlink(),
            "unexpected source layout")
    return source


class local_port:
    def __init__(self, recipe, port, work):
        self.here, self.port, self.work = recipe.parent, port, work
        self.package = port["package"]["id"]
        self.tree = work / "tree"
        self.tree.mkdir()
        self.lock = load_json(self.here / "source_lock.json")
        require(self.lock["version"] == port["upstream_version"], "source version mismatch")
        self.source = unpack(required_path("XOS_SOURCE_ARCHIVE"), self.lock, work)
        self.licenses = []
        self.object_count = 0
        self.features = {"stdio", "file_io", "heap", "static_tls"}
        self.sdk = required_path("XOS_SDK")
        profile = Path(os.environ.get("XOS_GLIBC_PROFILE", here / "profile.json")).resolve()
        self.cc = shutil.which("x86_64-elf-gcc")
        self.objcopy = shutil.which("x86_64-elf-objcopy")
        require(self.cc and self.objcopy, "x86_64-elf-gcc and x86_64-elf-objcopy required")
        self.glibc = GlibcPort(self.sdk, profile, work, self.cc)
        require(self.glibc.profile == load_json(here / "profile.json") and
                self.glibc.profile["id"] == port["package"]["target_profile"],
                "expected the frozen glibc profile for this port")
        metadata = load_json(self.sdk / "manifest.json")
        tools = metadata["tools"]
        require(sha_file(self.objcopy) == tools["x86_64-elf-objcopy"]["sha256"],
                "objcopy differs from glibc SDK")
        self.receipt = {
            "format_version": 1, "status": "cross_built_guest_not_run",
            "package_id": self.package, "upstream_version": self.lock["version"],
            "revision": 0, "license": port["license"],
            "input": {name: self.lock[name] for name in ("archive", "url", "sha256")},
            "recipe_sha256": sha_file(recipe), "helper_sha256": sha_file(__file__),
            "lock_sha256": sha_file(self.here / "source_lock.json"),
            "patches": {}, "binaries": [],
            "sdk": {"build_id": metadata.get("build_id", metadata["profile"]),
                    "compiler": tools["x86_64-elf-gcc"]["version"],
                    "sdk_tree_sha256": self.glibc.binding["sdk_tree_sha256"],
                    "sdk_manifest_sha256": self.glibc.profile["sdk_binding"]["sdk_manifest_sha256"],
                    "target_profile": self.glibc.profile["id"]},
        }
        for name in port["build"]["patches"]:
            patch = self.here / name
            self.receipt["patches"][name] = sha_file(patch)
            self.run(["git", "apply", "--no-index", "--whitespace=nowarn", patch])

    def run(self, command, cwd=None, **kwargs):
        # No ambient include/library search overrides, clock or enclosing Git checkout.
        env = {"PATH": os.environ["PATH"], "LC_ALL": "C", "TZ": "UTC",
               "SOURCE_DATE_EPOCH": "1704067200", "TMPDIR": str(self.work),
               "GIT_CEILING_DIRECTORIES": str(self.source.parent)}
        return subprocess.run(command, cwd=cwd or self.source, env=env, check=True, **kwargs)

    def install(self, source, destination):
        target = self.tree / path_name(destination)
        target.parent.mkdir(parents=True, exist_ok=True)
        require(not target.exists(), "duplicate destination: " + destination)
        shutil.copyfile(source, target)
        return target

    def license(self, source, name=None):
        relative = f"usr/share/licenses/{self.package}/{name or Path(source).name}"
        self.install(source, relative)
        self.licenses.append(relative)

    def cflags(self):
        return ["-O2", "-mno-red-zone", "-fno-pie", "-fno-pic", "-fno-stack-protector",
                f"-ffile-prefix-map={self.work}=."]

    def objects(self, sources, flags=()):
        """Build a common library only once when a port ships several CLIs."""
        result = []
        for source in sources:
            self.object_count += 1
            target = self.work / f"unit_{self.object_count}.o"
            self.run([self.cc, *self.glibc.flags, *self.cflags(), *flags, "-c", source, "-o", target])
            result.append(target)
        return result

    def compile(self, name, sources, flags=(), link_flags=()):
        binary = self.work / (identifier(name) + ".elf")
        self.run([self.cc, *self.glibc.start, *self.cflags(), *flags, *sources,
                  *link_flags, *self.glibc.end, "-o", binary])
        target = self.tree / "usr/bin" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        require(not target.exists(), "duplicate executable: " + name)
        self.run([self.objcopy, "--strip-all", binary, target])
        self.receipt["binaries"].append({"path": "usr/bin/" + name, "size": target.stat().st_size,
                                         "sha256": sha_file(target)})

    def pack(self, output):
        require(self.receipt["binaries"] and self.licenses, "executable and upstream license required")
        materials = self.sdk / "sysroot/usr/share/xos-glibc"
        for name in ("COPYING.LIB", "LICENSES"):
            self.license(materials / name, "glibc/" + name)
        for name in ("COPYING", "COPYING.LIB", "COPYING.RUNTIME"):
            self.license(materials / "compiler-runtime-licenses" / name, "gcc/" + name)
        for name in ("LICENSE", "NOTICE", "licenses/mit_legacy.txt",
                     "licenses/legacy_mit_files.json", "licenses/apache_2_0_legacy.txt",
                     "licenses/mitnc_exceptions.json"):
            self.license(here.parents[2] / name, "xos/" + name)
        self.glibc.check()
        receipt = f"usr/share/{self.port['id']}/build_receipt.json"
        write_json(self.tree / receipt, self.receipt)
        files = []
        for path in sorted(self.tree.rglob("*")):
            if path.is_file():
                relative = path.relative_to(self.tree).as_posix()
                files.append({"path": relative, "type": "file", "size": path.stat().st_size,
                              "sha256": sha_file(path),
                              "role": "executable" if relative.startswith("usr/bin/") else "data"})
        manifest = {
            "format_version": 1, "id": self.package, "revision": 0,
            "upstream_version": self.lock["version"], "target_profile": self.glibc.profile["id"],
            "required_features": sorted(self.features), "runtime_dependencies": [],
            "files": files, "licenses": self.licenses,
            "build_receipt": {"path": receipt, "sha256": sha_file(self.tree / receipt)},
            "source": f"{self.lock['url']} sha256 {self.lock['sha256']}",
        }
        result = pack_package(self.tree, manifest, output)
        verify_package(output, self.glibc.profile, result["sha256"])
        return dict(self.receipt, status="packed_guest_not_run",
                    outputs={"xpk": output.name, "sha256": result["sha256"],
                             "size": result["archive_size"]})


def build_port(filename, build):
    recipe = Path(filename).resolve()
    port = load_json(recipe.parent / "port.json")
    name = identifier(port["package"]["id"]) + "-" + port["upstream_version"] + ".xpk"
    require(Path(name).name == name, "invalid package filename")
    out = required_path("XOS_OUT")
    out.mkdir(parents=True, exist_ok=True)
    output, receipt = out / name, out / "build_receipt.json"
    # Only our two named outputs in a dedicated directory are replaceable.
    require(set(out.iterdir()) <= {output, receipt}, "use a dedicated XOS_OUT per port")
    if receipt.exists():
        require(load_json(receipt).get("package_id") == port["package"]["id"],
                "existing receipt belongs to a different package")
    receipt.unlink(missing_ok=True)
    output.unlink(missing_ok=True)
    with tempfile.TemporaryDirectory(prefix="compile_", dir=out) as scratch:
        work = Path(scratch)
        ctx = local_port(recipe, port, work)
        build(ctx)
        result = ctx.pack(work / name)
        write_json(work / receipt.name, result)
        (work / name).replace(output)
        try:
            (work / receipt.name).replace(receipt)
        except BaseException:
            output.unlink(missing_ok=True)
            raise
        print(json.dumps(result["outputs"]))
