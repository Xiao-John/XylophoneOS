# SPDX-License-Identifier: LicenseRef-MITNC-1.0
from pathlib import Path
import importlib.util
import unittest
spec=importlib.util.spec_from_file_location('trace',Path(__file__).resolve().parents[1]/'scripts/mwh_linux_trace.py')
m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
class trace_tests(unittest.TestCase):
    def test_resumed_is_not_double_counted(self):
        text=b'4  1.000000 futex(0, <unfinished ...>\n5  1.000001 write(1, ""..., 4) = 4 <0.000001>\n4  1.000010 <... futex resumed>) = -1 ETIMEDOUT <0.000010>\napp log\n'
        r=m.summarize(text)
        self.assertEqual(r['started_calls'],{'futex':1,'write':1})
        self.assertEqual(r['error_returns'],{'futex:ETIMEDOUT':1})
        self.assertEqual(r['incomplete_by_tid'],{})
        self.assertEqual(r['unmatched_lines'],1)
    def test_stderr_prefixes(self):
        r=m.summarize(b'1.000000 brk(NULL) = 0\n[pid 42] 1.000001 read(3, <unfinished ...>\n[pid 42] 1.000002 <... read resumed>) = 0\n')
        self.assertEqual(r['started_calls'],{'brk':1,'read':1})
        self.assertEqual(r['incomplete_by_tid'],{})
if __name__=='__main__':unittest.main()
