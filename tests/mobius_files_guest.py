# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the Mobius file workspace through real QEMU PS/2 input and QMP.

Works on Windows as well as POSIX: serial output uses a reader thread, not
selectors on Windows anonymous pipes. Never imports into or edits a live disk.
"""
import argparse
import json
from pathlib import Path, PurePosixPath
import socket
import subprocess
import sys
import threading
import time
from PIL import ImageChops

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
    parser.add_argument('--context-menu-only', action='store_true')
    parser.add_argument('--desktop-caption-only', action='store_true',
                        help='Check the first desktop icon on a newly seeded work disk')
    parser.add_argument('--setting-launch-only', action='store_true',
                        help='Verify the migrated Setting window from its Dock entry')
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
        serial(('interactium-run --background' if args.desktop_caption_only else 'interactium-run') + ' /MOBIUS_DESKTOP.ELF')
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
        def move_by(dx, dy):
            while dx or dy:
                sx = max(-80, min(80, dx))
                sy = max(-80, min(80, dy))
                event('rel', {'axis': 'x', 'value': sx})
                event('rel', {'axis': 'y', 'value': sy})
                dx -= sx
                dy -= sy
                time.sleep(.04)
        def right_click(x, y):
            move(x, y)
            event('btn', {'button': 'right', 'down': True})
            time.sleep(.15)
            event('btn', {'button': 'right', 'down': False})
            time.sleep(.5)
        def blue_pixels(image, box):
            return sum(pixel == (22, 139, 255) for pixel in image.crop(box).get_flattened_data())
        def light_pixels(image, box):
            return sum(min(pixel) > 220 for pixel in image.crop(box).get_flattened_data())
        def setting_window(name):
            # Ignore Dock hover, the clock and the pointer while the guest animates.
            for _ in range(20):
                image = snapshot(name)
                if light_pixels(image, (110, 120, 690, 480)) > 90000:
                    return image
            raise AssertionError('Setting content did not appear')
        baseline = snapshot('01-desktop', desktop_ready)
        assert baseline.size==(800,600)
        if args.setting_launch_only:
            click(358,570)
            expect('[mobius-setting] activated')
            setting_window('setting-window')
            assert b'[fault]' not in output and b'PANIC' not in output and b'program exited' not in output
            (out/'result.json').write_text(json.dumps({'result':'PASS','checks':['Setting Dock launch','SettingWindow renders','Setting remains alive']},indent=2))
            print('PASS: Mobius Setting launch in real QEMU',flush=True)
            return
        if args.desktop_caption_only:
            # Keep the pointer outside the sampled cell, including when it has focus.
            cell=(0,24,100,132)
            move(200,140)
            idle=snapshot('caption-idle').crop(cell)
            click(50,55)
            move(200,140)
            selected=snapshot('caption-selected').crop(cell)
            delta=ImageChops.difference(selected,idle)
            bands=[]
            for y in range(delta.height):
                if delta.crop((0,y,delta.width,y+1)).getbbox():
                    if bands and bands[-1][1]==y: bands[-1][1]+=1
                    else: bands.append([y,y+1])
            assert len(bands)==2, ('expected separate icon and caption highlights',bands)
            top,bottom=bands[1]
            left,_,right,_=delta.crop((0,top,delta.width,bottom)).getbbox()
            right_click(50,55)
            click(125,55+6+55+8+4*31+15)  # Rename in the file menu
            editing=snapshot('caption-renaming').crop(cell)
            # White fill and blue border belong to the editor. Text alone
            # cannot span both edges of the former selection highlight.
            editor=ImageChops.difference(editing,selected).getbbox()
            assert editor and max(abs(a-b) for a,b in zip(editor,(left,top,right,bottom)))<=2, (editor,(left,top,right,bottom))
            qmp('human-monitor-command',{'command-line':'sendkey ret'})
            click(210,145)
            cleared=snapshot('caption-cleared').crop(cell)
            assert not ImageChops.difference(cleared,idle).getbbox(), 'deselect left a highlight behind'
            right_click(50,55)
            click(125,55+6+55+8+4*31+15)
            def sendkey(key):
                qmp('human-monitor-command', {'command-line':f'sendkey {key}'})
                time.sleep(.18)
            def caret_columns(image):
                # The half-transparent #606060 caret blends to gray on white.
                gray={(175,175,175),(176,176,176)}
                return [x for x in range(left+3,right-3)
                        if sum(image.getpixel((x,y)) in gray for y in range(top+3,bottom-3))>=9]
            sendkey('home')
            home=caret_columns(snapshot('caption-caret-start').crop(cell))
            sendkey('end')
            end=caret_columns(snapshot('caption-caret-end').crop(cell))
            assert len(home)==len(end)==1 and home[0]<end[0], (home,end)
            sendkey('ctrl-a')
            for key in ('n','e','w','dot','t','x','t'):
                sendkey(key)
            click(210,145)
            renamed=snapshot('caption-click-committed').crop(cell)
            assert not blue_pixels(renamed,(left,top,right,bottom)), 'rename box still visible'
            assert ImageChops.difference(renamed,idle).getbbox(), 'renamed label did not update'
            start=len(output)
            serial(f'cat {GUEST_HOME}/Desktop/new.txt')
            expect('Welcome to Mobius! This file is on the XOS work disk.', start=start)

            (out/'result.json').write_text(json.dumps({'result':'PASS','selection_bands':bands,
                'caption_bounds':[left,top,right,bottom],'editor_bounds':editor,
                'caret_columns':[home[0],end[0]],'committed_by_click':'new.txt'},indent=2))
            print('PASS: desktop caption geometry and selection in QEMU',flush=True)
            return
        click(316,570)
        expect(f'[mobius-file] directory={GUEST_HOME}')
        snapshot('02-file-home', lambda frame: min(frame.getpixel((250, 170))) > 180)
        click(105,213)
        expect(f'[mobius-file] directory={GUEST_HOME}/Documents')
        snapshot('03-documents', lambda frame: min(frame.getpixel((445, 165))) > 235 and min(frame.getpixel((575, 165))) > 235)
        right_click(445,165)
        # The File canvas is itself light gray. Wait for the brighter menu
        # surface before sending the first hover to its separate QPA window.
        snapshot('04-file-context', lambda frame: sum(min(pixel) > 235 for pixel in
                 frame.crop((452, 246, 606, 430)).get_flattened_data()) > 20000)
        scale=600/768
        menu_x,menu_y=445,165
        menu_width=round(220*scale);margin=round(8*scale)
        row=round(40*scale);header=round(70*scale)
        cell=(menu_width-2*margin)//3
        quick_point=(menu_x+margin+cell//2,menu_y+margin+header//2)
        move_by(quick_point[0]-445,quick_point[1]-165)
        quick_rect=(menu_x+margin,menu_y+margin,menu_x+margin+cell,menu_y+margin+header)
        quick_hover = snapshot('05-quick-hover', lambda frame: blue_pixels(frame, quick_rect) > 100)
        assert blue_pixels(quick_hover,quick_rect)>100,'top action hover highlight'
        list_top=margin+header+8
        open_point=(menu_x+margin+menu_width//2,menu_y+list_top+row//2)
        move_by(open_point[0]-quick_point[0],open_point[1]-quick_point[1])
        open_rect=(menu_x+margin,menu_y+list_top,menu_x+menu_width-margin,menu_y+list_top+row)
        list_hover = snapshot('06-list-hover', lambda frame: blue_pixels(frame, quick_rect) == 0 and
                              blue_pixels(frame, open_rect) > 100)
        assert blue_pixels(list_hover,quick_rect)==0,'list hover clears top action highlight'
        assert blue_pixels(list_hover,open_rect)>100,'list row receives hover highlight'
        # Open As opens the application chooser; Compress owns the submenu.
        trigger_top=list_top+5*row
        trigger_point=(open_point[0],menu_y+trigger_top+row//2)
        move_by(trigger_point[0]-open_point[0],trigger_point[1]-open_point[1])
        submenu_point=(menu_x+menu_width+margin+menu_width//2,
                       menu_y+trigger_top+margin+row//2)
        move_by(submenu_point[0]-trigger_point[0],submenu_point[1]-trigger_point[1])
        submenu_row=(menu_x+menu_width+margin+2,menu_y+trigger_top+2,
                     menu_x+2*menu_width-margin-2,menu_y+trigger_top+row-2)
        submenu_hover = snapshot('07-submenu-hover', lambda frame: light_pixels(frame, submenu_row) > 100)
        assert light_pixels(submenu_hover,submenu_row)>100,'disabled submenu option aligns with Compress row'
        if not args.context_menu_only:
            qmp('human-monitor-command',{'command-line':'sendkey esc'})
            snapshot('07b-menu-dismissed', lambda frame: sum(min(pixel) > 235 for pixel in
                     frame.crop((452, 246, 606, 430)).get_flattened_data()) < 1000)
        if args.context_menu_only:
            # Rounded popup corners must show the underlying File surface.
            assert min(list_hover.getpixel((menu_x,menu_y)))>30, 'transparent corner must not be opaque black'
            # Outside presses can be delivered to the active popup by Qt.
            click(720,470)
            outside=snapshot('08-outside-dismissed')
            assert blue_pixels(outside,open_rect)==0,'outside click closes context menu'
            # Exercise two submenus with different heights on a blank File area.
            right_click(680,415)
            # This menu is clamped at the screen edge and expands to the left.
            move(700,430)
            snapshot('09-view-submenu')
            move(700,462)
            snapshot('10-create-submenu')
            click(400,510)
            # Launch the same Setting window from the desktop context menu.
            right_click(650,390)
            marker=len(output)
            click(700,474)
            expect('[mobius-setting] activated',marker)
            setting_window('11-settings-window')
            assert b'[fault]' not in output and b'PANIC' not in output and b'program exited' not in output,'SettingWindow launch must not crash guest'
            checks=['File context menu','quick action highlight','exclusive hover highlight','submenu first row alignment','transparent rounded corner','outside dismissal','View/Create switch','SettingWindow launch']
            (out/'result.json').write_text(json.dumps({'result':'PASS','checks':checks},indent=2))
            print('PASS: Mobius context menu real QEMU',flush=True)
            return
        # Keep the press live until the compositor has admitted the drag.
        # The first motion starts a file lookup; releasing before that
        # request arrives would end pointer capture on a slow guest.
        marker = len(output)
        move(575, 165)
        event('btn', {'button': 'left', 'down': True})
        time.sleep(.25)
        move_by(-55, 0)
        expect('[mobius-files] drag-ipc begin=0', marker, timeout=30)
        move_by(-500, 135)
        time.sleep(.4)
        event('btn', {'button': 'left', 'down': False})
        expect(f'[mobius-files] move items=1 destination={GUEST_HOME}/Desktop', marker)
        snapshot('04-document-to-desktop')
        # Exercise a single double click, with distinct PS/2 button packets.
        move(445, 165)
        marker = len(output)
        for _ in range(2):
            event('btn', {'button': 'left', 'down': True})
            time.sleep(.06)
            event('btn', {'button': 'left', 'down': False})
            time.sleep(.08)
        expect(f'[mobius-files] open path={GUEST_HOME}/Documents/archive.notes.txt', marker)
        # The file-open marker precedes Notes creation and animation. Wait
        # for the black Notes client and its separate white edit surfaces.
        snapshot('05-open-notes', lambda frame: frame.getpixel((315, 350)) == (0, 0, 0) and
                 min(frame.getpixel((550, 357))) > 235 and min(frame.getpixel((550, 454))) > 235)
        click(483, 570)
        snapshot('05b-notes-hidden', lambda frame: min(frame.getpixel((315, 350))) > 180 and
                 min(frame.getpixel((250, 170))) > 180 and max(frame.getpixel((550, 454))) < 235)
        click(316, 570)
        desktop = snapshot('06-desktop-files', lambda frame: all(
            frame.getpixel(point) == baseline.getpixel(point) for point in
            ((250, 170), (550, 454), (85, 145), (700, 425))))
        # The moved file and Welcome.txt now occupy two separate cells.
        assert min(desktop.getpixel((50, 55))) > 230 and min(desktop.getpixel((150, 55))) > 230
        right_click(400, 250)
        # The current ContextMenu draws its own panel. The older popup's
        # console message cannot confirm that any of these pixels appeared.
        menu_box = (410, 260, 560, 375)
        menu = snapshot('07-desktop-menu', lambda frame: light_pixels(frame, menu_box) > 12000)
        assert menu.crop(menu_box).tobytes() != baseline.crop(menu_box).tobytes()
        (out/'result.json').write_text(json.dumps({'result':'PASS','checks':[
            'XOS Mobius desktop','File Dock launch','Documents navigation',
            'PS/2 file drag to Desktop','double-click text association to Notes',
            'desktop context menu']},indent=2))
        print('PASS: Mobius files real QEMU',flush=True)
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
