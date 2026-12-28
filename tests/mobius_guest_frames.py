# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Observe the QEMU scanout while waiting for an actual Mobius UI transition."""
from pathlib import Path
import time

from PIL import Image


def add_load_timeout(parser):
    parser.add_argument('--load-timeout', type=int, default=120,
                        help='maximum seconds for each independent Qt process to start')


def desktop_ready(frame):
    # Wallpaper, the blue File folder and the paper icon on a seeded disk.
    # Neither the initial Interactium clear nor an incomplete shell matches.
    if frame.size != (800, 600):
        return False
    r, g, b = frame.getpixel((315, 572))
    return (r < 30 and 100 < g < 200 and b > 220 and
            min(frame.getpixel((50, 55))) > 230 and
            frame.getpixel((250, 170)) != frame.getpixel((400, 350)))


def application_grid_ready(frame):
    # The blurred background is submitted before any foreground controls.
    # Wait until the search field has expanded to its final width.
    return frame.size == (800, 600) and all(
        min(frame.getpixel((x, 52))) > 155 for x in (303, 495))


def example_result_visible(frame):
    # After filtering, the pale E icon moves to the first slot. Check both
    # the glyph and the card so the wallpaper or an empty grid cannot match.
    return (application_grid_ready(frame) and
            min(frame.getpixel((79, 145))) > 210 and min(frame.getpixel((124, 188))) > 180 and
            all(max(frame.getpixel(p)) < 100 for p in ((96, 148), (109, 148), (96, 167))))


def capture(qmp, out: Path, name, condition=None, *, timeout=30):
    """Save just the matching frame, or the final frame for failure diagnosis."""
    deadline = time.monotonic() + timeout
    ppm = out / (name + '.ppm')
    while True:
        try:
            qmp('screendump', {'filename': str(ppm)})
            with Image.open(ppm) as source:
                image = source.convert('RGB')
        finally:
            ppm.unlink(missing_ok=True)
        matched = condition is None or condition(image)
        if matched or time.monotonic() >= deadline:
            image.save(out / (name + '.png'))
            if not matched:
                raise AssertionError(f'No matching {name} frame within {timeout}s')
            return image
        time.sleep(.15)
