#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Regression checks for foundation host budget accounting."""

from collections import namedtuple
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import foundation_ecs_preflight as preflight


DISK_USAGE = namedtuple('disk_usage', ('total', 'used', 'free'))


class PreflightTest(unittest.TestCase):
    def setUp(self):
        self.temp = TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.proc = self.root / 'proc'
        self.groups = self.root / 'cgroup'
        (self.proc / 'self').mkdir(parents=True)
        (self.groups / 'user.slice/job.scope').mkdir(parents=True)
        self.write(self.proc, 'self/cgroup', '0::/user.slice/job.scope\n')
        self.write(self.proc, 'self/mountinfo',
                   '25 24 0:23 / /sys/fs/cgroup rw - cgroup2 cgroup rw\n')
        self.write(self.proc, 'meminfo', 'MemTotal: 8388608 kB\nMemAvailable: 6291456 kB\n')
        self.write(self.groups, 'cgroup.controllers', 'cpu memory\n')
        self.write(self.groups, 'user.slice/cpu.max', '400000 100000\n')
        self.write(self.groups, 'user.slice/memory.max', str(7 * 1024 * preflight.MIB))
        self.write(self.groups, 'user.slice/memory.current', str(1 * 1024 * preflight.MIB))
        self.write(self.groups, 'user.slice/job.scope/cpu.max', 'max 100000\n')
        self.write(self.groups, 'user.slice/job.scope/memory.max', 'max\n')

    @staticmethod
    def write(root, name, contents):
        (root / name).write_text(contents)

    def assess(self, disk_free=12 * 1024 * preflight.MIB, additional_disk=4096):
        disk_usage = DISK_USAGE(40 * 1024 * preflight.MIB,
                                40 * 1024 * preflight.MIB - disk_free, disk_free)
        with patch.object(preflight.shutil, 'disk_usage', return_value=disk_usage):
            return preflight.assess(self.root, 3, 4096, additional_disk, 1, 2048, 8192,
                                    proc_root=self.proc, cgroup_root=self.groups,
                                    affinity=lambda _: {0, 1, 2, 3})

    def test_fits_exactly_at_reserved_boundary(self):
        result = self.assess()
        self.assertEqual(result['status'], 'fits')
        self.assertTrue(all(check['fits'] for check in result['checks'].values()))

    def test_tight_ancestor_and_disk_limits_are_reported_separately(self):
        self.write(self.groups, 'user.slice/cpu.max', '350000 100000\n')
        self.write(self.groups, 'user.slice/memory.current', str(2 * 1024 * preflight.MIB))
        result = self.assess(disk_free=12 * 1024 * preflight.MIB - 1)
        self.assertEqual(result['status'], 'over_budget')
        self.assertEqual(result['observed']['cgroup_cpu_limit_millicpus'], 3500)
        self.assertEqual(result['observed']['cgroup_memory_headroom_bytes'],
                         5 * 1024 * preflight.MIB)
        self.assertFalse(any(check['fits'] for check in result['checks'].values()))

    def test_unlimited_cgroup_reports_null(self):
        self.write(self.groups, 'user.slice/cpu.max', 'max 100000\n')
        self.write(self.groups, 'user.slice/memory.max', 'max\n')
        result = self.assess()
        self.assertEqual(result['status'], 'fits')
        self.assertIsNone(result['observed']['cgroup_cpu_limit_millicpus'])
        self.assertIsNone(result['observed']['cgroup_memory_headroom_bytes'])

    def test_subtree_mount_fails(self):
        self.write(self.proc, 'self/mountinfo',
                   '25 24 0:23 /slice /sys/fs/cgroup rw - cgroup2 cgroup rw\n')
        with self.assertRaisesRegex(ValueError, 'complete cgroup'):
            self.assess()

    def test_partial_or_malformed_sources_fail(self):
        self.write(self.groups, 'user.slice/cpu.max', '400000 0\n')
        with self.assertRaisesRegex(ValueError, 'invalid cgroup CPU period'):
            self.assess()
        self.write(self.proc, 'self/cgroup', '0::/../../outside\n')
        with self.assertRaisesRegex(ValueError, 'outside the visible'):
            self.assess()


if __name__ == '__main__':
    unittest.main()
