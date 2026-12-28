# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Start and reap both processes required by the Interactium Qt platform."""
import re
import time

from process_smoke import command
from task_smoke import pump
from task_smoke import send_bytes


def ungranted_gui(guest, invocation, *, timeout=90, expected_failures=1):
    """A completed ambient launch must reach QPA's explicit admission failure.

    The runtime may report abort as an exited or faulted application. A missing
    image, silent nonzero result, timeout, or successful frame is not this case.
    """
    begin = len(guest.output)
    send_bytes(guest, (invocation + '\r').encode())
    guest.expect_supervisor(start=begin, timeout=timeout)
    output = bytes(guest.output[begin:])
    assert output.count(b'XOS QPA: Interactium connect/hello failed') == expected_failures, output
    assert b'[qpa-frame]' not in output and b'DESKTOP_READY' not in output, output
    assert re.search(rb'\[wait\] pid=\d+ kind=(exited|faulted)\b', output), output
    return output


def started_pid(result, service):
    # An SMP migration record can split a supervisor write between pid=
    # and the number. Remove only a complete scheduler record.
    normalized = re.sub(rb'\[sched\] event=migrate pid=\d+ from=\d+ to=\d+\r?\n', b'', result)
    patterns = {b'display': rb'\[display-start\] pid=(\d+) result=0\b',
                b'interactium': rb'\[interactium-start\] pid=(\d+) display=\d+\b'}
    match = re.search(patterns[service], normalized)
    assert match, result
    return int(match[1])


def start_graphics(guest, *, fault_present=False, check_display=False):
    begin = len(guest.output)
    result = command(guest, 'display-start' + (' fault-present' if fault_present else ''),
                     b'result=0')
    display = started_pid(result, b'display')
    guest.expect(b'[display-service] ready', start=begin)
    if check_display:
        command(guest, 'exec gfxdemo check', b'checks=pass')
    begin = len(guest.output)
    result = command(guest, 'interactium-start existing-display', b'[interactium-start] pid=')
    compositor = started_pid(result, b'interactium')
    guest.expect(b'[interactium-service] ready', start=begin, timeout=120)
    return display, compositor


def stop_graphics(guest, display, compositor):
    command(guest, f'kill {compositor}', b'kill: accepted')
    command(guest, f'wait {compositor}', b'kind=killed')
    command(guest, 'exec gfxdemo stop', b'kind=exited code=0')
    command(guest, f'wait {display}', b'kind=exited code=0')


def reap_compositor(guest, compositor):
    result = command(guest, f'wait {compositor}', b'kind=exited')
    # Loss of Display is detected by either the input poll or the next present.
    assert re.search(rb'kind=exited code=(11|13)\b', result), result


def check_first_present_fault(output):
    assert b'[display-service] fault_after_present' in output, output
    status = re.search(rb'\[wait\] pid=\d+ kind=exited code=(\d+)\b', output)
    assert status is not None, output
    code = int(status[1])
    if code == 1:
        # The target newlib abort path ends in _exit(1), not Unix signal status.
        assert b'XOS QPA: Interactium create-window failed' in output, output
        return 'window_creation'
    assert code == 72, output
    assert (b'XOS QPA: Interactium frame commit failed' in output or
            b'XOS QPA: Interactium disconnected' in output), output
    return 'frame_or_input_disconnect'


def compare_composited_pixels(reference, scanout):
    assert reference.size == scanout.size == (800, 600)
    # The compositor owns this cursor; the exported QImage contains client pixels.
    for rectangle in ((0, 0, 800, 300), (0, 318, 800, 600),
                      (0, 300, 400, 318), (413, 300, 800, 318)):
        assert reference.crop(rectangle).tobytes() == scanout.crop(rectangle).tobytes(), rectangle
    assert scanout.getpixel((400, 300)) == (16, 24, 32)
    assert scanout.getpixel((401, 304)) == (245, 247, 250)
    assert scanout.getpixel((412, 317)) == (16, 24, 32)

def wait_for_scanout(guest, screenshot, check, timeout=15):
    from PIL import Image

    deadline = time.monotonic() + timeout
    while True:
        guest.qmp('screendump', {'filename': str(screenshot)})
        with Image.open(screenshot) as capture:
            frame = capture.convert('RGB')
        if check(frame):
            return frame
        if time.monotonic() >= deadline:
            raise AssertionError('Expected pixels did not reach guest scanout')
        pump(guest, 0.25)
