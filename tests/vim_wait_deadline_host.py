#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise Vim's real input loop across a simulated clock tick on the host."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import tarfile
import tempfile


PORT = Path(__file__).resolve().parents[1] / 'src/ports/vim'
PATCH = PORT / 'patches/0007_nonblocking_wait.patch'

# Simulate the elapsed clock and the terminal boundary. A negative wait wakes
# with input immediately so the unpatched control can expose the bad argument.
FIXTURE = r'''
#include <assert.h>
#include <stddef.h>
#define TRUE 1
#define FALSE 0
typedef unsigned char char_u;
typedef long elapsed_T;
static long elapsed_ms, waits[2];
static int calls, blocking, ready;
static const long p_ut = 20;
#define ELAPSED_INIT(start) ((start) = 0)
#define ELAPSED_FUNC(start) (elapsed_ms - (start))
#define trigger_cursorhold() FALSE
#define typebuf_changed(count) ((count) != 0)
#define before_blocking() (++blocking)
#define input_available() TRUE
#define read_from_input_buf(buf, len) (assert(0), 0)
#define add_to_input_buf(buf, len) ((void)(buf), assert(0))
enum { CSI, KS_EXTRA, KE_CURSORHOLD, K_SPECIAL };

static int capture_wait(long ms, int *interrupted, int ignore_input)
{
    assert(calls < 2 && !*interrupted && !ignore_input);
    waits[calls++] = ms;
    if (ms < 0 || ready)
        return TRUE;
    elapsed_ms += ms;
    return FALSE;
}
'''

CASES = r'''
static void check(int control, long timeout, long elapsed, int input, long first)
{
    calls = blocking = 0;
    ready = input;
    elapsed_ms = elapsed;
    int (*loop)(char_u *, int, long, int, int (*)(long, int *, int), int (*)(int))
        = control ? upstream_inchar_loop : inchar_loop;
    int result = loop(NULL, 0, timeout, 0, capture_wait, NULL);
    assert(calls == (timeout < 0 ? 2 : 1));
    assert(waits[0] == first);
    assert(blocking == (timeout < 0));
    if (timeout < 0)
        assert(waits[1] == -1);
    assert(result == (input || first < 0 || timeout < 0));
}

int main(void)
{
    check(1,  0, 10, 0, -10);
    check(1,  5, 10, 0,  -5);
    check(0,  0,  0, 0,   0);
    check(0,  0, 10, 0,   0);
    check(0,  0, 10, 1,   0);
    check(0,  5, 10, 0,   0);
    check(0, 10, 10, 0,   0);
    check(0, 20, 10, 0,  10);
    check(0, 20,  0, 0,  20);
    check(0, -1, 10, 0,  10);
    check(0, -1, 30, 0,   0);
    return 0;
}
'''


def input_loop(source):
    start = source.index('\ninchar_loop(\n') + 1
    return 'int ' + source[start:source.index('\n}\n', start) + 2] + '\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive', type=Path, required=True)
    args = parser.parse_args()
    lock = json.loads((PORT / 'source_lock.json').read_text())
    if hashlib.sha256(args.archive.read_bytes()).hexdigest() != lock['codeload_sha256']:
        raise ValueError('Vim archive differs from source_lock.json')
    with tarfile.open(args.archive) as archive:
        original = archive.extractfile('vim-' + lock['commit'] + '/src/ui.c').read()
    with tempfile.TemporaryDirectory(prefix='xos_vim_wait_') as folder:
        work = Path(folder)
        source = work / 'src/ui.c'
        source.parent.mkdir()
        source.write_bytes(original)
        subprocess.run(['patch', '-p1', '-i', str(PATCH)], cwd=work, check=True)
        fixture = (FIXTURE + '#define inchar_loop upstream_inchar_loop\n'
                   + input_loop(original.decode()) + '#undef inchar_loop\n'
                   + input_loop(source.read_text()) + CASES)
        compiler = shlex.split(os.environ.get('CC', 'cc'))
        subprocess.run([*compiler, '-std=c11', '-Wall', '-Wextra', '-Werror', '-UNDEBUG',
                        '-DXOS_VIM_TERMINAL', '-x', 'c', '-', '-o', 'probe'],
                       cwd=work, input=fixture, text=True, check=True)
        subprocess.run([str(work / 'probe')], cwd=work, check=True, timeout=5)
    print('PASS Vim inchar_loop: 2 upstream controls, 9 patched cases')


if __name__ == '__main__':
    main()
