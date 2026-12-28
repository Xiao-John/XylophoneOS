# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise persistent storage and independent-process file drag through real QEMU PS/2 input and QMP.

Works on Windows as well as POSIX: serial output uses a reader thread, not
selectors on Windows anonymous pipes. Never imports into or edits a live disk.
"""
import argparse
import json
import re
from pathlib import Path, PurePosixPath
import socket
import subprocess
import sys
import threading
import time

GUEST_HOME = PurePosixPath("/Users") / "Developer"
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from run_qemu import qemu_command
from mobius_guest_frames import add_load_timeout, capture, desktop_ready


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--disk', type=Path, required=True)
    parser.add_argument('--iso', type=Path, default=ROOT / 'build/xos-install.iso')
    parser.add_argument('--output', type=Path, default=ROOT / 'build/mobius_files_v1/guest')
    parser.add_argument('--verify-only', action='store_true', help='Reboot and inspect persisted Desktop')
    add_load_timeout(parser)
    args = parser.parse_args()
    if args.load_timeout <= 0:
        parser.error('--load-timeout must be positive')
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    with socket.socket() as reservation:
        reservation.bind(('127.0.0.1', 0))
        port = reservation.getsockname()[1]
    command = qemu_command(args.iso.resolve(), iso=True,
                           display='none', work_disk=args.disk.resolve())
    command += ['-qmp', f'tcp:127.0.0.1:{port},server=on,wait=off']
    process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, bufsize=0)
    output = bytearray()
    def read():
        with (out / 'serial.log').open('wb') as log:
            while True:
                data = process.stdout.read(4096)
                if not data:
                    break
                output.extend(data)
                log.write(data)
                log.flush()
    reader = threading.Thread(target=read, daemon=True)
    reader.start()
    def expect(text, start=0, timeout=60):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if text.encode() in output[start:]:
                return
            if process.poll() is not None:
                break
            time.sleep(.05)
        raise AssertionError(f'Missing {text!r}: {bytes(output[-3000:]).decode(errors="replace")}')
    def serial(text):
        for byte in (text + '\r\n').encode():
            process.stdin.write(bytes([byte]))
            time.sleep(.004)
    sock = None
    try:
        expect('xos64> ')
        serial('run')
        expect('xsh> ')
        serial('demo quiet')
        expect('[sup] demo tasks stopped')
        serial('interactium-start')
        expect('[interactium-service] ready')
        serial('interactium-run --background /MOBIUS_DESKTOP.ELF')
        expect('[mobius] ready', timeout=args.load_timeout)
        sock = socket.create_connection(('127.0.0.1', port), timeout=15)
        stream = sock.makefile('rwb', buffering=0)
        json.loads(stream.readline())
        def qmp(execute, arguments=None):
            request = {'execute': execute}
            if arguments is not None:
                request['arguments'] = arguments
            stream.write(json.dumps(request).encode() + b'\n')
            while True:
                response = json.loads(stream.readline())
                if 'error' in response:
                    raise AssertionError(response)
                if 'return' in response:
                    return response['return']
        qmp('qmp_capabilities')
        def snapshot(name, condition=None):
            if condition is None:
                time.sleep(1)
            return capture(qmp, out, name, condition)
        def event(kind, data):
            qmp('input-send-event', {'events': [{'type': kind, 'data': data}]})
        def move(x, y):
            # Clamp against the top-left before moving to the requested point.
            # Keep each packet within PS/2's signed motion range.
            for _ in range(9):
                for axis in ('x', 'y'):
                    event('rel', {'axis': axis, 'value': -100})
                time.sleep(.04)
            for axis, distance in (('x', x), ('y', y)):
                while distance:
                    step = min(distance, 80)
                    event('rel', {'axis': axis, 'value': step})
                    distance -= step
                    time.sleep(.04)
            time.sleep(.5)
        def click(x, y):
            move(x, y)
            event('btn', {'button': 'left', 'down': True})
            time.sleep(.15)
            event('btn', {'button': 'left', 'down': False})
            time.sleep(2)
        expect('[mobius-files] provider=xos.work-disk')
        baseline = snapshot('01-desktop', desktop_ready)
        if not args.verify_only:
            click(316,570)
            expect(f'[mobius-file] directory={GUEST_HOME}')
            snapshot('02-file-home', lambda frame: min(frame.getpixel((250, 170))) > 180)
            marker = len(output)
            click(105,363)
            expect('[mobius-file] directory=/\n', marker)
            snapshot('03-system-disk', lambda frame: min(frame.getpixel((250, 170))) > 180)
            click(316,570)
            serial('interactium-run --background /MOBIUS_DESKTOP.ELF --file-peer')
            expect('[mobius-file-peer] ready',timeout=args.load_timeout)
            snapshot('04-independent-peer')
            def drag(start,end):
                move(*start)
                event('btn',{'button':'left','down':True});time.sleep(.4)
                dx,dy=end[0]-start[0],end[1]-start[1]
                steps=max(abs(dx),abs(dy))//50+1
                x,y=start
                for n in range(1,steps+1):
                    nx=start[0]+dx*n//steps;ny=start[1]+dy*n//steps
                    event('rel',{'axis':'x','value':nx-x})
                    event('rel',{'axis':'y','value':ny-y})
                    x,y=nx,ny;time.sleep(.6)
                time.sleep(1)
                event('btn',{'button':'left','down':False})
            marker=len(output)
            drag((50,50),(590,280))
            expect('[qpa-drop] serial=',marker)
            expect('accepted=0',marker)
            snapshot('04b-rejected-target')
            marker=len(output)
            drag((50,50),(590,385))
            expect(f'[mobius-files] move items=1 destination={GUEST_HOME}/Downloads',marker,timeout=60)
            expect('[qpa-drop] serial=',marker)
            expect('accepted=1',marker)
            snapshot('05-desktop-to-process')
            marker=len(output)
            drag((500,335),(150,150))
            expect(f'[mobius-files] move items=1 destination={GUEST_HOME}/Desktop',marker,timeout=60)
            expect('accepted=1',marker)
            snapshot('06-process-to-desktop')
            # A separate Notes process receives references, then exports the
            # opened file through the same protocol to the desktop.
            marker=len(output)
            drag((50,50),(590,385))
            expect(f'[mobius-files] move items=1 destination={GUEST_HOME}/Downloads',marker)
            serial('interactium-run --background /MOBIUS_DESKTOP.ELF --notes-peer')
            expect('[mobius-notes-peer] ready',timeout=args.load_timeout)
            snapshot('07-independent-notes')
            marker=len(output)
            drag((500,335),(590,130))
            expect(f'[mobius-notes-peer] opened={GUEST_HOME}/Downloads/Welcome.txt',marker)
            expect('accepted=1',marker)
            snapshot('08-process-to-notes')
            marker=len(output)
            drag((500,250),(150,150))
            expect(f'[mobius-files] move items=1 destination={GUEST_HOME}/Desktop',marker)
            expect('accepted=1',marker)
            snapshot('09-notes-to-desktop')
            pids=re.findall(rb'xsh: started pid=(\d+)',output)
            assert len(set(pids))>=3, 'Expected shell, File and Notes in separate processes'
        else:
            marker=len(output)
            serial(f'cat {GUEST_HOME}/Desktop/Welcome.txt')
            expect('Welcome to Mobius! This file is on the XOS work disk.',marker)
            assert b'EDITOR_SAVE_STAGE' not in output, 'Existing user files must not be seeded again'
            snapshot('07-reboot-persistence')
        (out/'result.json').write_text(json.dumps({'result':'PASS','checks':[
            'real XOS work disk provider',
            'System disk root browse, independent File/Notes/desktop drag in both directions' if not args.verify_only else 'reboot and read persisted file without reseeding']},indent=2))
        print('PASS: Mobius real disk and IPC drag QEMU',flush=True)
    finally:
        if sock:
            sock.close()
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        reader.join(timeout=5)


if __name__ == '__main__':
    main()
