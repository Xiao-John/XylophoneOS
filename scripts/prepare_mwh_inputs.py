#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Fetch hash-locked Ubuntu test inputs; publish only selected regular ELF bytes."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import subprocess
import tarfile
import tempfile
import urllib.request

root = Path(__file__).resolve().parents[1]


def prepare(output):
    lock = json.loads((root / 'tests/fixtures/mwh/dynamic_inputs.json').read_text())
    output.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix='mwh_input_archives_') as directory:
        for index, archive in enumerate(lock['archives']):
            assert archive['bytes'] <= 10 * 1024 * 1024
            with urllib.request.urlopen(archive['url'], timeout=60) as response:
                data = response.read(archive['bytes'] + 1)
            assert len(data) == archive['bytes'] and hashlib.sha256(data).hexdigest() == archive['sha256']
            package = Path(directory) / f'{index}.deb'
            package.write_bytes(data)
            compressed = subprocess.check_output(['ar', 'p', str(package), 'data.tar.zst'])
            source = Path(directory) / f'{index}.tar.zst'
            source.write_bytes(compressed)
            with subprocess.Popen(['zstd', '-dc', str(source)], stdout=subprocess.PIPE) as process:
                unpacked = process.stdout.read(64 * 1024 * 1024 + 1)
                if len(unpacked) > 64 * 1024 * 1024:
                    process.kill()
                    raise ValueError('package exceeds decompression bound')
                assert process.wait() == 0
            with tarfile.open(fileobj=io.BytesIO(unpacked)) as container:
                for destination, member_name in archive['members'].items():
                    member = container.getmember(member_name)
                    expected = lock['files'][destination]
                    assert member.isreg() and member.size == expected['bytes']
                    content = container.extractfile(member).read(expected['bytes'] + 1)
                    assert len(content) == expected['bytes'] and hashlib.sha256(content).hexdigest() == expected['sha256']
                    path = output / 'rootfs' / destination
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_bytes(content)
    print('MWH_INPUTS_VERIFIED')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    prepare(parser.parse_args().output)
