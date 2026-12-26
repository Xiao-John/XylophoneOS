#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise reserved TLS setup, DTV allocation failure and cleanup ordering."""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
overlay = root / 'src/ports/glibc/sysdeps/xos'
fixtures = root / 'tests/fixtures/glibc_g1'
with tempfile.TemporaryDirectory(prefix='xos_glibc_tls_') as temp:
    exe = Path(temp) / 'test'
    compiler = os.environ.get('CC', 'cc')
    subprocess.run([compiler, '-std=c11', '-Wall', '-Werror', '-DXOS_GLIBC_THREAD_TEST',
                    '-I', str(fixtures/'tls_mock'), '-I', str(overlay),
                    str(fixtures/'thread_tls_test.c'), str(overlay/'xos_thread_tls.c'),
                    str(overlay/'xos_thread_create.c'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    for mode in ([], ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']):
        subprocess.run([compiler, '-std=c11', '-Wall', '-Werror', '-DXOS_GLIBC_THREAD_TEST',
                        '-DSHARED', '-DXOS_ONLINE_CLOSURE', *mode,
                        '-I', str(fixtures/'tls_mock'), '-I', str(overlay),
                        str(fixtures/'thread_tls_test.c'), str(overlay/'xos_thread_tls.c'),
                        str(overlay/'xos_thread_create.c'), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True, env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0'})
    subprocess.run([compiler, '-std=c11', '-Wall', '-Werror',
                    '-I', str(fixtures/'tls_mock'), '-I', str(overlay),
                    str(fixtures/'static_worker_test.c'), str(overlay/'xos_static_worker.c'),
                    '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('PASS TLS setup, DTV allocation failure and explicit cleanup')
print('PASS static worker stack handoff, callback ownership and cleanup ordering')
print('PASS 128 online DTV reservations, exact exhaustion, cancel, retirement, single drain and reuse; ordinary+ASan/UBSan')
