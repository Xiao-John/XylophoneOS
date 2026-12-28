#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Rebuild the BIOS ISO in XOS using an explicitly reused bootstrap kernel."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

from f31_kernel_rebuild_guest import (MAKE, MEDIA, ROOT, boot_product, build_inputs, copy_disk,
                                      exercise, load_report, read_products, record, stages)
from f31_native_rebuild_guest import boot
from package_p2_faults import resources
from prepare_glibc_gnu_seed import verify_installed
from process_wait_any_guest import verify_system_identity
from toolchain import TARGET
from xypm_format import require, sha_file
from xypm_image import Disk

KERNEL = 'kernel_boot.elf'
LAYOUT = 'kernel_layout.inc'


def assemble(system, output, disk, identity):
    guest = boot(system, output, disk, 'assemble', identity, 'ata')
    try:
        stage = {'name': 'assemble', 'baseline': list(resources(guest)), 'cases': []}
        exercise(guest, stage, 'exec-file /kernel/boot_media layout /kernel/' + KERNEL + ' /kernel/' + LAYOUT,
                 checks=(b'boot-media: layout kernel=',))
        exercise(guest, stage, MAKE + 'iso',
                 checks=(b'boot_sector_iso.asm', b'kernel_loader_iso_file.asm', b'boot-media: ISO sectors='))
        exercise(guest, stage, 'sync', expected=b'[files] sync=ok', code=None)
        return stage
    finally:
        guest.close()


def compare(system, output, work, products):
    require((output / LAYOUT).read_bytes() == (system / LAYOUT).read_bytes(), 'kernel layout differs')
    (work / 'empty').touch()
    subprocess.run([sys.executable, '-B', ROOT / 'scripts/make_iso.py',
                    '--boot', output / MEDIA[0], '--loader', output / MEDIA[1],
                    '--kernel', work / 'empty', '--file', 'KERNEL.ELF=' + str(system / KERNEL),
                    '--loader-slot', str(TARGET['iso_loader_slot_bytes']), '--output', work / 'reference.iso'],
                   check=True, stdout=subprocess.DEVNULL)
    require((work / 'reference.iso').read_bytes() == (output / MEDIA[2]).read_bytes(),
            'the guest ISO does not match the independent host writer')
    reference = {name: sha_file(system / name) for name in (KERNEL, LAYOUT, *MEDIA)}
    return {'bootstrap_sha256': reference, 'reference_iso_sha256': sha_file(work / 'reference.iso'),
            'identical_to_bootstrap': {n: products[n]['sha256'] == reference[n] for n in products}}


def run(args):
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    report = {'status': 'in_progress', 'runner_sha256': sha_file(Path(__file__)), 'boots': []}
    receipt = output / 'report.json'
    system = args.system.resolve(strict=True)
    try:
        base = load_report(args.kernel / 'report.json')
        with tempfile.TemporaryDirectory(dir=output) as directory:
            work = Path(directory)
            components, seed, _, binding = build_inputs(args, work)
            plan = list(stages(binding['units']))
            done = len(base['stages'])
            require(0 < done < len(plan) - 1 and base['status'] == 'verified_checkpoint'
                    and base['binding'] == binding
                    and [step['name'] for step in base['stages']] == [name for name, _, _ in plan[:done]]
                    and set(base['products']) == {n for _, _, names in plan[:done] for n in names},
                    'expected a verified pre-link kernel checkpoint')
            original = args.kernel / f'generation_{done}.img'
            disk = work / 'boot.img'
            require(sha_file(original) == base['disk_sha256'], 'kernel checkpoint changed')
            copy_disk(original, disk)
            require(sha_file(disk) == base['disk_sha256'], 'kernel disk copy differs')
            with Disk(disk, work) as fat:
                for name in (KERNEL, LAYOUT, *MEDIA):
                    require(fat.info('/kernel/' + name) is None, 'preexisting boot product: ' + name)
                fat.command('import', '/kernel/' + KERNEL, system / KERNEL)
                fat.command('sync')
            hashes = {**components['sources'], **seed, **binding['source_files'],
                      **{'/kernel/' + n: row['sha256'] for n, row in base['products'].items()},
                      '/kernel/' + KERNEL: sha_file(system / KERNEL)}
            verify_installed(disk, hashes, work)
            identity = binding['system']
            report.update(system=identity, checkpoint_disk_sha256=base['disk_sha256'],
                          checkpoint_products=base['products'], kernel_reused_sha256=hashes['/kernel/' + KERNEL])
            report['assemble'] = assemble(system, output, disk, identity)
            products = report['products'] = read_products(disk, output, (LAYOUT, *MEDIA))
            report['comparison'] = compare(system, output, work, products)
            hashes.update({'/kernel/' + n: row['sha256'] for n, row in products.items()})
            verify_installed(disk, hashes, work)
            record(receipt, report)
            boot_binding = {'package': binding['package'], 'native_id': identity['build_id']}
            for cpus in (1, 4):
                check = work / f'check_{cpus}.img'
                copy_disk(disk, check)
                require(sha_file(check) == sha_file(disk), 'boot disk copy differs')
                report['boots'].append(boot_product(output, check, boot_binding, cpus))
                verify_installed(check, hashes, work)
                check.unlink()
                record(receipt, report)
            verify_system_identity(system, identity)
            require(sha_file(original) == base['disk_sha256']
                    and sha_file(args.components / 'work.img') == binding['component_disk']
                    and sha_file(system / KERNEL) == report['kernel_reused_sha256']
                    and all(sha_file(output / n) == row['sha256'] for n, row in products.items()),
                    'boot artifacts changed')
            report['status'] = 'passed_native_bios_with_bootstrap_kernel'
    except Exception as error:
        report.update(status='failed', error=str(error))
        raise
    finally:
        record(receipt, report)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('system', 'kit', 'components', 'nasm', 'donor-manifest', 'make-receipt', 'kernel', 'output'):
        parser.add_argument('--' + option, required=True, type=Path)
    run(parser.parse_args())
