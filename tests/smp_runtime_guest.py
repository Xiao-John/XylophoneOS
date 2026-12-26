# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Small real 1/2/4-vCPU startup, process lifetime and recovery probe."""
import argparse
import hashlib
import json
from pathlib import Path

from boot_smoke import Guest
from make_work_disk import make_image
from process_smoke import command, resources
from task_smoke import send_bytes, pump


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--cpus', type=int, choices=(1, 2, 4), required=True)
    args = parser.parse_args()
    build = args.system.resolve()
    image = build / 'xos-install.iso'
    manifest = json.loads((build / 'manifest.json').read_text())
    image_hash = hashlib.sha256(image.read_bytes()).hexdigest()
    assert image_hash == manifest['artifacts']['xos-install.iso']['sha256']
    report = {'status': 'failed', 'cpus': args.cpus, 'build_id': manifest['build_id'],
              'image_sha256': image_hash, 'checks': [],
              'scope': 'startup and process-lifetime smoke; not mixed-load qualification'}
    disk = build / f'smp_{args.cpus}_work.img'
    disk.write_bytes(make_image())
    guest = Guest(image, f'smp_{args.cpus}', work_disk=disk, cpus=args.cpus, log_dir=build)
    try:
        guest.expect(b'xos64> ', timeout=30)
        send_bytes(guest, b'run\r')
        guest.expect(f'[smp] event=runtime online={args.cpus}'.encode(), timeout=25)
        guest.expect_supervisor(trace=True, timeout=25)
        command(guest, 'demo keep', b'demo: keep')
        pump(guest, 0.3)
        command(guest, 'kill 3', b'kill: accepted')
        command(guest, 'kill 4', b'kill: accepted')
        baseline = resources(guest)
        report['baseline'] = baseline
        report['checks'].append('requested_CPUs_online_and_user_supervisor_progress')
        for line, expected in (
            ('exec demo smp', b'kind=exited code=42'),
            ('exec slow', b'kind=exited code=-7'),
            ('exec fault readonly', b'kind=faulted code=0'),
        ):
            command(guest, line, expected, timeout=25)
            assert resources(guest) == baseline, line
            report['checks'].append(line)
        assert resources(guest) == baseline
        report['status'] = 'passed'
        print(f'PASS {args.cpus} CPUs | resources={baseline} | build={manifest["build_id"]}')
    except BaseException as error:
        report['error'] = str(error)
        raise
    finally:
        guest.close()
        (build / f'smp_{args.cpus}_report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
