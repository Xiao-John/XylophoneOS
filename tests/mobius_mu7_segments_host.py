#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Regression checks for paired MU7 launch measurements."""
import json
from pathlib import Path
import shutil
import tempfile
import unittest

from mobius_mu7_segments import analyze, milliseconds, replay, report_dir, split_sample


class segment_tests(unittest.TestCase):
    def setUp(self):
        self.report = json.loads((report_dir / 'startup.json').read_bytes())
        self.sample = self.report['samples'][0]
        self.disk = self.sample['initial_disk_sha256']

    def test_paired_results(self):
        result = replay(report_dir)
        self.assertEqual(result['reopened_minus_notes_ms'], [1858, -4161, -9910, 14487, 4911])
        self.assertEqual(result['paired_median_ms'], 1858)
        self.assertEqual(result['faster_reopens'], 2)
        notes = result['summary']['notes']
        self.assertEqual(notes['median_ms']['opening_to_started'], 50718)
        self.assertEqual(notes['median_share_pct'], 86.34)
        self.assertEqual(result['samples_ms'][0]['notes']['scanout_to_key_log'], 150)

    def test_reconstruction(self):
        for row in self.report['samples']:
            for spans in split_sample(row).values():
                segments = [value for name, value in spans.items() if name not in ('total', 'scanout_to_key_log')]
                self.assertEqual(sum(segments), spans['total'])

    def test_changed_data(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp) / 'report'
            shutil.copytree(report_dir, folder)
            (folder / 'events.txt').write_text('changed')
            with self.assertRaisesRegex(ValueError, 'manifest'):
                replay(folder)

    def test_round_order(self):
        self.report['samples'].reverse()
        with self.assertRaisesRegex(ValueError, 'ordered'):
            analyze(self.report, self.disk)

    def test_mixed_inputs(self):
        for key, value in (('initial_disk_sha256', 'other'), ('online_cpus', 4)):
            with self.subTest(key=key):
                old = self.sample[key]
                self.sample[key] = value
                with self.assertRaisesRegex(ValueError, 'mixed'):
                    analyze(self.report, self.disk)
                self.sample[key] = old

    def test_reused_child(self):
        self.sample['launches'][2]['pid'] = self.sample['launches'][1]['pid']
        with self.assertRaisesRegex(ValueError, 'distinct'):
            split_sample(self.sample)

    def test_order(self):
        self.sample['elapsed_wall_s']['notes_opening'] = self.sample['elapsed_wall_s']['notes_ready']
        with self.assertRaisesRegex(ValueError, 'order'):
            split_sample(self.sample)

    def test_elapsed_mismatch(self):
        self.sample['durations_wall_s']['demo_to_start'] += .001
        with self.assertRaisesRegex(ValueError, 'durations'):
            split_sample(self.sample)

    def test_invalid_time(self):
        for value in (-.001, True, '42', float('nan'), float('inf'), .0001):
            with self.subTest(value=value):
                with self.assertRaises(ValueError):
                    milliseconds(value)


if __name__ == '__main__':
    unittest.main()
