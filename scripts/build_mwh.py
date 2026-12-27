#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the native MWH launcher/broker against one exported system SDK."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
root = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(root / 'scripts'), str(root / 'tests')]
from toolchain import COMMON_FLAGS, X86_FLAGS
from glibc_g1_probe import clean_build_environment
from process_wait_any_guest import system_identity, verify_system_identity


def build(system, out):
    system = system.resolve(strict=True)
    out.mkdir(parents=True, exist_ok=True)
    identity = system_identity(system)
    source_paths = [Path(__file__).resolve(), *(root / 'src/user/mwh').iterdir()]
    sources = {str(p.relative_to(root)): hashlib.sha256(p.read_bytes()).hexdigest()
               for p in source_paths if p.is_file()}
    env, _ = clean_build_environment(os.environ)
    sdk = system / 'sdk'
    cc = 'x86_64-elf-g++'
    headers = subprocess.check_output([cc, '-print-file-name=include'], text=True, env=env).strip()
    libgcc = subprocess.check_output([cc, '-print-libgcc-file-name'], text=True, env=env).strip()
    compiler_version = subprocess.check_output([cc, '--version'], text=True, env=env).splitlines()[0]
    objects = []
    for name in ['linux_elf', 'root_path', 'launcher', 'broker', 'linux_threads', 'linux_signal_frame', 'x11_bridge']:
        obj = out / (name + '.o')
        subprocess.run([cc, *COMMON_FLAGS, *X86_FLAGS, '-fno-builtin', '-nostdinc',
                        '-isystem', str(sdk / 'include'), '-isystem', headers, '-c',
                        str(root / 'src/user/mwh' / (name + '.cpp')), '-o', str(obj)], check=True, env=env)
        objects.append(str(obj))
    binary = out / 'mwh.elf'
    subprocess.run([cc, *X86_FLAGS, '-nostdlib', '-static', '-no-pie',
                    '-Wl,--build-id=none,--no-undefined,-z,noexecstack,-z,max-page-size=4096',
                    '-T', str(sdk / 'user.ld'), str(sdk / 'crt0.o'), *objects, '-Wl,--start-group',
                    *[str(sdk / 'lib' / n) for n in ['libxos.a', 'libxos_loader.a', 'libc.a', 'libm.a']],
                    libgcc, '-Wl,--end-group', '-o', str(binary)], check=True, env=env)
    verify_system_identity(system, identity)
    for name, digest in sources.items():
        if hashlib.sha256((root / name).read_bytes()).hexdigest() != digest:
            raise RuntimeError('MWH source changed during build: ' + name)
    receipt = {'status': 'built_unverified', **identity, 'elf_sha256': hashlib.sha256(binary.read_bytes()).hexdigest(),
               'compiler': compiler_version, 'libgcc_sha256': hashlib.sha256(Path(libgcc).read_bytes()).hexdigest(),
               'sources': sources}
    (out / 'build_receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')
    return binary


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    build(args.system, args.output)
