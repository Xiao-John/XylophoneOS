#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Capture the actual Vim feature list from a target guest."""
import argparse
from contextlib import closing
import json
from pathlib import Path
import re
import tempfile

from native_tls_guest import Guest, boot, command, create_fat32, sha
from xypm_image import Disk


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'vim', 'output'):
        p.add_argument('--' + name, type=Path, required=True)
    a = p.parse_args()
    out = a.output.resolve(); out.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'system_sha256': sha(a.system / 'xos-install.iso'),
              'vim_sha256': sha(a.vim), 'test_sha256': sha(Path(__file__))}
    try:
        with tempfile.TemporaryDirectory(prefix='xos-vim-features-') as folder:
            folder = Path(folder); disk = folder / 'work.img'; create_fat32(disk, 512)
            with closing(Disk(disk, folder)) as fat: fat.command('import', '/vim', a.vim)
            with closing(Guest(a.system / 'xos-install.iso', 'vim_features', iso=True, work_disk=disk,
                               log_dir=out)) as guest:
                boot(guest)
                row = command(guest, 'exec-file /vim --version', b'kind=exited code=', timeout=120)
                (out / 'version.log').write_bytes(row)
                if b'kind=exited code=0' not in row or b'Modified by XylophoneOS' not in row:
                    raise AssertionError('Vim version failed')
                match = re.search(rb'Features included \(\+\) or not \(-\):\s*(.*?)\s*\s*system vimrc', row, re.S)
                if not match:
                    raise AssertionError('cannot locate feature list')
                features = re.findall(rb'(?<!\S)(\+\+|\+|-)([a-zA-Z0-9_]+)', match[1])
                if len(features) < 100 or len(features) != len({name for _, name in features}):
                    raise AssertionError('feature listing incomplete or duplicate')
                report['features'] = {name.decode(): sign != b'-' for sign, name in features}
                report['status'] = 'version_output_only'
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2, sort_keys=True) + '\n')
    print('Captured', len(report['features']), 'guest feature flags')


if __name__ == '__main__':
    main()
