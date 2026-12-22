#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Bound a separate strace observation by elapsed time and capture bytes."""
import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import re
import selectors
import signal
import subprocess
import time

def summarize(data):
    calls, pending, errors = {}, {}, {}
    unmatched = 0
    for line in data.decode('utf-8', errors='replace').splitlines():
        prefix = r'^(?:(?:\[pid\s+(\d+)\]|(\d+))\s+)?(\d+\.\d+)\s+'
        match = re.match(prefix + r'(\w+)\(', line)
        resumed = re.match(prefix + r'<\.\.\. (\w+) resumed>', line)
        if match:
            first, second, _, name = match.groups()
            tid = first or second or "initial"
            calls[name] = calls.get(name, 0)+1
            if '<unfinished ...>' in line:
                pending[tid] = name
        elif resumed:
            first, second, _, name = resumed.groups()
            tid = first or second or "initial"
            pending.pop(tid, None)
        else:
            unmatched += 1
            continue
        error = re.search(r'= -1 ([A-Z][A-Z0-9]+)', line)
        if error:
            key = name + ':' + error[1]
            errors[key] = errors.get(key, 0)+1
    return dict(started_calls=calls, error_returns=errors, incomplete_by_tid=pending,
                unmatched_lines=unmatched)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--seconds', default=12, type=int)
    parser.add_argument('--max-bytes', default=8*1024*1024, type=int)
    parser.add_argument('command', nargs=argparse.REMAINDER)
    args = parser.parse_args()
    command = args.command[1:] if args.command[:1] == ['--'] else args.command
    if not command or not 1 <= args.seconds <= 30 or not 4096 <= args.max_bytes <= 32*1024*1024:
        parser.error('command required; seconds 1..30; bytes 4096..33554432')
    args.output.mkdir(parents=True, exist_ok=False)
    version = subprocess.check_output(['strace','-V'],text=True).splitlines()[0]
    invocation = ['strace','-f','-ttt','-T','-s','0',*command]
    process = subprocess.Popen(invocation,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE,start_new_session=True)
    started = time.monotonic()
    data = bytearray()
    reason = 'time_budget'
    selector = selectors.DefaultSelector()
    selector.register(process.stderr,selectors.EVENT_READ)
    try:
        while True:
            remaining = args.seconds-(time.monotonic()-started)
            if remaining <= 0:
                break
            ready = selector.select(min(remaining,0.2))
            if not ready:
                if process.poll() is not None:
                    reason='tracer_exited'
                    break
                continue
            chunk = os.read(process.stderr.fileno(), min(65536,args.max_bytes-len(data)))
            if not chunk:
                reason='eof'
                break
            data.extend(chunk)
            if len(data) == args.max_bytes:
                reason='byte_budget'
                break
    finally:
        selector.close()
        try: os.killpg(process.pid,signal.SIGINT)
        except ProcessLookupError: pass
        try: process.wait(timeout=2)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid,signal.SIGKILL)
            process.wait(timeout=2)
        process.stderr.close()
    (args.output/'trace.log.gz').write_bytes(gzip.compress(data,mtime=0))
    report = dict(version=1,status='observed_subset',strace_version=version,
                  argv=invocation,elapsed_seconds=time.monotonic()-started,end_reason=reason,
                  tracer_exit=process.returncode,captured_bytes=len(data),max_bytes=args.max_bytes,
                  summary=summarize(data),
                  limitations=['ptrace changes timing and may affect sandbox or crash handlers',
                               'unlogged test invocation only; no application success inferred',
                               'stopping at a budget can truncate a line or in-flight syscall',
                               'trace includes application stderr; string payload length is zero',
                               'resource peaks must come from an untraced run'])
    (args.output/'report.json').write_text(json.dumps(report,indent=2)+'\n')
    (args.output/'manifest.json').write_text(json.dumps({'version':1,'files':{
        p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in args.output.iterdir()
        if p.name!='manifest.json'}},indent=2)+'\n')
    print(json.dumps({k:report[k] for k in ('status','end_reason','captured_bytes','tracer_exit')}))

if __name__ == '__main__':
    main()
