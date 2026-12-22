#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the experimental Vim huge terminal candidate against a bound glibc SDK."""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tarfile

ROOT = Path(__file__).resolve().parents[3]
PORT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / 'scripts'))
from xypm_sdk_profile import verify_profile


def sha(path):
    result = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            result.update(block)
    return result.hexdigest()


def run(args, cwd, env, log):
    with log.open('w') as stream:
        subprocess.run([str(arg) for arg in args], cwd=cwd, env=env,
                       stdout=stream, stderr=subprocess.STDOUT, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('archive', 'sdk', 'profile', 'ncurses', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--jobs', type=int, default=4)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    archive = args.archive.resolve(strict=True)
    sdk = args.sdk.resolve(strict=True)
    profile_path = args.profile.resolve(strict=True)
    ncurses = args.ncurses.resolve(strict=True)
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    profile = json.loads(profile_path.read_text())
    binding = verify_profile(profile, 'glibc', sdk)
    sdk_manifest = json.loads((sdk / 'manifest.json').read_text())
    source_lock = json.loads((PORT / 'source_lock.json').read_text())
    if sha(archive) != source_lock['codeload_sha256']:
        raise ValueError('Vim source archive differs from the pinned codeload archive')
    ncurses_report = json.loads((ncurses / 'report.json').read_text())
    ncurses_lib = ncurses / 'build/lib/libncursesw.a'
    ncurses_include = ncurses / 'build/include'
    if (ncurses_report.get('runtime_family') != 'glibc'
            or not ncurses_report.get('inputs_unchanged')
            or not ncurses_report.get('archive_valid')
            or ncurses_report.get('sdk_tree_sha256') != binding['sdk_tree_sha256']
            or ncurses_report.get('sdk_profile_sha256') != sha(profile_path)
            or ncurses_report.get('archive_sha256') != sha(ncurses_lib)):
        raise ValueError('ncurses probe does not match the selected SDK/profile')
    for name, expected in ncurses_report['public_headers_sha256'].items():
        if sha(ncurses_include / name) != expected:
            raise ValueError('ncurses public header differs from its receipt: ' + name)
    compiler_path = shutil.which('x86_64-elf-gcc')
    if compiler_path is None:
        raise ValueError('x86_64-elf-gcc is required')
    compiler = Path(compiler_path).resolve()
    if sha(compiler) != sdk_manifest['tools']['x86_64-elf-gcc']['sha256']:
        raise ValueError('compiler differs from SDK receipt')
    tools = out / 'target_tools'
    tools.mkdir()
    for name in ('as', 'ld'):
        target = shutil.which('x86_64-elf-' + name)
        if target is None:
            raise ValueError('missing cross tool: ' + name)
        (tools / name).symlink_to(Path(target).resolve())
    with tarfile.open(archive, 'r:gz') as source:
        source.extractall(out, filter='data')
    source_dir = out / ('vim-' + source_lock['commit'])
    if sha(source_dir / 'src/auto/configure') != 'cf3f66e842305a749506e9479faab39162105b1c018f8142aed2145d18d3224d':
        raise ValueError('unexpected Vim configure source')
    patches = sorted((PORT / 'patches').glob('*.patch'))
    for patch in patches:
        subprocess.run(['patch', '-p1', '-i', str(patch)], cwd=source_dir, check=True)
    sysroot = sdk / 'sysroot'
    lib = sysroot / 'usr/lib'
    linker = (sysroot / 'user.ld').read_text()
    if '.xos.tty' not in linker:
        if '    .xos.exec :' not in linker:
            raise ValueError('SDK linker script has no recognized tty insertion point')
        linker = linker.replace('    .xos.exec :',
                                '    .xos.tty : ALIGN(8) { KEEP(*(.xos.tty)) } :rodata\n    .xos.exec :')
    linker_path = out / 'user_tty.ld'
    linker_path.write_text(linker)
    flags = [f'--sysroot={sysroot}', f'-B{tools}/', '-nostdinc',
             '-isystem', str(sysroot / 'usr/include'), '-isystem', str(lib / 'compiler-include'),
             '-D_GNU_SOURCE', '-ftls-model=local-exec', '-ffunction-sections', '-fdata-sections',
             f'-ffile-prefix-map={ROOT}=/xos-source',
             f'-ffile-prefix-map={sdk}=/xos-sdk', f'-ffile-prefix-map={ncurses}=/xos-ncurses',
             f'-ffile-prefix-map={out}=/xos-build']
    start = [*flags, '-nostdlib', '-static', '-no-pie', '-Wl,--build-id=none',
             '-Wl,--gc-sections,-z,noexecstack,-z,max-page-size=4096', '-T', str(linker_path),
             *(str(lib / name) for name in ('xos_start.o', 'crti.o', 'crtbegin.o', 'xos_start_c.o'))]
    end = ['-Wl,--start-group', *(str(lib / name) for name in
           ('libc.a', 'libm.a', 'libxos_terminal.a', 'libgcc.a')), '-Wl,--end-group',
           str(lib / 'crtend.o'), str(lib / 'crtn.o')]
    wrapper = out / 'cc-xos'
    wrapper.write_text('#!/bin/sh\nexec ' + shlex.quote(str(compiler)) + ' '
                       + shlex.join(start) + ' "$@" ' + shlex.join(end) + '\n')
    wrapper.chmod(0o755)
    host_cc = shutil.which('cc')
    if host_cc is None:
        raise ValueError('host C compiler is required to identify build platform')
    host = subprocess.check_output([host_cc, '-dumpmachine'], text=True).strip()
    environment = os.environ.copy()
    environment.update({
        'CC': str(wrapper),
        'CPPFLAGS': f'-I{ncurses_include} -DXOS_VIM_MONOTONIC_TIMEOUT -DXOS_VIM_TERMINAL',
        'LDFLAGS': f'-L{ncurses_lib.parent} -Wl,-u,__xos_terminal_restore -Wl,-Map,{out / "link.map"}',
        'vim_cv_uname_output': 'XOS',
        'vim_cv_uname_r_output': '1',
        'vim_cv_uname_m_output': 'x86_64',
        'vim_cv_toupper_broken': 'no',
        'vim_cv_getcwd_broken': 'no',
        'vim_cv_stat_ignores_slash': 'no',
        'vim_cv_memmove_handles_overlap': 'yes',
        'vim_cv_terminfo': 'yes',
        'vim_cv_tgetent': 'zero',
        # The target libc archives contain ENOSYS stubs for these functions.
        'ac_cv_func_mkdtemp': 'no',
    })
    src = source_dir / 'src'
    run(['./configure', '--cache-file=/dev/null', '--host=x86_64-unknown-elf',
         '--build=' + host, '--with-features=huge', '--disable-gui', '--without-x',
         '--with-tlib=ncursesw', '--prefix=/usr'], src, environment, out / 'configure.log')
    # Vim checks flock by linking it.  This libc has a linked ENOSYS stub,
    # so the link probe is insufficient to establish a working file lock.
    config = src / 'auto/config.h'
    config_text = config.read_text()
    if '#define HAVE_FLOCK 1' not in config_text:
        raise ValueError('unexpected flock configuration probe result')
    config_text = config_text.replace('#define HAVE_FLOCK 1', '/* #undef HAVE_FLOCK */')
    if '/* #undef MODIFIED_BY */' not in config_text:
        raise ValueError('unexpected MODIFIED_BY configuration')
    config_text = config_text.replace('/* #undef MODIFIED_BY */', '#define MODIFIED_BY "XylophoneOS"')
    config.write_text(config_text)
    run(['make', '-j' + str(args.jobs), 'COMPILEDBY=XylophoneOS'], src, environment, out / 'make.log')
    # Upstream pathdef.c embeds the absolute compiler flags and host identity
    # in :version. Preserve the actual flags in the private build log and use
    # a portable description in the distributed executable.
    pathdef = src / 'auto/pathdef.c'
    contents = pathdef.read_text()
    for name, value in (('all_cflags', 'XOS cross build; see build receipt'),
                        ('all_lflags', 'XOS static link; see build receipt'),
                        ('compiled_user', 'XylophoneOS'), ('compiled_sys', '')):
        pattern = r'^char_u \*' + name + r' = \(char_u \*\)".*";$'
        contents, count = re.subn(pattern, 'char_u *' + name + ' = (char_u *)"' + value + '";',
                                  contents, flags=re.MULTILINE)
        if count != 1:
            raise ValueError('unexpected generated pathdef field: ' + name)
    pathdef.write_text(contents)
    # Force the final link even on filesystems with coarse timestamp resolution.
    (src / 'vim').unlink()
    run(['make', '-j' + str(args.jobs), 'COMPILEDBY=XylophoneOS', 'vim'], src, environment, out / 'relink.log')
    if verify_profile(profile, 'glibc', sdk) != binding:
        raise ValueError('SDK or profile changed during the build')
    elf = src / 'vim'
    shutil.copyfile(elf, out / 'vim.elf')
    runtime = out / 'runtime'
    shutil.copytree(source_dir / 'runtime', runtime, symlinks=False)
    tree = hashlib.sha256()
    runtime_files = sorted(path for path in runtime.rglob('*') if path.is_file())
    for path in runtime_files:
        tree.update(path.relative_to(runtime).as_posix().encode() + b'\0' + bytes.fromhex(sha(path)))
    receipt = {
        'status': 'cross_linked_guest_not_run',
        'scope': 'experimental huge terminal candidate',
        'source_sha256': sha(archive),
        'source_commit': source_lock['commit'],
        'sdk_manifest_sha256': sha(sdk / 'manifest.json'),
        'profile_sha256': sha(profile_path),
        'disabled_unimplemented_libc': ['mkdtemp', 'flock'],
        'modified_by': 'XylophoneOS',
        'version_build_metadata': 'portable pathdef; details in build logs and receipt',
        'build_recipe_sha256': sha(Path(__file__)),
        'source_lock_sha256': sha(PORT / 'source_lock.json'),
        'ncurses_sha256': sha(ncurses_lib),
        'patches': {patch.name: sha(patch) for patch in patches},
        'linker_script_sha256': sha(linker_path),
        'link_map_sha256': sha(out / 'link.map'),
        'elf_sha256': sha(out / 'vim.elf'),
        'runtime_files': len(runtime_files),
        'runtime_tree_sha256': tree.hexdigest(),
        'runtime_guest_path': '/usr/share/vim/vim91',
        'configure_assumptions': {key: value for key, value in environment.items()
                                  if key.startswith('vim_cv_')},
    }
    (out / 'receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')
    print('Built experimental Vim ELF:', out / 'vim.elf')


if __name__ == '__main__':
    main()
