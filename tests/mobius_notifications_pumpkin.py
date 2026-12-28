#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Restore minimized unsaved Notes through Show on an authenticated Pumpkin desktop."""
from pathlib import Path
import time

from PIL import Image

from mobius_notifications_guest import visible
from pumpkin_mu2_qt_guest import (TYPED_PAIR, blank_line, bright, click, color, crop, desktop, dock, editor,
                                  guard, press, require, run, typed_pair)


CARD = (458, 502, 332, 40)
LABEL = (462, 506, 171, 34)


def card(rgb, phase):
    return visible(Image.frombytes("RGB", (800, 600), rgb), {"rect": CARD, "phase": phase})


def click_here(screen, button):
    for down in (True, False):
        screen.qmp("input-send-event", {"events": [
            {"type": "btn", "data": {"button": button, "down": down}}]})
        time.sleep(.15)


def move(screen, dx, dy):
    screen.qmp("input-send-event", {"events": [
        {"type": "rel", "data": {"axis": "x", "value": dx}},
        {"type": "rel", "data": {"axis": "y", "value": dy}}]})
    time.sleep(.05)


def main():
    here = Path(__file__).resolve()
    shell = here.parents[1] / "src/ports/qt6/aurora/shell"
    wallpaper = None

    def restore(screen, see):
        nonlocal wallpaper
        initial = see("desktop", desktop, True)
        wallpaper = crop(initial, LABEL)
        require(not card(initial, 2) and not card(initial, 3), "unexpected notification at login")
        click(screen, (420, 571))
        see("running", lambda rgb: dock(rgb) and editor(rgb) and card(rgb, 2) and blank_line(rgb), True)
        press(screen, "a")
        press(screen, "b")
        edited = see("edited", lambda rgb: editor(rgb) and card(rgb, 2) and typed_pair(rgb))
        letters = crop(edited, TYPED_PAIR)
        # Move directly from the Notes icon to Minimize and then to Show.
        click_here(screen, "right")
        see("window_menu", lambda rgb: editor(rgb) and bright(rgb, (360, 490, 14, 18)) > 180)
        move(screen, 0, -72)
        click_here(screen, "left")
        see("minimized", lambda rgb: desktop(rgb) and card(rgb, 2))
        for dy in (6, 6, 5, 5):
            move(screen, 75, dy)
        # Confirm that the desktop itself has painted Show's hover state
        # after the popup closed. A mouse coordinate alone cannot prove it.
        see("show_ready", lambda rgb: desktop(rgb) and card(rgb, 2)
            and color(rgb, 698, 516, (68, 99, 140)) and color(rgb, 742, 522, (68, 99, 140)))
        click_here(screen, "left")
        see("restored", lambda rgb: editor(rgb) and crop(rgb, LABEL) == wallpaper
            and crop(rgb, TYPED_PAIR) == letters)
        # Test keyboard focus without clicking the document after Show.
        press(screen, "m")
        see("continued", lambda rgb: editor(rgb) and crop(rgb, TYPED_PAIR) == letters
            and bright(rgb, (382, 163, 23, 31)) > 40)
        click(screen, (768, 34))
        see("unsaved", lambda rgb: editor(rgb) and guard(rgb))
        click(screen, (571, 396))
        see("before_logout", lambda rgb: desktop(rgb) and card(rgb, 3))

    def relogin(screen, see):
        require(wallpaper is not None, "missing first desktop")
        see("next_session", lambda rgb: desktop(rgb) and crop(rgb, LABEL) == wallpaper, True)

    run(flows=(restore, relogin), description=__doc__, drivers=(here, here.with_name("mobius_notifications_guest.py")),
        shell_sources=(shell / "resident_session.cpp", shell / "session_notifications.h"))


if __name__ == "__main__":
    main()
