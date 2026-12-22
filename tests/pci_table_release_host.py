#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check the production renewable-PCI leaf release with controlled page tables."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    source = (ROOT / 'src/kernel/arch/x86_64/paging.cpp').read_text()
    begin = source.index('memory_result unmap_pci_device_page(')
    body = source.index('{', begin)
    depth = 1
    end = body + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    with tempfile.TemporaryDirectory(prefix='xos_pci_leaf_') as directory:
        output = Path(directory)
        (output / 'pci_table_release.inc').write_text(source[begin:end])
        binary = output / 'pci_leaf'
        subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-g',
                        '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-omit-frame-pointer', '-I', str(output),
                        '-I', str(ROOT / 'src/kernel/include'), '-I', str(ROOT / 'src/shared/include'),
                        str(ROOT / 'tests/fixtures/ipc_device/pci_table_release_host.cpp'),
                        '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True,
                       env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1',
                                UBSAN_OPTIONS='halt_on_error=1'))


if __name__ == '__main__':
    main()
