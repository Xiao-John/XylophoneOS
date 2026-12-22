#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise Vim's actual monotonic timeout arithmetic in the target guest."""
import argparse
from contextlib import closing
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from native_tls_guest import Guest, boot, command, create_fat32, transfer

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from xypm_sdk_profile import verify_profile


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'candidate', 'sdk', 'profile', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    image = args.system / 'xos-install.iso'
    receipt = json.loads((args.candidate / 'receipt.json').read_text())
    profile = json.loads(args.profile.read_text())
    binding = verify_profile(profile, 'glibc', args.sdk)
    source = args.candidate / ('vim-' + receipt['source_commit']) / 'src'
    header = source / 'xos_regexp_timeout.h'
    fixture = ROOT / 'tests/fixtures/vim/regexp_timeout_probe.c'
    if (receipt['sdk_manifest_sha256'] != sha(args.sdk / 'manifest.json')
            or receipt['profile_sha256'] != sha(args.profile)
            or receipt['elf_sha256'] != sha(args.candidate / 'vim.elf')):
        raise ValueError('candidate does not match SDK, profile and ELF')
    for name, expected in receipt['patches'].items():
        if sha(ROOT / 'src/ports/vim/patches' / name) != expected:
            raise ValueError('candidate patch differs from current source: ' + name)
    report = {
        'status': 'failed',
        'scope': 'timeout arithmetic boundaries and clock failure with a controlled clock on target',
        'image_sha256': sha(image),
        'candidate_vim_sha256': receipt['elf_sha256'],
        'fixture_sha256': sha(fixture),
        'header_sha256': sha(header),
        'checks': [],
    }
    try:
        probe = output / 'probe.elf'
        with (output / 'compile.log').open('w') as log:
            subprocess.run([str((args.candidate / 'cc-xos').resolve()),
                            '-I', str(source.resolve()), str(fixture), '-o', str(probe)],
                           stdout=log, stderr=subprocess.STDOUT, check=True)
        if verify_profile(profile, 'glibc', args.sdk) != binding:
            raise ValueError('SDK changed while building the timeout probe')
        report['probe_sha256'] = sha(probe)
        with tempfile.TemporaryDirectory(prefix='xos-vim-timeout-') as folder:
            disk = Path(folder) / 'work.img'
            create_fat32(disk, 512)
            transfer(disk, 'import', '/probe', probe)
            with closing(Guest(image, 'vim_timeout', iso=True, work_disk=disk, log_dir=output)) as guest:
                boot(guest)
                result = command(guest, 'exec-file /probe', b'kind=exited code=', timeout=60)
                (output / 'guest.log').write_bytes(result)
                if b'VIM_TIMEOUT_BOUNDARY_PASS cases=12' not in result or b'kind=exited code=0' not in result:
                    raise AssertionError('target timeout boundary probe failed')
        report['checks'].append('controlled_clock_boundaries_and_failures')
        report['status'] = 'passed'
    except BaseException as error:
        report['error'] = str(error)
        raise
    finally:
        (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS Vim timeout boundary guest probe')


if __name__ == '__main__':
    main()
