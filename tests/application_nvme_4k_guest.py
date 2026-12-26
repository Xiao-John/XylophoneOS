# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""One NVMe 4Kn/VT-d application-only consumer, recovery guard and exact readback."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'tests'), str(ROOT / 'scripts')]
from application_files_guest import metadata
from boot_smoke import Guest
from foundation_boot_guest import sha, write_evidence
from foundation_memory_guest import command_recipe, no_guest_faults, verify_system
from make_application_work_disk import create
from process_smoke import command
from task_smoke import send_bytes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--cpus', type=int, choices=(1, 2, 4), default=1,
                        help='explicit CPU count for a matching kernel profile; default 1')
    parser.add_argument('--seed-kib', type=int, choices=(256, 3072), default=256,
                        help='actual preseeded file size in KiB; default 256')
    parser.add_argument('--startup-timeout', type=int, default=90,
                        help='bounded Xshell startup observation in host seconds, 90..600; default 90')
    args = parser.parse_args()
    if not 90 <= args.startup_timeout <= 600:
        parser.error('--startup-timeout must be 90..600 host seconds')
    system, output = args.system.resolve(), args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    if any(output.iterdir()):
        raise ValueError('use a fresh 4Kn application guest evidence directory')
    report = {'status': 'failed', 'checks': [], 'requested_cpus': args.cpus,
              'seed_kib': args.seed_kib, 'startup_timeout_seconds': args.startup_timeout,
              'files_to_xshell_host_seconds': None,
              'startup_timing': 'host monotonic observation of Files task creation to first xsh> prompt',
              'scope': 'Q35 TCG, required Intel VT-d, NVMe namespace 1 with 4096-byte blocks; whole-device application volume',
              'not_run': ['4Kn_FAT', 'guest_fault_injection', 'power_loss', 'physical_hardware',
                          'multi_cpu_storage_concurrency']}
    bindings = {}
    guest = None

    def mark(name):
        report['checks'].append(name)
        print('PASS ' + name, flush=True)

    def app(line):
        return command(guest, 'app-files ' + line, b'[app-files] result=0', timeout=45)

    try:
        identity = verify_system(system)
        bindings['system'] = identity
        manifest = json.loads((system / 'manifest.json').read_text())
        storage = manifest['storage_backend']
        region = storage.get('application_volume', {})
        if (storage.get('backend') != 'nvme_pcie_nvm' or storage.get('pci_instance') != 49 or
                storage.get('namespace_id') != 1 or storage.get('dma_remapping') != 'intel_vtd_required' or
                region.get('start_block') != 0 or not 4096 <= region.get('blocks', 0) <= 65536):
            raise ValueError('requires sealed NVMe 00:06.0, VT-d, and whole-device application region of 16..256 MiB')
        report.update(build_id=manifest['build_id'], storage_backend=storage)
        bindings['runner'] = {'path': 'tests/application_nvme_4k_guest.py', 'sha256': sha(Path(__file__))}
        with tempfile.TemporaryDirectory(prefix='xos_application_4kn_') as temporary:
            folder = Path(temporary)
            disk = folder / 'application.img'
            uuid = '4f37c6897adc4ac5bd15ac1f625e4901'
            prepared = create(disk, 0, region['blocks'], uuid, folder / 'host_build')
            payload = bytes((i * 17 + i // 4093 + 19) % 251 for i in range(args.seed_kib * 1024))
            source = folder / 'prepared.bin'
            source.write_bytes(payload)
            image_tool = [sys.executable, str(ROOT / 'scripts/application_volume_image.py'),
                          '--output', str(folder / 'host_build')]

            def offline(operation, *arguments):
                subprocess.run([*image_tool, operation, str(disk), *map(str, arguments), '--uid', '1', '--gid', '1'],
                               check=True, stdout=subprocess.DEVNULL)

            offline('file-create', 'large', '0640')
            offline('file-put', 'large', 0, source)
            report['offline_prepared_bytes'] = len(payload)
            report['prepared_sha256'] = hashlib.sha256(payload).hexdigest()
            report['volume_uuid'] = prepared['volume_uuid']
            guest = Guest(system / 'xos-install.iso', 'application_nvme_4k', work_disk=disk,
                          qmp_enabled=False, log_dir=output, iso=True, work_disk_backend='nvme',
                          work_disk_logical_bytes=4096, dma_remapping=True, cpus=args.cpus)
            executable = Path(guest.command[0]).resolve()
            bindings['qemu'] = {'executable_sha256': sha(executable)}
            report['qemu_version'] = subprocess.check_output([str(executable), '--version'], text=True, timeout=10).splitlines()[0]
            report['qemu_command_recipe'] = command_recipe(guest.command, system, disk, guest)
            ready = b'[dma] isolation=vtd active=1 default=deny root_bus=0 allocator_started=0'
            if guest.expect_any((ready, b'[boot] result=failed', b'BOOT_ERROR:'), timeout=60) != ready:
                raise AssertionError('firmware or required VT-d rejected the profile')
            guest.expect(b'name=files bootstrap=trusted_segments', timeout=60)
            files_observed = time.monotonic()
            guest.expect(b'xos64> ', timeout=60)
            send_bytes(guest, b'run\r')
            startup_started = time.monotonic()
            print(f'STARTUP seed_kib={args.seed_kib} timeout_seconds={args.startup_timeout}', flush=True)
            try:
                guest.expect_supervisor(timeout=args.startup_timeout)
            finally:
                report['startup_host_elapsed_seconds'] = time.monotonic() - startup_started
            report['files_to_xshell_host_seconds'] = time.monotonic() - files_observed
            print(f"STARTUP ready files_to_xshell_host_seconds={report['files_to_xshell_host_seconds']:.6f}",
                  flush=True)
            app('state')
            before = metadata(app('stat large'))
            if before[1] != len(payload):
                raise AssertionError(f'native mount did not recover the real {args.seed_kib}KiB file')
            tail = app(f'read large {len(payload) - 32} 32')
            if b'hex=' + payload[-32:].hex().encode() not in tail:
                raise AssertionError('guest native read differs at the end of the paged file')
            mark(f'vtd_4kn_native_mount_and_read_real_{args.seed_kib}kib_file')
            patch = b'nvme4k'
            app('write large 4094 ' + patch.decode())
            expected = bytearray(payload)
            expected[4094:4094 + len(patch)] = patch
            crossing = app('read large 4092 12')
            if b'hex=' + expected[4092:4104].hex().encode() not in crossing:
                raise AssertionError('guest cross-page rewrite differs')
            far = (1 << 32) + 4094
            sparse = b'persist4kn'
            app(f'write large {far} ' + sparse.decode())
            sparse_read = app(f'read large {far - 2} {len(sparse) + 2}')
            if b'hex=0000' + sparse.hex().encode() not in sparse_read:
                raise AssertionError('guest sparse >4GiB data/hole differs')
            after = metadata(app('stat large'))
            if after[0] != before[0] or after[1] != far + len(sparse) or after[2] <= before[2]:
                raise AssertionError('object identity, full 64-bit size or generation differs')
            app('sync')
            mark('real_4kn_cross_page_write_sparse64_and_flush')
            command(guest, 'files-recover', b'[files-recover] result=-5', timeout=30)
            app('state')
            mark('healthy_application_only_recovery_busy_preserves_consumer')
            snapshot = command(guest, 'files-resources', b'kernel_dma_reclamation=unobserved', timeout=30)
            flush = re.search(rb'\[storage-flush\] submitted=(\d+) succeeded=(\d+)', snapshot)
            if (b'[storage] backend=nvme' not in snapshot or b'logical_bytes=4096' not in snapshot or
                    b'ready=1 failed=0' not in snapshot or b'mounted=0' not in snapshot or
                    not flush or int(flush[1]) == 0 or flush[1] != flush[2]):
                raise AssertionError(f'missing real 4Kn application-only backend state: {snapshot!r}')
            report['flush_completed'] = int(flush[2])
            report['object_id'], report['file_size'], report['content_generation'] = after
            mark('actual_nvme_geometry_flush_counters_and_absent_fat')
            no_guest_faults(bytes(guest.output))
            guest.close()
            (output / 'application_nvme_4k.serial.log').write_bytes(guest.output)
            guest = None
            exported = output / 'large_readback.bin'
            offline('file-get', 'large', 0, len(payload), exported)
            if exported.read_bytes() != expected:
                raise AssertionError(f'offline full {args.seed_kib}KiB readback differs after guest writes')
            sparse_export = output / 'sparse_readback.bin'
            offline('file-get', 'large', far - 2, len(sparse) + 2, sparse_export)
            if sparse_export.read_bytes() != b'\0\0' + sparse:
                raise AssertionError('offline sparse readback differs')
            report['disk_after_sha256'] = sha(disk)
            mark(f'offline_exact_{args.seed_kib}kib_preservation_and_sparse_readback')
            if verify_system(system) != identity:
                raise ValueError('source or system changed during the guest run')
            report['status'] = 'passed'
    except (Exception, KeyboardInterrupt) as error:
        report['error'] = str(error)
        raise
    finally:
        try:
            if guest:
                guest.close()
                (output / 'failed.serial.log').write_bytes(guest.output)
        finally:
            write_evidence(output, report, bindings)
    print('APPLICATION_NVME_4K_GUEST_PASS', flush=True)


if __name__ == '__main__':
    main()
