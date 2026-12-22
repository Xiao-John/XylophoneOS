# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise four static glibc XPKs on separate persistent guest work disks."""
import argparse
from contextlib import closing
import json
from pathlib import Path
import tempfile

from native_tls_guest import Guest, boot, command, create_fat32, sha, transfer
from xypm_format import load_json, verify_package
from xypm_image import Disk

PORTS = ('jq', 'lua', 'lz4', 'zstd')
USER_DATA = b'XOS port lifecycle fixture\n' * 4096


def exercise(guest, port):
    def execute(arguments, markers=()):
        row = command(guest, f'exec-file /usr/bin/{port} {arguments}', b'kind=exited code=', timeout=240)
        assert b'kind=exited code=0' in row, row
        assert all(marker in row for marker in markers), row

    if port == 'jq':
        execute('-nr -f /check.jq', (b'jq_ok:42',))
    elif port == 'lua':
        execute('/usr/share/lua/samples/hello.lua', (b'fib(10)=55', b'squares=1,4,9,16,25'))
    elif port == 'zstd':
        execute('-f -T2 /user.txt -o /compressed')
        execute('-df /compressed -o /roundtrip.txt')
    else:
        execute('-f -T2 /user.txt /compressed')
        execute('-df /compressed /roundtrip.txt')


def run_port(args, port, package):
    archive = verify_package(package, load_json(args.profile))
    manifest = archive['manifest']
    package_id = manifest['id']
    name = args.output / port
    name.mkdir(parents=True, exist_ok=False)
    assert '/usr/bin/' + port in {'/' + item['path'] for item in manifest['files']}
    report = {'status': 'failed', 'package': package_id, 'version': manifest['upstream_version'],
              'xpk_sha256': archive['sha256'], 'profile': manifest['target_profile'],
              'profile_sha256': sha(args.profile), 'image_sha256': sha(args.image),
              'xypm_sha256': sha(args.xypm), 'checks': []}
    try:
        with tempfile.TemporaryDirectory(prefix='xos-ports-') as folder:
            disk = Path(folder) / 'work.img'
            create_fat32(disk, 512)
            user = name / 'user.txt'
            user.write_bytes(USER_DATA)
            jq = name / 'check.jq'
            jq.write_text('if ("abc" | test("^a.c$")) then "jq_ok:" + ((6*7)|tostring) else error("regex") end\n')
            for directory in ('/usr', '/usr/bin'):
                transfer(disk, 'mkdir', directory)
            for path, source in (('/usr/bin/xypm', args.xypm), ('/package.xpk', package),
                                 ('/user.txt', user), ('/check.jq', jq)):
                transfer(disk, 'import', path, source)

            def inspect(present, phase):
                with Disk(disk, name, read_only=True) as fat:
                    db = fat.export('/var/lib/xypm/db.json')
                    data = json.loads(db.read_bytes())
                    assert data['target_profile'] == manifest['target_profile']
                    assert (package_id in data['packages']) == present
                    if present:
                        assert data['packages'][package_id]['sha256'] == archive['sha256']
                    for entry in manifest['files']:
                        path = '/' + entry['path']
                        if present:
                            if entry['type'] == 'file':
                                assert sha(fat.export(path)) == entry['sha256'], path
                        else:
                            assert fat.info(path) is None, path
                    assert fat.export('/user.txt').read_bytes() == USER_DATA
                    if port in ('lz4', 'zstd'):
                        assert fat.export('/roundtrip.txt').read_bytes() == USER_DATA
                    (name / (phase + '_db.json')).write_bytes(db.read_bytes())

            for phase in ('install', 'recover', 'removed'):
                with closing(Guest(args.image, phase, iso=True, work_disk=disk, log_dir=name)) as guest:
                    boot(guest)
                    command(guest, 'audio stop', b'xsh> ')
                    if phase == 'install':
                        row = command(guest, 'maint-run /usr/bin/xypm install /package.xpk --sha256 ' +
                                      archive['sha256'], b'xsh> ', timeout=900)
                        assert b'maintenance: completed' in row and b'committed transaction cleaned' in row, row
                        exercise(guest, port)
                    elif phase == 'recover':
                        row = command(guest, 'exec-file /usr/bin/xypm info ' + package_id, b'kind=exited code=')
                        identity = (b'kind=exited code=0', f'id: {package_id}'.encode(),
                                    f"version: {manifest['upstream_version']}".encode(),
                                    f"revision: {manifest['revision']}".encode(),
                                    f"profile: {manifest['target_profile']}".encode(),
                                    f"sha256: {archive['sha256']}".encode())
                        assert all(marker in row for marker in identity), row
                        exercise(guest, port)
                        row = command(guest, 'maint-run /usr/bin/xypm remove ' + package_id, b'xsh> ', timeout=900)
                        assert b'maintenance: completed' in row and b'committed transaction cleaned' in row, row
                    else:
                        row = command(guest, 'exec-file /usr/bin/xypm info ' + package_id, b'kind=exited code=')
                        assert b'kind=exited code=1' in row and b'package not installed' in row, row
                    command(guest, 'sync', b'[files] sync=ok')
                inspect(phase == 'install', phase)
                report['checks'].append(phase)
        report['status'] = 'passed'
    finally:
        (name / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ('image', 'profile', 'xypm', 'output'):
        parser.add_argument('--' + field, type=Path, required=True)
    parser.add_argument('package', nargs='+', metavar='PORT=XPK')
    args = parser.parse_args()
    for assignment in args.package:
        port, package = assignment.split('=', 1)
        if port not in PORTS:
            parser.error('unsupported port: ' + port)
        run_port(args, port, Path(package))
        print(port + ': passed', flush=True)


if __name__ == '__main__':
    main()
