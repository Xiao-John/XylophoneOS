#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the actual Installer payload on Apple Silicon without installing into /usr/local."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from package_xew_installer import contents, root, verify, read_release_version, sha256
from xypm_format import require
from xew_console_checks import terminal


def exercise(product):
    version = read_release_version(root / 'VERSION')
    digest = sha256(product)
    files = contents(version)
    with TemporaryDirectory(prefix='xew test ') as directory:
        folder = Path(directory)
        cli = verify(product, files, version, folder)
        env = {key: value for key, value in os.environ.items() if not key.startswith('XEW_')}
        env.update(PATH='/usr/bin:/bin:/usr/sbin:/sbin', XEW_INSTANCE=str(folder / 'fresh'),
                   XEW_CPUS=str(min(10, os.cpu_count() or 2)), XEW_MEMORY_MIB='1024')

        def run(*arguments, data=b''):
            return subprocess.run([cli, *arguments], input=data, cwd=folder, env=env, stdout=subprocess.PIPE,
                                  check=True, timeout=65).stdout

        identity = json.loads(files['usr/local/libexec/xew/profile.json'])['build_id']
        require(version.encode() in run('--version') and run('ping') == b'pong\n', 'CLI or guest missing')
        run('start')
        try:
            require(identity.encode() in run('query'), 'wrong embedded XOS')
            with terminal(env, folder, [], 'installed', executable=cli, cwd=folder) as shell:
                shell.expect(b'xsh> ')
                for _ in range(12):
                    shell.command('exec-file /xew/hello', b'hello from file')
            require(b'[smp] event=user_enter' not in shell.output, 'CPU diagnostics in Xsh')
            require(run('exec', 'hello') == b'hello from file\n', 'command failed')
            sample = b'XEW ' + version.encode() + b'\n'
            require(run('exec', '-i', 'cat', data=sample) == sample, 'stdin failed')
            (folder / 'example.txt').write_bytes(sample)
            run('import', folder / 'example.txt', 'installed.txt')
        finally:
            require(b'sync=confirmed' in run('stop'), 'shutdown did not sync')
        run('export', 'installed.txt', folder / 'cold.txt')
        require((folder / 'cold.txt').read_bytes() == sample, 'cold disk read differs')
        require(sha256(product) == digest, 'installer changed during test')
        print(f'PASS XEW pkg version={version} guest={identity} files={len(files)} sha256={digest}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('package', type=Path)
    exercise(parser.parse_args().package.resolve(strict=True))
