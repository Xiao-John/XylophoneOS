#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise minimize, restore and WM_DELETE_WINDOW on two private XCB windows."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory

import mwh_x11_guest as xos
from glibc_g1_probe import clean_build_environment
from prepare_mwh_x11_inputs import bindings, build_probe, require, sha
from toolchain import COMMON_FLAGS, X86_FLAGS

root = Path(__file__).resolve().parents[1]
client = root / 'tests/fixtures/mwh/x11_close.c'
shell = root / 'tests/fixtures/mwh/x11_close_shell.cpp'
spawn = '_ZN3xos3sdk18spawn_file_optionsEPKcjPKS2_RKNS0_13spawn_optionsE'


def manager(system, native):
    sdk = system / 'sdk'
    cc = 'x86_64-elf-g++'
    env, _ = clean_build_environment(os.environ)
    headers = subprocess.check_output([cc, '-print-file-name=include'], text=True, env=env).strip()
    libgcc = subprocess.check_output([cc, '-print-libgcc-file-name'], text=True, env=env).strip()
    obj = native / 'shell.o'
    subprocess.run([cc, *COMMON_FLAGS, *X86_FLAGS, '-fno-builtin', '-nostdinc', '-isystem', sdk / 'include',
                    '-isystem', headers, '-c', shell, '-o', obj], check=True, env=env)
    binary = native / 'manager.elf'
    objects = ['linux_elf', 'root_path', 'launcher', 'broker', 'linux_threads', 'linux_signal_frame', 'x11_bridge']
    subprocess.run([cc, *X86_FLAGS, '-nostdlib', '-static', '-no-pie',
                    '-Wl,--build-id=none,--no-undefined,-z,noexecstack,-z,max-page-size=4096',
                    '-Wl,--wrap=xos_user_main,--wrap=' + spawn, '-T', sdk / 'user.ld', sdk / 'crt0.o',
                    *(native / (n + '.o') for n in objects), obj, '-Wl,--start-group',
                    *(sdk / 'lib' / n for n in ('libxos.a', 'libxos_loader.a', 'libc.a', 'libm.a')),
                    libgcc, '-Wl,--end-group', '-o', binary], check=True, env=env)
    return binary


def exercise(guest, out, report):
    processes = xos.start_desktop(guest, report)
    entry = 'interactium-session /bin/manager --x11 /bin/x11_close'
    start = position = len(guest.output)
    xos.send_bytes(guest, entry.encode() + b'\r')
    frames = report['frames'] = []
    for stage, key, document, sibling in (
            ('READY', 'm', 64, 120), ('MINIMIZE', 'r', None, 120), ('RESTORE', 'c', 68, 128),
            ('CANCELLED', 'c', 88, 128), ('ACCEPTED', 'q', None, 128)):
        position = xos.wait_for(guest, position, ('MWH_CLOSE_' + stage).encode(), timeout=100)
        position = xos.wait_for(guest, position, b'MWH_POLL_PARKED ')
        if stage == 'ACCEPTED':
            # The test desktop can exit after checking the stale object. Its
            # background is then gone, so only check the remaining client.
            xos.wait_for(guest, start, b'MWH_SIBLING_FOCUSED')
            area = sibling, 48, 280, 160
            rgb = bytes.fromhex('179683') * (280 * 160)
        else:
            area = 0, 0, 448, 240
            rgb = scene(document, sibling)
        frames.append(capture(guest, out, stage.lower(), area, rgb))
        xos.key(guest, key)
    guest.expect(b'xsh> ', start=position, timeout=90)
    reply = guest.output[start:]
    markers = re.findall(rb'^MWH_CLOSE_\w+', reply, re.M)
    require(markers == [b'MWH_CLOSE_READY', b'MWH_CLOSE_MINIMIZE', b'MWH_CLOSE_RESTORE',
                        b'MWH_CLOSE_CANCELLED', b'MWH_CLOSE_ACCEPTED', b'MWH_CLOSE_SIBLING_EXIT',
                        b'MWH_CLOSE_MANAGER_PASS'], 'unexpected close sequence')
    require(all(m in reply for m in (b'MWH_TARGET_OUTCOME 1', b'MWH_TARGET_CODE 0', b'kind=exited code=0'))
            and reply.count(b'MWH_POLL_WAKE ') >= 5, 'expected successful Linux and desktop exits')
    report['after'] = xos.reclaim(guest, report['baseline'])
    report['desktop_after'] = xos.vacant(guest)
    require(report['desktop_after'] == report['desktop_baseline'], 'desktop resource drift')
    xos.stop_desktop(guest, report, processes)


def scene(document, sibling):
    from PIL import Image
    image = Image.new('RGB', (448, 240), '#101820')
    image.paste('#179683', (sibling, 48, sibling + 280, 208))
    if document is not None:
        image.paste('#236bbb', (document, 40, document + 280, 200))
    return image.tobytes()


def capture(guest, out, name, area, expected):
    from mobius_guest_frames import capture as scan
    x, y, w, h = area
    frame = scan(guest.qmp, out, name, lambda image: image.size == (800, 600) and
                 image.crop((x, y, x+w, y+h)).tobytes() == expected)
    require(frame.size == (800, 600), 'unexpected resolution')
    return {'frame': name, 'area': area, 'sha256': sha(out / (name + '.png'))}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'inputs', 'thread-inputs', 'x11-inputs', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--cpus', type=int, choices=(1, 4), default=1)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    system = args.system.resolve()
    identity = xos.system_identity(system)
    inputs = bindings(args.x11_inputs, args.thread_inputs, args.inputs, client)
    built = build_probe(args.x11_inputs, args.thread_inputs, args.inputs, out / 'client', client)
    require(all(built[k] == v for k, v in inputs.items()), 'changed Linux inputs')
    broker = xos.build(system, out / 'native')
    receipt = json.loads((broker.parent / 'build_receipt.json').read_bytes())
    require(receipt['elf_sha256'] == sha(broker), 'unbound production broker')
    desktop = manager(system, broker.parent)
    files = {'/bin/mwh': broker, '/bin/manager': desktop,
             '/mwh/rootfs/bin/x11_close': out / 'client/x11_close.elf'}
    for base, key in ((args.x11_inputs, 'x11_files'), (args.inputs, 'runtime_files')):
        for name, digest in inputs[key].items():
            if name.startswith('rootfs/'):
                require(sha(base / name) == digest, 'changed library')
                files['/mwh/' + name] = base / name
    paths = [Path(__file__), Path(xos.__file__), shell, client, root / 'scripts/build_mwh.py']
    report = {'status': 'failed', 'system': identity, 'cpus': args.cpus,
              'qemu': subprocess.check_output(['qemu-system-x86_64', '--version'], text=True).splitlines()[0],
              'sources': {str(p.relative_to(root)): sha(p) for p in paths},
              'broker_receipt_sha256': sha(broker.parent / 'build_receipt.json'),
              'client_receipt_sha256': sha(out / 'client/build_receipt.json'),
              'files': {name: sha(p) for name, p in files.items()}}
    require(sha(files['/mwh/rootfs/bin/x11_close']) == built['elf_sha256'], 'Linux client changed')
    try:
        with TemporaryDirectory(dir=out) as temp:
            disk = Path(temp) / 'work.img'
            xos.create_fat32(disk, 512)
            for name in ('/bin', '/mwh', '/mwh/rootfs', '/mwh/rootfs/bin', '/mwh/rootfs/lib',
                         '/mwh/rootfs/lib/x86_64-linux-gnu', '/mwh/rootfs/lib64'):
                xos.transfer(disk, 'mkdir', name)
            for name, p in files.items():
                xos.transfer(disk, 'import', name, p)
            report['disk_sha256'] = sha(disk)
            guest = xos.Guest(system / 'xos-install.iso', 'close', work_disk=disk, log_dir=out, cpus=args.cpus)
            try:
                exercise(guest, out, report)
            finally:
                guest.close()
                report['serial_sha256'] = sha(out / 'close_serial.log')
        xos.verify_system_identity(system, identity)
        require(inputs == bindings(args.x11_inputs, args.thread_inputs, args.inputs, client)
                and all(sha(root / name) == digest for name, digest in receipt['sources'].items())
                and sha(broker.parent / 'build_receipt.json') == report['broker_receipt_sha256']
                and sha(out / 'client/build_receipt.json') == report['client_receipt_sha256']
                and all(sha(p) == report['files'][name] for name, p in files.items())
                and all(sha(root / name) == digest for name, digest in report['sources'].items()),
                'qualification inputs changed')
        report['status'] = 'passed_subset'
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS XCB WM_DELETE_WINDOW cancel, accept and reclaim')


if __name__ == '__main__':
    main()
