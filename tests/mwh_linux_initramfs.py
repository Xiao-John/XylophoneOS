# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Small deterministic newc writer for the isolated x86-64 Linux controls."""
from pathlib import PurePosixPath


class newc:
    def __init__(self):
        self._data = bytearray()
        self._names = set()

    def _align(self):
        self._data.extend(b'\0' * (-len(self._data) % 4))

    def add(self, name, mode, body=b'', device=(0, 0)):
        path = PurePosixPath(name)
        if (path.is_absolute() or '..' in path.parts or not path.parts or name != str(path)
                or '\0' in name or name in self._names or name == 'TRAILER!!!'):
            raise ValueError('invalid or duplicate initramfs member: ' + name)
        self._names.add(name)
        self._append(name, mode, body, device)

    def _append(self, name, mode, body, device):
        encoded = name.encode() + b'\0'
        fields = (len(self._names), mode, 0, 0, 1, 0, len(body), 0, 0, *device, len(encoded), 0)
        if len(fields) != 13 or not all(0 <= n <= 0xffffffff for n in fields):
            raise ValueError('invalid newc fields')
        self._data.extend(b'070701' + ''.join(f'{n:08x}' for n in fields).encode())
        self._data.extend(encoded)
        self._align()
        self._data.extend(body)
        self._align()

    def bytes(self):
        size = len(self._data)
        self._append('TRAILER!!!', 0, b'', (0, 0))
        result = bytes(self._data)
        del self._data[size:]
        return result
