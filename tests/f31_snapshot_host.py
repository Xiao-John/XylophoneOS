#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Reproduce the two F31 source snapshots from local history in a fresh directory."""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from shell_launch_support import bind_system
from xypm_format import require

COMPONENT = '2bec1d71b39e82400b6b2985aa7696e8d0d97b73'
DESKTOP = 'a5e2f672a6592357164bef45a8439da275772337'
ARM = 'b2b578c5ae26385a2dd393395c397d55ae99e117'
MERGED = '45733ff9252b58f76cd9a671b4fb0b02e0e01c46'
ARCHIVE = ('LICENSE', 'NOTICE', 'Makefile', 'VERSION', 'config', 'docs/releases/release_0_0_2_1103.json',
           'licenses', 'scripts', 'src', 'tests')
FIXTURE = 'tests/fixtures/f31_native_rebuild/'
COMMON = ('scripts/build_binutils.py', 'tests/f31_binutils_elf.py', 'tests/f31_native_rebuild_guest.py',
          FIXTURE + 'rebuild.mk')
KERNEL = ('tests/f31_boot_media_host.py', 'tests/f31_kernel_inputs.py', 'tests/f31_kernel_inputs_host.py',
          'tests/f31_native_inputs_host.py', FIXTURE + 'boot_media.c', FIXTURE + 'kernel.mk',
          FIXTURE + 'kernel.specs')


def merged_tree(env, desktop=DESKTOP, arm=ARM, expected=MERGED):
    # The integration preview was a tree, never a commit. Recompute it in a
    # temporary object store. No checkout, index, refs or worktree writes.
    def git(*args, data=None):
        return subprocess.check_output(['git', *args], cwd=ROOT, input=data, env=env)

    def replace(tree, path, blob):
        name, _, remaining = path.partition('/')
        entries = git('ls-tree', '-z', tree).split(b'\0')
        for index, row in enumerate(entries[:-1]):
            prefix, basename = row.split(b'\t', 1)
            if basename == name.encode():
                mode, kind, current = prefix.split()
                updated = replace(current, remaining, blob) if remaining else blob
                entries[index] = b' '.join((mode, kind, updated)) + b'\t' + basename
                return git('mktree', '-z', data=b'\0'.join(entries)).strip()
        raise ValueError('missing merge path: ' + path)

    result = subprocess.run(['git', '-c', 'merge.conflictStyle=merge', 'merge-tree', '--write-tree',
                             '--name-only', desktop, arm], cwd=ROOT, capture_output=True, env=env, text=True)
    abi = 'docs/contracts/abi_registry.md'
    licenses = 'licenses/components.json'
    domain = 'src/kernel/arch/x86_64/execution_domain.inc'
    processes = 'src/kernel/arch/x86_64/execution_processes.inc'
    lines = result.stdout.partition('\n\n')[0].splitlines()
    require(result.returncode == 1 and lines[1:] == [abi, licenses, domain],
            'the preview merge requires both parents, their history and the expected conflict set')
    tree = lines[0]
    conflict = r'^<<<<<<< ' + re.escape(desktop) + r'\n(.*?)^=======\n(.*?)^>>>>>>> ' + re.escape(arm) + r'\n'

    def resolve(match):
        left, right = match.groups()
        if name == domain:
            return left.replace('frame->rsi', 'frame->second')
        if name == licenses:
            return left + '      }\n    },\n    {\n' + right
        return '\n' + left + right.replace('op35 以上未分配。\n', '')

    for name in (abi, licenses, domain, processes):
        source = git('show', tree + ':' + name).decode()
        if name == processes:
            source = source.replace('initial->rax = 0;', 'initial->result = 0;')
        else:
            source = re.sub(conflict, resolve, source, flags=re.M | re.S)
        blob = git('hash-object', '-w', '--stdin', data=source.encode()).strip()
        tree = replace(tree, name, blob).decode()
    require(tree == expected, 'unexpected integration tree')
    return tree


def copy_inputs(folder, names):
    for name in names:
        path = folder / name
        path.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / name, path)


def snapshot(args):
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    objects = subprocess.check_output(['git', 'rev-parse', '--path-format=absolute', '--git-path', 'objects'],
                                      cwd=ROOT, text=True).strip()
    kernel = args.target == 'kernel'
    with tempfile.TemporaryDirectory() as scratch:
        env = dict(os.environ, GIT_NO_LAZY_FETCH='1', GIT_OBJECT_DIRECTORY=scratch,
                   GIT_ALTERNATE_OBJECT_DIRECTORIES=objects)
        revision = merged_tree(env) if kernel else COMPONENT
        with subprocess.Popen(['git', 'archive', revision, '--', *ARCHIVE],
                              stdout=subprocess.PIPE, cwd=ROOT, env=env) as process:
            with tarfile.open(fileobj=process.stdout, mode='r|') as archive:
                archive.extractall(output, filter='data')
            require(process.wait() == 0, 'could not extract the F31 source archive')
    copy_inputs(output, COMMON + (KERNEL if kernel else ()))
    system = args.system
    if system is None:
        system = output / 'build' / ('integration_1228c' if kernel else 'f31_ata3')
        subprocess.run([sys.executable, '-B', 'scripts/build.py', '--quiet-demos-on-launch',
                        '--output-dir', system], cwd=output, check=True)
    metadata = bind_system(system, output)
    expected = 'a869e4fb6ef42133' if kernel else 'e1eb5cc5f4089db7'
    require(metadata['build_id'] == expected, 'F31 source identity differs')
    # These external drivers postdate the frozen system build.
    extra = ('tests/f31_kernel_rebuild_guest.py', 'tests/f31_kernel_load_guest.py') if kernel else (
        'tests/f31_native_inputs_host.py',)
    copy_inputs(output, extra)
    print('PASS', args.target, revision, expected, len(metadata['sources']), 'verified sources')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--target', choices=('components', 'kernel'), required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--system', type=Path, help='check an existing build instead of compiling again')
    snapshot(parser.parse_args())
