#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the PCI observer with host-backed PIO and a private MMIO aperture."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    with tempfile.TemporaryDirectory(prefix='xos_pci_observer_') as folder:
        temp = Path(folder)
        header = temp / 'arch/x86_64/io.hpp'
        header.parent.mkdir(parents=True)
        header.write_text('#pragma once\n#include <xos/types.hpp>\n'
                          'namespace xos::arch { void out_dword(u16,u32); '
                          'u32 in_dword(u16); void out_word(u16,u16); }\n')
        # The fixture owns its virtual aperture. This also works on hosts
        # whose minimum virtual address or native page size exceeds the PC's.
        pc = ROOT / 'src/kernel/platform/pc'
        source = (pc / 'pci.cpp').read_text()
        aperture = 'constexpr u64 reset_mapping_begin = 0x33000000ull - device_max_grants * page_size;'
        assert source.count(aperture) == 1
        port = ('extern "C" unsigned char host_aperture[];\n'
                'const u64 reset_mapping_begin = reinterpret_cast<u64>(host_aperture);')
        (temp / 'pci.cpp').write_text(source.replace(aperture, port))
        binary = temp / 'pci_observer'
        subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-O2', '-g',
                        '-Wall', '-Wextra', '-Werror', '-I', str(temp),
                        '-I', str(ROOT / 'src/kernel/include'), '-I', str(ROOT / 'src/shared/include'),
                        '-I', str(pc), str(temp / 'pci.cpp'),
                        str(ROOT / 'tests/fixtures/ipc_device/pci_observer_host.cpp'),
                        '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == '__main__':
    main()
