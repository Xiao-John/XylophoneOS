#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Show the WebCore page in a real Qt Widgets window and exercise it through PS/2."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory
import time

from webkit_local_page_guest import (FIXTURES, PORT, ROOT, build_platform, digest, link,
                                    verify_locked_sources, verify_offline_engine)
from webkit_guest_disk import fat_readback, font_path, probe_path, viewport_path
import link_qt_viewport as reader
from boot_smoke import Guest
from desktop_product_packages import press
from graphics_guest import start_graphics, stop_graphics
from make_work_disk import create_fat32
from process_smoke import command, resources
from ssg_p3b_guest import click
from task_smoke import send_bytes, pump
from work_disk import transfer
from xypm_format import require
from xypm_sdk_profile import digest_value, metadata_snapshot, relative_file


def verify_build(target, archive, runtime):
    require(target['status'] == 'qt_viewport_linked' and target['compile_only'] is False,
            'Expected a linked Qt viewport')
    for name in ('configure', 'qt_build'):
        result = target[name]
        require(type(result['exit']) is int and result['exit'] == 0 and result['log_truncated'] is False,
                'Incomplete Qt build: ' + name)
        for field in ('command_sha256', 'diagnostic_sha256', 'log_sha256'):
            digest_value(result[field], field)
    for name in ('qt_ui_sha256', 'qpa_sha256'):
        digest_value(target[name], name)
    require(set(target['objects']) == {'page.cpp.o', 'TestPage.cpp.o'}, 'WebCore page objects differ')
    linked = target['link_order']
    modules = {'libQt6' + name + '.a' for name in reader.qt_modules}
    required = set(link.engine_names) | set(archive['libraries']) | set(runtime) | modules | {
        build_platform.library_name, 'libclarke_reader_xos_qpa.a'}
    require(type(linked) is list and len(linked) == len(required) and set(linked) == required,
            'Qt viewport archive set differs')
    require(set(target['archives']) == set(link.engine_names) | set(archive['libraries'])
            and all(target['archives'][name] == info for name, info in archive['libraries'].items()),
            'Qt viewport dependencies differ')


def verify_tools(target, manifest):
    names = ('gcc', 'g++', 'as', 'ld', 'ar', 'nm', 'ranlib')
    tools = {'x86_64-elf-' + name for name in names}
    require(target['target_tools'] == {key: manifest['tools'][key]['sha256'] for key in tools},
            'Qt viewport compiler tools differ from the SDK')
    require(set(target['host_tools']) == {'cmake', 'ninja'}, 'Incomplete Qt host tools')
    for name, info in target['host_tools'].items():
        require(type(info['version']) is str and info['version'], 'Missing ' + name + ' version')
        digest_value(info['sha256'], name)


def verify_target(args):
    target, target_digest = metadata_snapshot(relative_file(args.target, 'qt_viewport.json'))
    archive, archive_digest = metadata_snapshot(args.archive_receipt)
    link.check_configuration(archive)
    probe = relative_file(args.target, reader.program)
    bound = link.input_set()
    current = reader.source_inputs(args.xos_source, bound)
    current.update(reader.verify_widgets(args.widgets_kit, args.widgets_kit_sha256, args.sdk_kit, bound))
    current.update(elf_sha256=bound.bind(probe), archive_receipt_sha256=archive_digest,
                   configure_receipt_sha256=bound.bind(args.configure_receipt),
                   compiler_recipe_sha256=bound.bind(PORT / 'page/compile_webcore.py'),
                   compiler_wrapper_sha256=bound.bind(PORT / 'icu/xos-compiler'),
                   source_lock_sha256=bound.bind(PORT / 'source_lock.json'),
                   software_lock_sha256=bound.bind(PORT / 'page/source_lock.json'))
    for name, value in current.items():
        require(target[name] == value, 'Qt viewport input differs: ' + name)
    manifest, _ = metadata_snapshot(args.sdk_kit / 'sdk/manifest.json', target['sdk_manifest_sha256'])
    verify_tools(target, manifest)
    verify_locked_sources(current)
    _, runtime, _ = verify_offline_engine(target, archive, probe, args.sdk_kit,
                                         bound.bind(PORT / 'page/link_local_page.py'))
    verify_build(target, archive, runtime)
    platform = build_platform.verify_linked(args.platform_target, target, archive)
    bound.recheck()
    return {key: value for key, value in current.items() if key.endswith('_sha256')} | {
        'target_manifest_sha256': target_digest, 'offline_platform': platform,
        'html_sha256': current['sources']['tests/fixtures/webkit/viewport.html']}


def near(color, expected):
    return len(color) == 3 and all(abs(a - b) <= 4 for a, b in zip(color, expected))


def atlas(frame, width, marked, scroll=0):
    """Independent scanout checks for reflow, alpha on white and script state."""
    if frame.size != (800, 600) or width not in (576, 696) or not 0 <= scroll <= 40:
        return False
    left, top = (800 - width) // 2, 66 - scroll
    sample = lambda x, y: frame.getpixel((x + left, y + top))
    if not (near(frame.getpixel((6, 6)), (17, 47, 52)) and near(sample(8, 88), (248, 247, 242))
            and near(frame.getpixel((left - 8, 110)), (226, 235, 229))):
        return False
    expected = (175, 64, 50) if marked else (7, 93, 87)
    if not near(sample(width - 126, 108), expected):
        return False
    # The header dot changes only after a Promise microtask and 120 ms timer.
    # Wait for both effects without injecting any input to drive the event loop.
    dot = (175, 64, 50) if marked else (148, 182, 167)
    if not scroll and not near(sample(width - 28, 26), dot):
        return False
    card = (width - 72) // 3
    quadrants = ((255, 0, 0), (127, 255, 127), (0, 0, 255), (255, 255, 191))
    for index in range(3):
        x = 24 + index * (card + 12) + (card - 72) // 2
        if index == 2:
            if not near(sample(x + 36, 217), (240, 16, 32)):
                return False
        else:
            for part, color in enumerate(quadrants):
                if not near(sample(x + 12 + 48 * (part % 2), 193 + 48 * (part // 2)), color):
                    return False
    return sum(near(sample(x, y), (22, 46, 56)) for x in range(24, 220) for y in range(74, 122)) >= 60


def at_end(frame, width):
    left = (800 - width) // 2
    if frame.size != (800, 600) or not near(frame.getpixel((430, 568)), (7, 93, 87)):
        return False
    return sum(near(frame.getpixel((left + x, y)), (66, 98, 99))
               for x in range(24, 200) for y in range(468, 492)) >= 12


def preparing(frame):
    if frame.size != (800, 600) or not near(frame.getpixel((6, 6)), (17, 47, 52)):
        return False
    # The loading widget has a paper background and centered text. The
    # loaded atlas instead has a colored bookmark button at this location.
    paper = (248, 247, 242)
    if not all(near(frame.getpixel(point), paper) for point in ((622, 174), (180, 265), (620, 265))):
        return False
    return sum(near(frame.getpixel((x, y)), (66, 98, 99))
               for x in range(330, 470) for y in range(287, 317)) >= 8


def reader_help(frame):
    if frame.size != (800, 600):
        return False
    # The white article is inset 36px, with a 24px left padding and teal headings.
    return (near(frame.getpixel((6, 6)), (17, 47, 52))
            and all(near(frame.getpixel((72, y)), (248, 247, 242)) and
                    near(frame.getpixel((98, y)), (255, 255, 255)) for y in (275, 330, 385))
            and sum(near(frame.getpixel((x, y)), (7, 93, 87))
                    for x in range(112, 260) for y in range(215, 395)) > 20)


def navigation_cancelled(frame):
    # In this fixed kit and layout only Cancelled begins with the curved C
    # and ends in the high stems of "lled". Exclude the descenders of the
    # Loading and Local page labels and the leading L of Load failed.
    if frame.size != (800, 600):
        return False
    def ink(x, y):
        return frame.getpixel((x, y))[0] < 145
    return (all(ink(x, 564) for x in (55, 56, 57, 58, 91, 94, 109))
            and ink(53, 568) and not ink(58, 568)
            and not any(ink(x, y) for x in range(52, 140) for y in range(573, 577)))


def exercise(guest, args, report):
    from mobius_guest_frames import capture

    def screenshot(name, check):
        frame = capture(guest.qmp, args.output, name, check, timeout=45)
        report['scanouts'][name] = digest(args.output / (name + '.png'))
        print('scanout', name, flush=True)
        return frame

    def event(start, width, y=None, focus=True, timeout=60):
        prefix = f'CLARKE_VIEW width={width} height=472 y='.encode()
        rejected = [b'[wait] pid=', b'xsh> ', b'QThread::start:', b'ClarkE page owner startup failed',
                    b'ClarkE page preparation or rendering failed', b'XOS QPA: Interactium connect/hello failed']
        while True:
            matched = guest.expect_any([prefix, *rejected], start=start, timeout=timeout)
            require(matched == prefix, 'Reader failed before presenting the page: ' + matched.decode('ascii'))
            offset = guest.output.index(prefix, start)
            guest.expect(b'\n', start=offset, timeout=10)
            end = guest.output.index(b'\n', offset)
            marker = re.fullmatch(rb'(\d+) limit=(\d+) focus=([01])\r?', guest.output[offset + len(prefix):end])
            require(marker, 'Invalid Qt viewport position')
            actual, limit, focused = map(int, marker.groups())
            require(0 <= actual <= limit <= 2048, 'Unexpected scroll range')
            if focused == int(focus) and (y is None or actual == y):
                return actual, limit
            start = end + 1

    def close_reader():
        start = len(guest.output)
        click(guest, 728, 33)
        outcome = guest.expect_any([b'kind=exited code=0', b'kind=faulted', b'xsh> '], start=start, timeout=60)
        require(outcome == b'kind=exited code=0', 'Reader did not exit normally')
        guest.expect_supervisor(start=start, timeout=60)
        report['after_close'] = resources(guest)
        require(report['after_close'] == active, 'Qt reader leaked guest resources')
        stop_graphics(guest, display, compositor)
        report['after'] = resources(guest)
        require(report['after'] == baseline, 'Graphics service cleanup differs')

    guest.expect(b'xos64> ', timeout=60)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=60)
    command(guest, 'demo quiet', b'demo tasks')
    baseline = resources(guest)
    report['before'] = baseline
    display, compositor = start_graphics(guest)
    active = resources(guest)
    report['with_display'] = active
    begin = len(guest.output)
    send_bytes(guest, f'interactium-run {probe_path}\r'.encode())
    if args.close_loading:
        guest.expect(b'CLARKE_THREADS budget=16', start=begin, timeout=args.timeout)
        screenshot('preparing', preparing)
        close_reader()
        require(b'CLARKE_VIEW width=' not in guest.output[begin:], 'Page was presented before shutdown')
        return
    _, limit = event(begin, 696, 0, timeout=args.timeout)
    require(b'CLARKE_THREADS budget=16' in guest.output[begin:],
            'Reader did not select its thread profile before opening Qt')
    require(limit > 40, 'The local page should be scrollable')
    screenshot('atlas', lambda frame: atlas(frame, 696, False))

    click(guest, 668, 174)
    marked = screenshot('marked', lambda frame: atlas(frame, 696, True))
    if args.cancel_navigation:
        # The pointer remains above the same toolbar control. After the
        # first release it changes from Help to Cancel.
        for _ in range(2):
            guest.qmp('input-send-event', {'events': [
                {'type': 'rel', 'data': {'axis': 'x', 'value': -68}},
                {'type': 'rel', 'data': {'axis': 'y', 'value': -70}}]})
            pump(guest, .04)

        def activate():
            for down in (True, False):
                guest.qmp('input-send-event', {'events': [
                    {'type': 'btn', 'data': {'button': 'left', 'down': down}}]})
                pump(guest, .02)

        def status(frame):
            return frame.crop((52, 555, 150, 580)).tobytes()

        activate()
        loading = screenshot('loading', lambda frame: atlas(frame, 696, True)
                             and status(frame) != status(marked) and not navigation_cancelled(frame))
        activate()
        cancelled = screenshot('cancelled', lambda frame: atlas(frame, 696, True)
                               and status(frame) != status(loading) and navigation_cancelled(frame))
        press(guest, 'k')
        screenshot('after_cancel', lambda frame: atlas(frame, 696, False)
                   and status(frame) == status(cancelled))
        close_reader()
        return
    start = len(guest.output)
    click(guest, 314, 34)
    event(start, 696, 0, focus=False)
    press(guest, 'k')
    start = len(guest.output)
    click(guest, 68, 112)
    event(start, 696, 0)
    screenshot('refocused', lambda frame: atlas(frame, 696, True))
    press(guest, 'k')
    screenshot('cleared', lambda frame: atlas(frame, 696, False))

    start = len(guest.output)
    click(guest, 622, 32)
    _, limit = event(start, 576, 0)
    screenshot('compact', lambda frame: atlas(frame, 576, False))
    start = len(guest.output)
    press(guest, 'down')
    event(start, 576, 40)
    screenshot('scrolled', lambda frame: atlas(frame, 576, False, 40))
    start = len(guest.output)
    click(guest, 684, 568)
    event(start, 576, limit)
    screenshot('footer', lambda frame: at_end(frame, 576))
    report['compact_scroll_limit'] = limit
    start = len(guest.output)
    press(guest, 'home')
    event(start, 576, 0)
    screenshot('home', lambda frame: atlas(frame, 576, False))
    start = len(guest.output)
    click(guest, 622, 32)
    event(start, 696, 0)
    if args.idle_before_close:
        # Leave the actual page event loop running with no injected input.
        time.sleep(args.idle_before_close)
    screenshot('expanded', lambda frame: atlas(frame, 696, False))
    if args.navigation:
        for name, check in [('help', reader_help), ('returned', lambda frame: atlas(frame, 696, False))]:
            start = len(guest.output)
            click(guest, 532, 33)
            event(start, 696, 0)
            screenshot(name, check)

    close_reader()


def run(args):
    inputs = verify_target(args)
    system_path = relative_file(args.system, 'manifest.json')
    system_bytes = system_path.read_bytes()
    system = json.loads(system_bytes)
    image = relative_file(args.system, 'xos-install.iso')
    system_digest = sha256(system_bytes).hexdigest()
    iso_digest = digest(image)
    require(iso_digest == system['artifacts'][image.name]['sha256'], 'System ISO differs from manifest')
    args.output.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'inputs': inputs, 'system_manifest_sha256': system_digest,
              'iso_sha256': iso_digest, 'build_id': system['build_id'], 'scanouts': {},
              'runner_sha256': digest(Path(__file__)), 'timeout_seconds': args.timeout,
              'idle_before_close_seconds': args.idle_before_close, 'navigation': args.navigation,
              'cancel_navigation': args.cancel_navigation}
    try:
        with TemporaryDirectory(dir=args.output) as temporary:
            disk = Path(temporary) / 'reader.img'
            create_fat32(disk, 512)
            staged = {
                probe_path: (args.target / reader.program, inputs['elf_sha256']),
                font_path: (args.platform_target / build_platform.font_name, inputs['offline_platform']['font_sha256']),
                viewport_path: (FIXTURES / 'viewport.html', inputs['html_sha256']),
            }
            for name, (file, _) in staged.items():
                transfer(disk, 'import', name, file)
            expected = {key: (file.stat().st_size, checksum) for key, (file, checksum) in staged.items()}
            report['disk'] = fat_readback(disk, expected)
            guest = Guest(image, 'clarke_reader', work_disk=disk, log_dir=Path(temporary))
            try:
                report['qemu_version'] = subprocess.check_output(
                    [guest.command[0], '--version'], text=True).splitlines()[0]
                exercise(guest, args, report)
            finally:
                guest.close()
                report['serial_sha256'] = sha256(guest.output).hexdigest()
                report['serial_truncated'] = len(guest.output) > 1024 * 1024
                (args.output / 'guest.serial.log').write_bytes(guest.output[-1024 * 1024:])
        require(verify_target(args) == inputs and digest(system_path) == system_digest
                and digest(image) == iso_digest and digest(Path(__file__)) == report['runner_sha256'],
                'Qt viewport inputs changed during the guest run')
        report['status'] = 'passed_loading_close' if args.close_loading else 'passed_offline_viewport'
        if args.cancel_navigation:
            report['status'] = 'passed_navigation_cancel'
    finally:
        (args.output / 'report.json').write_text(json.dumps(report, indent=2, sort_keys=True) + '\n')
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    for name in ('target', 'system', 'sdk-kit', 'archive-receipt', 'configure-receipt', 'platform-target',
                 'widgets-kit', 'output'):
        parser.add_argument('--' + name, type=lambda value: Path(value).absolute(), required=True)
    parser.add_argument('--xos-source', type=lambda value: Path(value).absolute(), default=ROOT)
    parser.add_argument('--widgets-kit-sha256', required=True)
    parser.add_argument('--timeout', type=int, default=600)
    parser.add_argument('--navigation', action='store_true', help='open Help and return to Atlas')
    parser.add_argument('--idle-before-close', type=int, default=0,
                        help='leave the page running without input for 0 to 30 seconds before the last scanout')
    parser.add_argument('--close-loading', action='store_true',
                        help='close the visible loading window before WebCore presents a frame')
    parser.add_argument('--cancel-navigation', action='store_true', help='cancel Help on the marked Atlas page')
    args = parser.parse_args()
    if args.cancel_navigation and (args.close_loading or args.idle_before_close or args.navigation):
        parser.error('Choose one reader exercise')
    if args.navigation and args.close_loading:
        parser.error('Navigation requires a rendered page')
    if args.close_loading and args.idle_before_close:
        parser.error('Loading close cannot include a post-render idle period')
    if not 0 <= args.idle_before_close <= 30:
        parser.error('Expected an idle period between 0 and 30 seconds')
    if not 120 <= args.timeout <= 600:
        parser.error('Expected a startup timeout between 120 and 600 seconds')
    if any(args.output.resolve().is_relative_to(path.resolve())
           for path in (args.sdk_kit, args.system, args.target, args.widgets_kit, args.platform_target,
                        args.xos_source / 'src')):
        parser.error('Choose a fresh output directory outside the input trees')
    print(run(args)['status'])


if __name__ == '__main__':
    main()
