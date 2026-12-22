#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
import importlib.util
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location('mwh_inputs', Path(__file__).resolve().parents[1] / 'scripts/mwh_inputs.py')
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)


class input_tests(unittest.TestCase):
    def test_inventory_and_bounds(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'app').write_bytes(b'abc')
            (root / 'alias').symlink_to('app')
            result = m.inventory(root, ['alias'], 'test', '1')
            self.assertEqual(result['files'][0]['sha256'], 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad')
            self.assertEqual(result['files'][0]['resolved_path'], 'app')
            self.assertEqual(result['runtime_observation'], 'not_run')
            for paths in ([], ['app', 'app'], ['../escape'], [str(root / 'app')]):
                with self.assertRaises(ValueError):
                    m.inventory(root, paths, 'test', '1')
            (root / 'outside').symlink_to('/etc/hosts')
            with self.assertRaises(ValueError):
                m.inventory(root, ['outside'], 'test', '1')
            (root / 'bad').write_bytes(b'\x7fELF')
            with self.assertRaises(ValueError):
                m.inventory(root, ['bad'], 'test', '1')

    def test_budget(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'big'
            with path.open('wb') as stream:
                stream.truncate(m.MAX_BYTES + 1)
            with self.assertRaises(ValueError):
                m.inventory(tmp, ['big'], 'test', '1')


if __name__ == '__main__':
    unittest.main()
