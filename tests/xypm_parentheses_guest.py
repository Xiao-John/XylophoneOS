#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise parentheses transaction compatibility with old and new recovery."""
import argparse
from contextlib import closing
import json
from pathlib import Path
import tempfile
from native_tls_guest import Guest, boot, command, create_fat32, sha
from package_p2_verify_guest import fixtures
from xypm_format import load_json, verify_package
from xypm_image import Disk


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('old-system', 'system', 'xypm', 'profile', 'output'):
        p.add_argument('--' + name, type=Path, required=True)
    a = p.parse_args()
    out = a.output.resolve(); out.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'checks': [], 'old_system_sha256': sha(a.old_system / 'xos-install.iso'),
              'system_sha256': sha(a.system / 'xos-install.iso'), 'xypm_sha256': sha(a.xypm),
              'profile_sha256': sha(a.profile)}
    try:
        with tempfile.TemporaryDirectory(prefix='xypm-parens-') as temp:
            temp = Path(temp)
            fixtures(temp, load_json(a.profile), a.xypm)
            package = temp / 'parentheses.xpk'
            verify_package(package, load_json(a.profile))
            def make_disk(name):
                disk = temp / (name + '.img'); create_fat32(disk, 512)
                with closing(Disk(disk, temp)) as d:
                    for path in ('/usr', '/usr/bin'):
                        d.command('mkdir', path)
                    d.command('import', '/usr/bin/xypm', a.xypm)
                    d.command('import', '/pkg.xpk', package)
                    d.command('import', '/valid.xpk', temp / 'valid.xpk')
                return disk
            old_disk = make_disk('old')
            with closing(Guest(a.old_system / 'xos-install.iso', 'old_recovery', iso=True, work_disk=old_disk, log_dir=out)) as g:
                boot(g)
                command(g, 'audio stop', b'xsh> ')
                result = command(g, 'maint-run /usr/bin/xypm install /pkg.xpk', b'xsh> ', timeout=180)
                (out / 'old.log').write_bytes(result)
                if b'boot recovery does not support parentheses' not in result:
                    raise AssertionError('old recovery was not refused: ' + repr(result[-2000:]))
                report['checks'].append('old_boot_recovery_rejects_parenthesized_transaction')
            with closing(Disk(old_disk, temp, read_only=True)) as d:
                if d.info('/var/lib/xypm/transaction') is not None or d.info('/usr/share/p2') is not None:
                    raise AssertionError('old-system rejection mutated package state')
            report['checks'].append('old_recovery_rejected_before_mutation')
            with closing(Guest(a.old_system / 'xos-install.iso', 'old_plain', iso=True, work_disk=old_disk, log_dir=out)) as g:
                boot(g)
                command(g, 'audio stop', b'xsh> ')
                result = command(g, 'maint-run /usr/bin/xypm install /valid.xpk', b'xsh> ', timeout=300)
                (out / 'old_plain.log').write_bytes(result)
                if b'maintenance: completed' not in result or b'committed transaction cleaned' not in result:
                    raise AssertionError('ordinary package rejected by old recovery: ' + repr(result[-2000:]))
                report['checks'].append('old_recovery_still_accepts_ordinary_transaction')
            disk = make_disk('new')
            with closing(Guest(a.system / 'xos-install.iso', 'new_recovery', iso=True, work_disk=disk, log_dir=out)) as g:
                boot(g)
                command(g, 'audio stop', b'xsh> ')
                result = command(g, 'maint-run /usr/bin/xypm install /pkg.xpk', b'xsh> ', timeout=300)
                (out / 'new_install.log').write_bytes(result)
                if b'maintenance: completed' not in result or b'committed transaction cleaned' not in result:
                    raise AssertionError('new recovery install failed: ' + repr(result[-2000:]))
                report['checks'].append('new_recovery_parenthesized_install')
            with closing(Guest(a.old_system / 'xos-install.iso', 'old_remove', iso=True, work_disk=disk, log_dir=out)) as g:
                boot(g)
                command(g, 'audio stop', b'xsh> ')
                result = command(g, 'maint-run /usr/bin/xypm remove friends.p2', b'xsh> ', timeout=180)
                (out / 'old_remove.log').write_bytes(result)
                if b'boot recovery does not support parentheses' not in result:
                    raise AssertionError('old recovery did not reject removal: ' + repr(result[-2000:]))
                report['checks'].append('old_boot_recovery_rejects_parenthesized_removal')
            with closing(Guest(a.system / 'xos-install.iso', 'new_recovery_reboot', iso=True, work_disk=disk, log_dir=out)) as g:
                boot(g)
                command(g, 'audio stop', b'xsh> ')
                result = command(g, 'exec-file /usr/bin/xypm info friends.p2', b'kind=exited code=', timeout=120)
                if b'kind=exited code=0' not in result:
                    raise AssertionError('new recovery cannot read parenthesized database')
                result = command(g, 'maint-run /usr/bin/xypm remove friends.p2', b'xsh> ', timeout=300)
                (out / 'new_remove.log').write_bytes(result)
                if b'maintenance: completed' not in result or b'committed transaction cleaned' not in result:
                    raise AssertionError('new recovery remove failed: ' + repr(result[-2000:]))
                report['checks'].append('parenthesized_database_reboot_and_remove')
            with closing(Disk(disk, temp, read_only=True)) as d:
                if d.info('/usr/share/p2/(runtime)/menu(test).vim') is not None:
                    raise AssertionError('removed file remains')
            report['checks'].append('removed_file_absent')
            report['status'] = 'passed'
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
