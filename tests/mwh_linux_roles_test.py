# SPDX-License-Identifier: LicenseRef-MITNC-1.0
import importlib.util
from pathlib import Path
import unittest
spec = importlib.util.spec_from_file_location('sample', Path(__file__).resolve().parents[1]/'scripts/mwh_linux_sample.py')
m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)

class role_tests(unittest.TestCase):
    def test_roles_and_path_boundary(self):
        root = Path('/opt/wechat')
        self.assertEqual(m.role_for('/opt/wechat/WeChatAppEx', b'app --type=utility --secret=ignored\0', root), ('wmpf_utility', True))
        self.assertEqual(m.role_for('/opt/wechat/wechat', b'', root), ('client', True))
        self.assertEqual(m.role_for('/opt/wechat/RadiumWMPF/runtime/WeChatAppEx', b'app\0--type=gpu-process\0--secret=ignored', root), ('wmpf_gpu-process', True))
        self.assertEqual(m.role_for('/opt/wechat-copy/wechat', b'', root), ('auxiliary', False))
        self.assertEqual(m.role_for('/opt/wechat/WeChatAppEx', b'app\0--type=private/path', root), ('wmpf_unknown', True))
    def test_metric_peaks_are_not_last_sample(self):
        peaks = {}
        m.add_sample(peaks, 'client', dict(processes=1, threads=64, fds=200, rss_kib=100, pss_kib=80))
        m.add_sample(peaks, 'client', dict(processes=1, threads=20, fds=300, rss_kib=50, pss_kib=40))
        self.assertEqual(peaks['client'], dict(processes=1, threads=64, fds=300, rss_kib=100, pss_kib=80))

if __name__ == '__main__': unittest.main()
