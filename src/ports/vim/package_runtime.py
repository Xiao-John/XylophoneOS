#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Package the complete, receipt-bound Vim runtime as a profile-bound XPK."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'scripts'))
from xypm_format import canonical, check_profile, pack_package, sha_file


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--build', type=Path, required=True)
    p.add_argument('--profile', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    a = p.parse_args()
    receipt_path = a.build / 'receipt.json'
    receipt = json.loads(receipt_path.read_bytes())
    profile = json.loads(a.profile.read_bytes())
    lock = json.loads((Path(__file__).parent / 'source_lock.json').read_bytes())
    if receipt['source_commit'] != lock['commit'] or receipt['source_sha256'] != lock['codeload_sha256']:
        raise ValueError('candidate does not match source lock')
    if receipt['profile_sha256'] != sha_file(a.profile):
        raise ValueError('candidate profile differs')
    if receipt['runtime_guest_path'] != '/usr/share/vim/vim91':
        raise ValueError('candidate runtime path differs from managed package destination')
    runtime = a.build / 'runtime'
    paths = sorted(runtime.rglob('*'))
    if not runtime.is_dir() or any(p.is_symlink() or not (p.is_dir() or p.is_file()) for p in paths):
        raise ValueError('invalid runtime tree')
    files = [p for p in paths if p.is_file()]
    digest = hashlib.sha256()
    for file in files:
        digest.update(file.relative_to(runtime).as_posix().encode() + b'\0' + bytes.fromhex(sha_file(file)))
    if len(files) != receipt['runtime_files'] or digest.hexdigest() != receipt['runtime_tree_sha256']:
        raise ValueError('runtime differs from build receipt')
    license_file = a.build / ('vim-' + lock['commit']) / 'LICENSE'
    if sha_file(license_file) != lock['license_sha256']:
        raise ValueError('upstream license differs from source lock')
    with tempfile.TemporaryDirectory(prefix='xos-vim-xpk-') as folder:
        root = Path(folder)
        vim = root / 'usr/share/vim'
        vim.mkdir(parents=True)
        shutil.copytree(runtime, vim / 'vim91')
        staged_files = sorted(p for p in (vim / 'vim91').rglob('*') if p.is_file())
        staged_digest = hashlib.sha256()
        for file in staged_files:
            staged_digest.update(file.relative_to(vim / 'vim91').as_posix().encode() + b'\0' + bytes.fromhex(sha_file(file)))
        if len(staged_files) != receipt['runtime_files'] or staged_digest.hexdigest() != receipt['runtime_tree_sha256']:
            raise ValueError('runtime changed while staging')
        shutil.copyfile(license_file, vim / 'LICENSE')
        shutil.copyfile(receipt_path, vim / 'build_receipt.json')
        entries = []
        for file in sorted(p for p in vim.rglob('*') if p.is_file()):
            entries.append({'path': file.relative_to(root).as_posix(), 'type': 'file',
                            'size': file.stat().st_size, 'sha256': sha_file(file), 'role': 'data'})
        manifest = {'format_version': 1, 'id': 'xos.vim-runtime', 'upstream_version': lock['version'],
                    'revision': 0, 'target_profile': profile['id'], 'required_features': [],
                    'runtime_dependencies': [], 'files': entries, 'licenses': ['usr/share/vim/LICENSE'],
                    'build_receipt': {'path': 'usr/share/vim/build_receipt.json', 'sha256': sha_file(receipt_path)},
                    'source': 'Vim ' + lock['commit'] + ' codeload sha256:' + lock['codeload_sha256']}
        check_profile(manifest, profile)
        result = pack_package(root, manifest, a.output)
        print(json.dumps({k: v for k, v in result.items() if k != 'manifest'}, indent=2))


if __name__ == '__main__':
    main()
