#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check the installed resident Dock, independent Qt windows and Pumpkin logout."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
from unittest.mock import patch

from PIL import Image

from pumpkin_mu1_qt_guest import (PRODUCTS, click, crop, generation_authority, install_public_volume,
                                 monitor, near, operator, pixels, verify_product_disk)


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def bright(rgb, box):
    region = crop(rgb, box)
    return sum(min(region[i:i+3]) > 176 for i in range(0, len(region), 3))


def color(rgb, x, y, expected):
    return near(rgb[3 * (800 * y + x):3 * (800 * y + x + 1)], expected)


def dock(rgb):
    return (color(rgb, 295, 562, (0, 107, 255)) and color(rgb, 332, 572, (0, 159, 249))
            and bright(rgb, (278, 551, 251, 39)) > 2600)


def title(rgb, x, y, threshold):
    # Both the accent dot and the actual title ink must have reached scanout.
    return (color(rgb, x + 15, y + 15, (110, 214, 210))
            and bright(rgb, (x + 27, y + 5, 166, 20)) >= threshold)


def counter(rgb):
    return title(rgb, 48, 72, 90) and bright(rgb, (140, 252, 135, 25)) > 80


def quick_note(rgb):
    return title(rgb, 408, 174, 90) and bright(rgb, (452, 446, 90, 25)) > 65


def editor(rgb):
    return title(rgb, 114, 20, 150) and bright(rgb, (560, 72, 174, 30)) > 150


def desktop(rgb):
    return (dock(rgb) and bright(rgb, (10, 26, 64, 60)) > 1000
            and not any(check(rgb) for check in (editor, counter, quick_note)))


def guard(rgb):
    return all(bright(rgb, box) > 65 for box in ((360, 380, 148, 31), (531, 384, 84, 24), (644, 384, 90, 24)))


FIRST_LINE = (355, 163, 71, 31)
TYPED_PAIR = (355, 163, 26, 31)


def blank_line(rgb):
    # A blinking one-pixel insertion point fits in one column.
    return bright(rgb, FIRST_LINE) <= FIRST_LINE[3]


def typed_pair(rgb):
    # While painting "ab", the first glyph and caret together can reach 72
    # bright pixels. Check the ink of each glyph separately.
    return bright(rgb, (355, 163, 13, 31)) > 40 and bright(rgb, (368, 163, 13, 31)) > 40


def press(screen, key):
    for down in (True, False):
        screen.qmp("input-send-event", {"events": [
            {"type": "key", "data": {"down": down, "key": {"type": "qcode", "data": key}}}]})
        time.sleep(.12)


def observe(screen, future, scratch, output, report, name, matches, *, launching=False, booting=False):
    began = time.monotonic()
    deadline = began + (480 if launching else 60)
    seen = 0
    rgb = None
    while time.monotonic() < deadline:
        if future.done():
            raise RuntimeError(f"Pumpkin stopped before {name}, result {future.result()}")
        screen.qmp("screendump", {"filename": str(scratch)})
        rgb = pixels(scratch, allow_boot_mode=booting)
        seen = seen + 1 if rgb and matches(rgb) else 0
        if seen == 2:
            path = output / (name + ".png")
            Image.frombytes("RGB", (800, 600), rgb).save(path)
            item = {"file": path.name, "sha256": operator.digest(path),
                    "wait_s": round(time.monotonic() - began, 3)}
            report["frames"][name] = item
            print("PASS scanout", name, item["wait_s"], flush=True)
            return rgb
        time.sleep(1.5 if launching and not seen else .3)
    if rgb and dock(rgb):
        Image.frombytes("RGB", (800, 600), rgb).save(output / ("failed_" + name + ".png"))
    raise AssertionError("Pumpkin scanout did not reach " + name)


def window_flow(screen, see):
    see("desktop", desktop, True)
    click(screen, (462, 571))
    first = see("demo", lambda rgb: dock(rgb) and counter(rgb) and quick_note(rgb), True)
    digit = (191, 169, 34, 52)
    zero = crop(first, digit)
    require(bright(first, digit) > 120, "missing initial counter")
    click(screen, (208, 267))

    def changed(rgb):
        current = crop(rgb, digit)
        return (counter(rgb) and quick_note(rgb) and bright(rgb, digit) > 35
                and sum(abs(a - b) > 40 for a, b in zip(current, zero)) > 225)

    updated = see("increment", changed)
    one = crop(updated, digit)
    click(screen, (420, 571))
    see("notes", lambda rgb: dock(rgb) and editor(rgb) and blank_line(rgb), True)
    click(screen, (402, 218))
    press(screen, "a")
    press(screen, "b")
    edited = see("edited", lambda rgb: editor(rgb) and typed_pair(rgb) and not guard(rgb))
    letters = crop(edited, TYPED_PAIR)

    def preserved(rgb):
        return editor(rgb) and crop(rgb, TYPED_PAIR) == letters

    click(screen, (768, 34))
    see("unsaved", lambda rgb: preserved(rgb) and guard(rgb))
    click(screen, (684, 396))
    see("cancelled", lambda rgb: preserved(rgb) and not guard(rgb))
    click(screen, (768, 34))
    see("confirm_again", lambda rgb: preserved(rgb) and guard(rgb))
    click(screen, (571, 396))
    see("demo_survived", lambda rgb: not editor(rgb) and counter(rgb) and quick_note(rgb)
        and crop(rgb, digit) == one)
    click(screen, (748, 188))
    see("counter_only", lambda rgb: not quick_note(rgb) and counter(rgb) and crop(rgb, digit) == one)
    click(screen, (348, 86))
    see("dock_after_close", desktop)


def exercise(system, state, wallet, output, report, flow=window_flow):
    addresses, processes = [], []
    original_command, original_vm = operator.qemu_command, operator.private_vm

    def command(*args, **kwargs):
        addresses.append(kwargs["qmp"])
        return original_command(*args, **kwargs)

    def start(*args, **kwargs):
        vm = original_vm(*args, **kwargs)
        processes.append(vm.process)
        return vm

    with ExitStack() as stack:
        stack.enter_context(patch.object(operator, "qemu_command", command))
        stack.enter_context(patch.object(operator, "private_vm", start))
        worker = stack.enter_context(ThreadPoolExecutor(max_workers=1))
        result = worker.submit(operator.operate, system, state, "desktop", wallet)
        try:
            end = time.monotonic() + 60
            while not addresses or not addresses[0].exists():
                if result.done():
                    raise RuntimeError(f"Pumpkin ended before opening graphics, result {result.result()}")
                require(time.monotonic() < end, "Pumpkin QMP did not start")
                time.sleep(.05)
            screen = monitor(addresses[0])
            stack.callback(screen.close)
            previous_frames = len(report["frames"])

            def see(name, test, launching=False):
                require(name not in report["frames"], "duplicate scanout name")
                return observe(screen, result, state.parent / "screen.ppm", output, report,
                               name, test, launching=launching, booting=len(report["frames"]) == previous_frames)

            flow(screen, see)
            click(screen, (36, 534))
            screen.press_ctrl("q")
            screen.close()
            require(result.result(timeout=150) == 1, "Pumpkin did not confirm logout and resource recovery")
            report["checks"].append("desktop logout and launcher resource recovery")
            print("PASS Pumpkin logout and launcher resources", flush=True)
        finally:
            if not result.done() and processes:
                processes[0].terminate()


def run(*, flows=(window_flow,), description=__doc__, drivers=(), shell_sources=()):
    """Run one or more graphical sessions on one enrolled account and private volume."""
    parser = argparse.ArgumentParser(description=description)
    for name in ("system", "disk", "profile", "build", "mobius", "notes", "demo", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    os.environ.setdefault("XOS_QMP_TRANSPORT", "pipe")
    system = args.system.resolve(strict=True)
    binding = operator.bind_system(system)
    manifest = json.loads((system / "manifest.json").read_bytes())
    profile = json.loads(args.profile.read_bytes())
    packages = dict(zip(PRODUCTS, (args.mobius, args.notes, args.demo)))
    elfs = {"/" + name: args.build / filename for members in PRODUCTS.values() for name, filename in members.items()}
    controller = elfs["/usr/bin/mobius-session.elf"]
    require(manifest["pumpkin_mu1_controller"] == {"sha256": operator.digest(controller),
                                                   "bytes": controller.stat().st_size},
            "Pumpkin does not pin the installed MU1 controller")
    receipts = [elf.with_suffix(".receipt.json") for elf in elfs.values()]
    here = Path(__file__).resolve()
    helpers = [here, here.with_name("pumpkin_mu1_qt_guest.py"), here.with_name("mobius_mu1_product_disk.py"),
               here.with_name("pumpkin_mobius_guest.py"), Path(operator.__file__)]
    inputs = [*helpers, *drivers, *shell_sources, args.profile, *receipts, *packages.values(), *elfs.values(), args.disk]
    initial = {path: operator.digest(path) for path in inputs}
    for elf, path in zip(elfs.values(), receipts):
        receipt = json.loads(path.read_bytes())
        require(receipt["elf_sha256"] == initial[elf]
                and any("-DXOS_RESIDENT_SHELL=ON" in command for command in receipt["commands"]),
                "missing or mismatched --resident-shell build receipt")
    if shell_sources:
        receipt = json.loads((args.build / "mobius.receipt.json").read_bytes())
        for source in shell_sources:
            suffix = "/" + source.relative_to(here.parents[1]).as_posix()
            require([value for key, value in receipt["inputs"].items() if key.endswith(suffix)] == [initial[source]],
                    "Desktop source differs from the installed build")
    installation = verify_product_disk(args.disk, profile, packages, elfs)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed", "system_build_id": binding[0], "system_manifest_sha256": binding[1],
              "artifacts": binding[2], "installed_packages": installation, "work_disk_sha256": initial[args.disk],
              "inputs": {path.name: initial[path] for path in inputs}, "frames": {}, "checks": []}
    qemu = operator.qemu_command(system / "xos-install.iso", iso=True)[0]
    report["qemu_version"] = subprocess.check_output([qemu, "--version"], text=True).splitlines()[0]
    try:
        with tempfile.TemporaryDirectory(prefix="mu2_login_") as private:
            state, wallet = Path(private) / "installation", Path(private) / "wallet"
            install_public_volume(state, args.disk, initial[args.disk])
            require(operator.operate(system, state, "enroll", wallet) == 1, "enrollment failed")
            authority = generation_authority(state / "authority", operator.realm)
            mark = authority.read()
            require(mark.revision == 2, "unexpected enrollment revision")
            report["checks"].append("fresh account enrollment on a separate private volume")
            print("PASS Pumpkin enrollment", flush=True)
            for flow in flows:
                exercise(system, state, wallet, output, report, flow)
                require(authority.read() == mark, "logout changed the account generation")
            require(operator.operate(system, state, "login", wallet) == 1, "login after logout failed")
            require(authority.read() == mark, "login changed the account generation")
            report["checks"].append("same account re-login at the original generation")
        require(operator.bind_system(system) == binding, "login system changed")
        require(all(operator.digest(path) == expected for path, expected in initial.items()), "test inputs changed")
        report["status"] = "passed"
        print("PASS Pumpkin resident session and re-login", flush=True)
    finally:
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")


def main():
    run()


if __name__ == "__main__":
    main()
