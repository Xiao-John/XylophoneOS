#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build a profile-bound Vim executable, complete runtime and xterm XPK."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
PORT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / 'scripts'))
from xypm_format import canonical, check_profile, inspect_elf, pack_package, sha_file
from xypm_sdk_profile import verify_profile
from build_xypm import loadable_identity


def tree_digest(root):
    paths = sorted(root.rglob('*'))
    if not root.is_dir() or any(p.is_symlink() or not (p.is_file() or p.is_dir()) for p in paths):
        raise ValueError('invalid runtime tree')
    files = [p for p in paths if p.is_file()]
    digest = hashlib.sha256()
    for file in files:
        digest.update(file.relative_to(root).as_posix().encode() + b'\0' + bytes.fromhex(sha_file(file)))
    return len(files), digest.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('build', 'ncurses', 'terminfo', 'profile', 'sdk', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--revision', type=int, default=0)
    args = parser.parse_args()
    if not 0 <= args.revision < 2**31:
        parser.error('revision out of range')
    lock = json.loads((PORT / 'source_lock.json').read_bytes())
    ncurses_lock = json.loads((ROOT / 'src/ports/ncurses/source_lock.json').read_bytes())
    profile = json.loads(args.profile.read_bytes())
    verify_profile(profile, 'glibc', args.sdk.resolve(strict=True))
    sdk_manifest = json.loads((args.sdk / 'manifest.json').read_bytes())
    receipt_path = args.build / 'receipt.json'
    receipt = json.loads(receipt_path.read_bytes())
    ncurses_report = args.ncurses / 'report.json'
    ncurses = json.loads(ncurses_report.read_bytes())
    terminfo_receipt = json.loads((args.terminfo / 'receipt.json').read_bytes())
    lib = args.ncurses / 'build/lib/libncursesw.a'
    terminfo = args.terminfo / 'terminfo/x/xterm'
    binary = args.build / 'vim.elf'
    if (receipt['source_sha256'] != lock['codeload_sha256'] or receipt['source_commit'] != lock['commit']
            or receipt['profile_sha256'] != sha_file(args.profile) or receipt['elf_sha256'] != sha_file(binary)
            or receipt['runtime_guest_path'] != '/usr/share/vim/vim91'
            or receipt.get('modified_by') != 'XylophoneOS'
            or receipt.get('build_recipe_sha256') != sha_file(PORT / 'build_probe.py')
            or receipt.get('source_lock_sha256') != sha_file(PORT / 'source_lock.json')):
        raise ValueError('Vim candidate differs from source, profile, ELF or runtime path')
    if (ncurses.get('runtime_family') != 'glibc' or not ncurses.get('archive_valid')
            or not ncurses.get('inputs_unchanged') or ncurses.get('sdk_profile_sha256') != sha_file(args.profile)
            or ncurses.get('source_sha256') != ncurses_lock['sha256']
            or ncurses.get('archive_sha256') != sha_file(lib) or receipt['ncurses_sha256'] != sha_file(lib)):
        raise ValueError('ncurses does not match Vim and selected profile')
    if (terminfo_receipt.get('source_sha256') != ncurses_lock['sha256']
            or terminfo_receipt.get('target_report_sha256') != sha_file(ncurses_report)
            or terminfo_receipt.get('target_library_sha256') != sha_file(lib)
            or terminfo_receipt.get('entry_sha256') != sha_file(terminfo)):
        raise ValueError('terminfo does not match the selected ncurses build')
    expected_tree = receipt['runtime_files'], receipt['runtime_tree_sha256']
    runtime = args.build / 'runtime'
    if tree_digest(runtime) != expected_tree:
        raise ValueError('runtime differs from receipt')
    vim_license = args.build / ('vim-' + lock['commit']) / 'LICENSE'
    ncurses_license = ROOT / 'src/ports/ncurses/upstream/COPYING'
    terminfo_notice = ROOT / 'src/ports/ncurses/upstream/terminfo-source-notice.txt'
    if sha_file(vim_license) != lock['license_sha256'] or sha_file(ncurses_license) != ncurses_lock['notice_sha256']:
        raise ValueError('upstream license differs from source lock')
    inspect_elf(binary)
    with tempfile.TemporaryDirectory(prefix='xos-vim-package-') as folder:
        root = Path(folder)
        def copy(source, destination):
            target = root / destination
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
        objcopy = shutil.which('x86_64-elf-objcopy')
        if not objcopy or sha_file(objcopy) != sdk_manifest['tools']['x86_64-elf-objcopy']['sha256']:
            raise ValueError('objcopy differs from SDK build')
        stripped = root / 'usr/bin/vim'
        stripped.parent.mkdir(parents=True)
        subprocess.run([objcopy, '--strip-debug', str(binary), str(stripped)], check=True)
        if loadable_identity(binary, True) != loadable_identity(stripped, True):
            raise ValueError('debug stripping changed the Vim load image')
        inspect_elf(stripped)
        load_bytes = stripped.read_bytes()
        private_paths = (args.build.resolve(), args.ncurses.resolve(), args.sdk.resolve(), args.terminfo.resolve())
        for private in (*private_paths, Path.home()):
            text = str(private)
            if len(text) > 4 and text.encode() in load_bytes:
                raise ValueError('public Vim ELF contains a host build path')
        hostname = socket.gethostname()
        if len(hostname) > 6 and hostname.encode() in load_bytes:
            raise ValueError('public Vim ELF contains the build host name')
        copy(terminfo, 'usr/share/terminfo/x/xterm')
        for patch in sorted((PORT / 'patches').glob('*.patch')):
            if receipt['patches'].get(patch.name) != sha_file(patch):
                raise ValueError('Vim patch differs from build receipt: ' + patch.name)
            copy(patch, 'usr/share/vim/xos-modifications/' + patch.name)
        if set(receipt['patches']) != {p.name for p in (PORT / 'patches').glob('*.patch')}:
            raise ValueError('Vim patch set differs from build receipt')
        copy(PORT / 'build_probe.py', 'usr/share/vim/xos-modifications/build_probe.py')
        copy(PORT / 'source_lock.json', 'usr/share/vim/xos-modifications/source_lock.json')
        copy(ROOT / 'LICENSE', 'usr/share/vim/xos-modifications/LICENSE_XOS')
        runtime_target = root / 'usr/share/vim/vim91'
        runtime_target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copytree(runtime, runtime_target)
        if tree_digest(runtime_target) != expected_tree:
            raise ValueError('runtime changed during staging')
        licenses = ['usr/share/licenses/thirdparty.vim/VIM_LICENSE',
                    'usr/share/licenses/thirdparty.vim/NCURSES_COPYING',
                    'usr/share/licenses/thirdparty.vim/TERMINFO_NOTICE',
                    'usr/share/licenses/thirdparty.vim/GPL-2.0',
                    'usr/share/licenses/thirdparty.vim/GPL-3.0']
        for src, dest in zip((vim_license, ncurses_license, terminfo_notice,
                              ROOT / 'src/ports/qt6/licenses/GPL-2.0-only.txt',
                              ROOT / 'src/ports/qt6/licenses/GPL-3.0-only.txt'), licenses):
            copy(src, dest)
        sdk_notices = {
            'usr/share/xos-glibc/COPYING.LIB': 'GLIBC_COPYING.LIB',
            'usr/share/xos-glibc/LICENSES': 'GLIBC_LICENSES',
            'usr/share/xos-glibc/compiler-runtime-licenses/COPYING': 'GCC_COPYING',
            'usr/share/xos-glibc/compiler-runtime-licenses/COPYING.LIB': 'GCC_COPYING.LIB',
            'usr/share/xos-glibc/compiler-runtime-licenses/COPYING.RUNTIME': 'GCC_COPYING.RUNTIME',
        }
        for source, filename in sdk_notices.items():
            path = args.sdk / 'sysroot' / source
            if sdk_manifest['artifacts'].get(source) != sha_file(path):
                raise ValueError('SDK license material differs from manifest: ' + source)
            destination = 'usr/share/licenses/thirdparty.vim/' + filename
            copy(path, destination)
            licenses.append(destination)
        provenance = {'format_version': 1, 'package': 'thirdparty.vim', 'revision': args.revision,
                      'vim_build': receipt, 'vim_build_receipt_sha256': sha_file(receipt_path),
                      'ncurses_source_sha256': ncurses_lock['sha256'],
                      'ncurses_report_sha256': sha_file(ncurses_report), 'ncurses_archive_sha256': sha_file(lib),
                      'terminfo_receipt_sha256': sha_file(args.terminfo / 'receipt.json'),
                      'terminfo_sha256': sha_file(terminfo), 'profile_sha256': sha_file(args.profile),
                      'public_elf_sha256': sha_file(stripped), 'objcopy_sha256': sha_file(objcopy),
                      'strip': 'strip-debug; load image equal except ELF section-table header fields'}
        receipt_dest = 'usr/share/vim/build_receipt.json'
        (root / receipt_dest).write_bytes(canonical(provenance))
        entries = []
        for file in sorted(p for p in root.rglob('*') if p.is_file()):
            name = file.relative_to(root).as_posix()
            entries.append({'path': name, 'type': 'file', 'size': file.stat().st_size,
                            'sha256': sha_file(file), 'role': 'executable' if name == 'usr/bin/vim' else 'data'})
        manifest = {'format_version': 1, 'id': 'thirdparty.vim', 'upstream_version': lock['version'],
                    'revision': args.revision, 'target_profile': profile['id'],
                    'required_features': ['stdio', 'heap', 'file_io', 'directories', 'static_tls'],
                    'runtime_dependencies': [], 'files': entries,
                    'licenses': licenses + ['usr/share/vim/xos-modifications/LICENSE_XOS',
                                            'usr/share/vim/vim91/pack/dist/opt/editorconfig/LICENSE',
                                            'usr/share/vim/vim91/pack/dist/opt/editorconfig/LICENSE.PSF'],
                    'build_receipt': {'path': receipt_dest, 'sha256': sha_file(root / receipt_dest)},
                    'source': 'Vim ' + lock['commit'] + ' codeload sha256:' + lock['codeload_sha256']}
        check_profile(manifest, profile)
        result = pack_package(root, manifest, args.output)
        print(json.dumps({k: v for k, v in result.items() if k != 'manifest'}, indent=2))


if __name__ == '__main__':
    main()
