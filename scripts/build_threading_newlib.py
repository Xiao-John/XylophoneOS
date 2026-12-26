# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build a private newlib 4.6 prefix with real retargetable locks and __getreent."""
import argparse
import hashlib
import json
import os
import shlex
from pathlib import Path
import shutil
import subprocess
from newlib_patches import apply_patches, patch_root
from archive_provenance import capture_build
from archive_member_map import stream_digest
from newlib_source import extract, load_lock, lock_path, snapshot
ROOT = Path(__file__).resolve().parents[1]
SOURCE_SHA256 = load_lock()['archive_sha256']

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive', type=Path, required=True)
    parser.add_argument('--output', type=Path, default=ROOT / '.cache/xos_seed/threading_newlib')
    parser.add_argument('--jobs', type=int, default=8, help='positive parallel build job count (default: 8)')
    args = parser.parse_args()
    if not 1 <= args.jobs <= 64:
        parser.error('--jobs must be in 1..64')
    if args.output.is_symlink():
        parser.error('output must be a new real directory')
    work = args.output.resolve()
    # An old extracted tree/build directory is not authenticated by the input
    # archive's hash. Refuse it rather than running a cached configure/Makefile.
    work.mkdir(parents=True, exist_ok=False)
    work.chmod(0o700)
    inputs = work / 'inputs'
    inputs.mkdir()
    source = extract(snapshot(args.archive, inputs), work)
    apply_patches(source)
    tools = work / 'target_tools'
    tools.mkdir(exist_ok=True)
    for tool in ['as', 'ld']:
        path = tools / tool
        if not path.exists():
            path.symlink_to(shutil.which('x86_64-elf-' + tool))
    build, prefix = work / 'build', work / 'prefix'
    build.mkdir(exist_ok=True)
    commands = []
    def run(command, log, cwd):
        commands.append([str(x) for x in command])
        with (work / log).open('w') as output:
            subprocess.run(command, check=True, cwd=cwd, env=env, stdout=output, stderr=subprocess.STDOUT)
    env = os.environ.copy()
    env.pop('COMPILER_PATH', None)
    patches = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(patch_root.glob('*.patch'))}
    build_id = hashlib.sha256(json.dumps({'source': SOURCE_SHA256,
        'source_lock': stream_digest(lock_path), 'patches': patches,
        'script': hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        'capture_generator': hashlib.sha256((ROOT / 'scripts/archive_provenance.py').read_bytes()).hexdigest(),
        'compiler': hashlib.sha256(Path(shutil.which('x86_64-elf-gcc')).read_bytes()).hexdigest()}, sort_keys=True).encode()).hexdigest()
    capture = capture_build(work, build_id, 'newlib-mixed-source-declarations')
    compiler = shlex.join([*capture.launcher(), 'x86_64-elf-gcc', '-B' + str(tools) + '/'])
    env.update(CC_FOR_TARGET=compiler,
               CCAS_FOR_TARGET=compiler,
               CFLAGS_FOR_TARGET='-O2 -g -mno-red-zone -D__DYNAMIC_REENT__')
    run([str(source / 'configure'), '--target=x86_64-elf', '--prefix=' + str(prefix),
         '--disable-multilib', '--disable-newlib-supplied-syscalls', '--disable-libgloss',
         '--enable-newlib-retargetable-locking', '--enable-newlib-global-atexit',
         '--enable-newlib-global-stdio-streams', '--disable-newlib-io-long-double',
         '--disable-newlib-io-long-long', '--disable-newlib-io-c99-formats',
         '--disable-newlib-io-pos-args'], 'configure.log', build)
    run(['make', '-j' + str(args.jobs)], 'make.log', build)
    run(['make', 'install'], 'install.log', build)
    archive_manifests = capture.archives(prefix)
    artifacts = {str(p.relative_to(prefix)): hashlib.sha256(p.read_bytes()).hexdigest()
                 for p in prefix.rglob('*') if p.is_file()}
    (work / 'receipt.json').write_text(json.dumps({'source_sha256': SOURCE_SHA256,
        'source_lock_sha256': stream_digest(lock_path),
        'build_id': build_id, 'archive_manifests': archive_manifests, 'patches': patches,
        'commands': commands, 'environment': {k: env[k] for k in ['CC_FOR_TARGET', 'CCAS_FOR_TARGET', 'CFLAGS_FOR_TARGET']},
        'artifacts': artifacts}, indent=2) + '\n')
    print(prefix)
if __name__ == '__main__':
    main()
