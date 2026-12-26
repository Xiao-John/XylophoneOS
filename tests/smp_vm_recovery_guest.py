# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""One four-CPU thread/VM run against a source-bound ordinary system image."""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from boot_smoke import Guest
from dash_b2_smoke import build_probe
from make_work_disk import create_fat32
from process_smoke import command, resources
from task_smoke import send_bytes, pump
from work_disk import transfer


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    system, out = args.system.resolve(), args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    manifest = json.loads((system / 'manifest.json').read_text())
    for path, expected in manifest['sources'].items():
        if sha(ROOT / path) != expected:
            raise ValueError('source changed since system build: ' + path)
    for path, artifact in manifest['artifacts'].items():
        if sha(system / path) != artifact['sha256']:
            raise ValueError('artifact changed since system build: ' + path)
    cow_source = ROOT / 'tests/fixtures/cow2_runtime_probe.c'
    cow_binary = out / 'cow2.elf'
    build_probe(cow_source, cow_binary, system / 'sdk')
    report = {'status': 'failed', 'cpus': 4, 'build_id': manifest['build_id'],
              'image_sha256': sha(system / 'xos-install.iso'),
              'thread_probe_sha256': sha(system / 'user_threading_core_probe.image.elf'),
              'cow_source_sha256': sha(cow_source), 'cow_elf_sha256': sha(cow_binary),
              'runner_sha256': sha(Path(__file__)), 'checks': [],
              'scope': 'one ordinary four-CPU thread and VM lifetime run; no fault-injection matrix'}
    guest = None
    try:
        with tempfile.TemporaryDirectory(prefix='smp_vm_', dir=out) as temporary:
            disk = Path(temporary) / 'work.img'
            create_fat32(disk, 512)
            transfer(disk, 'mkdir', '/bin')
            transfer(disk, 'import', '/bin/threading.elf', system / 'user_threading_core_probe.image.elf')
            transfer(disk, 'import', '/bin/child.elf', system / 'user_demo.image.elf')
            transfer(disk, 'import', '/bin/cow2.elf', cow_binary)
            guest = Guest(system / 'xos-install.iso', 'smp_vm', work_disk=disk,
                          cpus=4, iso=True, log_dir=out)
            guest.expect(b'xos64> ', timeout=40)
            send_bytes(guest, b'run\r')
            guest.expect(b'[smp] event=runtime online=4', timeout=30)
            guest.expect_supervisor(trace=True, timeout=40)
            command(guest, 'demo quiet', b'demo tasks')
            pump(guest, .3)
            baseline = resources(guest)
            report['baseline_resources'] = baseline
            thread_output = command(guest, 'exec-file /bin/threading.elf core',
                                    b'kind=exited code=', timeout=90)
            if (b'[threading] shared stack tls fpu preempt prepare rollback join detach wait timeout pins=ok'
                    not in thread_output or b'kind=exited code=0' not in thread_output):
                raise AssertionError(thread_output[-4000:])
            after_thread = resources(guest)
            if after_thread != baseline:
                raise AssertionError(('thread resources', baseline, after_thread))
            report['checks'].append('thread_prepare_rollback_join_detach_wait_and_exact_recovery')
            cow_output = command(guest, 'exec-driver /bin/cow2.elf', b'kind=exited code=', timeout=180)
            if (b'[cow2-runtime] parent_exit_child_write=PASS' not in cow_output or
                    b'kind=exited code=0' not in cow_output):
                raise AssertionError(cow_output[-4000:])
            after_cow = resources(guest)
            if after_cow != baseline:
                raise AssertionError(('VM resources', baseline, after_cow))
            report['checks'].append('mprotect_fork_parent_exit_child_cow_munmap_and_exact_recovery')
            report['status'] = 'passed'
    except BaseException as error:
        report['error'] = str(error)
        raise
    finally:
        if guest:
            guest.close()
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f'PASS four-CPU thread/VM recovery | build {manifest["build_id"]}')


if __name__ == '__main__':
    main()
