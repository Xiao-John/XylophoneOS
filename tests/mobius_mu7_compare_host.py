#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Replay the paired release trials and reject mixed measurements."""
from copy import deepcopy
from pathlib import Path
import unittest

from mobius_mu7_compare import compare, labels, read_series


class comparison_tests(unittest.TestCase):
    def setUp(self):
        root = Path(__file__).resolve().parents[1] / 'docs/reports/mobius_release_1228'
        self.before, self.after = [read_series(root / filename)
                                   for filename in ('before.json', 'after.json')]

    def test_release_pair(self):
        results = compare(self.before, self.after)
        for label in labels:
            self.assertEqual(len(results[label]['before_ms']), 2)
            self.assertGreater(results[label]['reduction_pct'], 0)

    def test_mixed_inputs(self):
        for key in ('cpus', 'profile_sha256', 'qemu', 'iso_sha256', 'runner_sha256',
                    'work_disk_backend', 'system_manifest_sha256'):
            with self.subTest(key=key), self.assertRaises(ValueError):
                compare(self.before, {**self.after, key: None})
        with self.assertRaises(ValueError):
            compare(self.before, self.after, storage=True)

    def test_inconsistent_sample(self):
        for path in [('initial_disk_sha256',), ('elapsed_wall_s', 'notes_input'),
                     ('elapsed_wall_s', 'desktop_ready'), ('durations_wall_s', 'demo'),
                     ('after_logout', -1, 'mobius', 'sessions'),
                     ('after_services', -1, 'ipc', 'grants')]:
            changed = deepcopy(self.after)
            row = changed['samples'][0]
            for key in path[:-1]:
                row = row[key]
            row[path[-1]] = 1
            with self.subTest(path=path), self.assertRaises(ValueError):
                compare(self.before, changed)

    def test_changed_pin(self):
        self.after['installed']['controller_pins']['desktop'] = '0' * 64
        with self.assertRaises(ValueError):
            compare(self.before, self.after)

    def test_storage_requires_same_disk_and_consistent_device(self):
        other = deepcopy(self.after)
        other['work_disk_backend'] = 'virtio'
        with self.assertRaises(ValueError):
            compare(self.after, other, storage=True)
        other['storage'].update(backend='virtio_blk_modern', pci_instance=49,
                                dma_remapping='trusted_device_no_iommu')
        self.assertEqual(compare(self.after, other, storage=True)['desktop']['reduction_pct'], 0)
        other['disk_sha256'] = '0' * 64
        with self.assertRaises(ValueError):
            compare(self.after, other, storage=True)


if __name__ == '__main__':
    unittest.main()
