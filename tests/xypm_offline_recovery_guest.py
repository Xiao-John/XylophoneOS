#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Interrupt the guest package worker, block offline writes, recover and retry."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from boot_smoke import Guest
from build_xypm import native_glibc_inputs
from make_work_disk import create_fat32
from package_p2_verify_guest import fixtures, quiet_maintenance_guest
from process_smoke import command, resources
from task_smoke import send_bytes
from xypm_format import PackageError, canonical, load_json, require, sha_file, verify_package
from xypm_image import Disk, query_image, require_recovered, transact


def boot(image, disk, out, name, result, *, recovery=None, step=None):
    guest = Guest(image, name, work_disk=disk, log_dir=out)
    try:
        guest.expect(b'xos64> ', timeout=60)
        send_bytes(guest, b'run\r')
        guest.expect_supervisor(trace=True, timeout=60)
        if recovery is None:
            quiet_maintenance_guest(guest)
            start = resources(guest)
            reply = command(guest, 'maint-run /usr/bin/xypm install /out/valid.xpk --fault-after ' + str(step),
                            b'maintenance: retained', timeout=180)
            require(f'xypm-test: injected={step}\n'.encode() in reply.replace(b'\r\n', b'\n'),
                    'requested checkpoint was not reached')
        else:
            require(b'maintenance: persistent recovery required' in guest.output, 'boot did not require recovery')
            start = resources(guest)
            reply = command(guest, 'maint-recover-boot', b'maintenance: completed', timeout=180)
            require(recovery in reply, 'unexpected boot recovery result')
            quiet_maintenance_guest(guest)
        require(resources(guest) == start, 'resource drift in ' + name)
        result[name] = {'resources': start}
    finally:
        guest.close()
    result[name]['serial_sha256'] = sha_file(out / (name + '_serial.log'))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'profile', 'fault-build', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    os.environ.setdefault('XOS_QMP_TRANSPORT', 'pipe')
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    system = args.system.resolve()
    image = system / 'xos-install.iso'
    manifest = load_json(system / 'manifest.json')
    require(sha_file(image) == manifest['artifacts'][image.name]['sha256'], 'system ISO changed')
    profile = load_json(args.profile)
    worker = load_json(args.fault_build)
    elf, package = Path(worker['elf']), Path(worker['package'])
    checked = verify_package(package, profile, worker['sha256'])
    payload = {item['path']: item['sha256'] for item in checked['manifest']['files']}
    require(checked['manifest']['id'] == 'xos.xypm' and payload['usr/bin/xypm'] == sha_file(elf),
            'fault worker does not match its package')
    native = native_glibc_inputs()
    for name, path in native.items():
        require(payload['usr/share/xos.xypm/source/' + name.removeprefix('src/')] == sha_file(path),
                'packaged glibc input changed: ' + name)
    frozen = {p: sha_file(p) for p in (image, system / 'manifest.json', args.profile, args.fault_build, elf,
                                      package, Path(__file__), ROOT / 'scripts/xypm_image.py',
                                      ROOT / 'scripts/build_xypm.py', *native.values())}
    report = {'status': 'failed', 'build_id': manifest['build_id'], 'iso_sha256': frozen[image],
              'system_manifest_sha256': frozen[system / 'manifest.json'], 'profile_sha256': frozen[args.profile],
              'fault_elf_sha256': frozen[elf], 'fault_package_sha256': frozen[package],
              'native_inputs': len(native), 'runner_sha256': frozen[Path(__file__)],
              'backend_sha256': frozen[ROOT / 'scripts/xypm_image.py'],
              'builder_sha256': frozen[ROOT / 'scripts/build_xypm.py'],
              'qemu': subprocess.check_output(['qemu-system-x86_64', '--version'], text=True).splitlines()[0],
              'checks': [], 'not_run': ['power loss', 'torn writes']}
    try:
        with TemporaryDirectory(dir=out) as tmp:
            folder = Path(tmp)
            fixtures(folder, profile, elf)
            xpk = folder / 'valid.xpk'
            report['fixture_sha256'] = sha_file(xpk)
            sentinel = folder / 'sentinel'
            sentinel.write_bytes(b'offline recovery preserves user data\n')
            # These checkpoints belong to the three-file P2 fixture on a fresh disk.
            # Verify the phase on disk before relying on the numeric checkpoint.
            for step, phase, recovery in ((6, 'prepared', b'unpublished preparation cleaned'),
                                          (24, 'journal', b'transaction rolled back'),
                                          (34, 'committed', b'committed transaction cleaned')):
                result = {'phase': phase, 'checkpoint': step}
                report['checks'].append(result)
                disk, output = folder / 'work.img', folder / 'candidate.img'
                create_fat32(disk, 512)
                with Disk(disk, folder) as fs:
                    for path in ('/usr', '/usr/bin', '/usr/share', '/out'):
                        fs.command('mkdir', path)
                    for path, source in (('/usr/bin/xypm', elf), ('/out/valid.xpk', xpk), ('/out/user', sentinel)):
                        fs.command('import', path, source)
                boot(image, disk, out, phase + '_interrupt', result, step=step)
                with Disk(disk, folder, True) as fs:
                    require(fs.info('/var/lib/xypm/txdata/prepare') is not None, 'missing published preparation')
                    require(bool(fs.info('/var/lib/xypm/transaction')) == (phase != 'prepared'), 'wrong journal state')
                    require(bool(fs.info('/var/lib/xypm/txdata/committed')) == (phase == 'committed'),
                            'wrong commit state')
                before = sha_file(disk)
                operation = 'upgrade' if phase == 'committed' else 'install'
                def publish():
                    return transact(disk, output, profile, operation, package=xpk,
                                    expected_sha256=report['fixture_sha256'])
                try:
                    publish()
                except PackageError as error:
                    require(str(error).startswith('unfinished transaction requires guest recovery:'), str(error))
                else:
                    raise AssertionError('offline update accepted an interrupted disk')
                require(not output.exists() and sha_file(disk) == before, 'rejection changed a disk')
                result['interrupted_sha256'] = before
                boot(image, disk, out, phase + '_recover', result, recovery=recovery)
                with Disk(disk, folder, True) as fs:
                    require_recovered(fs)
                    require(sha_file(fs.export('/usr/bin/xypm')) == frozen[elf], 'worker bytes changed')
                    require(fs.export('/out/user').read_bytes() == sentinel.read_bytes(), 'user data changed')
                expected = ['friends.p2'] if phase == 'committed' else []
                require([p['id'] for p in query_image(disk, profile)['packages']] == expected,
                        'wrong installed set after recovery')
                recovered = sha_file(disk)
                receipt = publish()
                require(receipt['verified_files'] == 3 and sha_file(disk) == recovered, 'retry failed')
                with Disk(output, folder, True) as fs:
                    require_recovered(fs)
                    require(sha_file(fs.export('/usr/bin/xypm')) == frozen[elf], 'worker bytes changed')
                    require(fs.export('/out/user').read_bytes() == sentinel.read_bytes(), 'candidate lost user data')
                result.update(recovered_sha256=recovered, candidate_sha256=sha_file(output), status='passed')
                print('PASS', phase, 'offline refusal, guest recovery, offline retry', flush=True)
                disk.unlink()
                output.unlink()
        require(all(sha_file(p) == digest for p, digest in frozen.items()), 'inputs changed during qualification')
        report['status'] = 'passed'
    finally:
        (out / 'report.json').write_bytes(canonical(report))


if __name__ == '__main__':
    main()
