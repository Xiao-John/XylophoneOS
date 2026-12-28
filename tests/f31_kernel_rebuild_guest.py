#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Recompile the BIOS kernel in XOS, build its optical media there, and boot it."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from boot_smoke import Guest
from build_glibc_program import verify_elf
from f31_kernel_inputs import ASSEMBLY, prepare_sources
from f31_native_rebuild_guest import INSTALLED_SOURCE, PACKAGE, WC, boot, read_outputs
from glibc_release_packages_guest import command
from package_p2_faults import resources, sparse_copy
from package_p2_verify_guest import quiet_maintenance_guest
from prepare_glibc_gnu_seed import (DRIVER_DIR, FROZEN, LICENSES, MAKE_PATH, TOOLS,
                                    bind_make, driver_specs, install, sysroot_files, verify_installed)
from process_wait_any_guest import system_identity, verify_system_identity
from shell_launch_support import check_result
from task_smoke import send_bytes
from toolchain import TARGET, tool
from xos_app import application_sdk_check
from xypm_format import canonical, load_json, require, sha_file
from xypm_image import Disk
from xypm_sdk_profile import metadata_snapshot, require_stdio_marker, target_object

LINK = ('kernel.elf', 'kernel.map', 'kernel_boot.elf', 'kernel_layout.inc')
MEDIA = ('boot_sector_iso.bin', 'kernel_loader_iso_file.bin', 'xos-install.iso')
MAKE = 'gmake -B -r -f /native/kernel.mk '
SHELL_EXIT = b'xsh: program exited with status '


def record(path, value):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as temp:
        temp.write(canonical(value))
    Path(temp.name).replace(path)


def copy_disk(source, destination):
    # Every checkpoint starts in a private, empty directory. On APFS a clone
    # shares the read-only compiler and sysroot blocks across VM generations.
    if sys.platform == 'darwin':
        require(not destination.exists(), 'disk destination already exists')
        subprocess.run(['/bin/cp', '-cn', source, destination], check=True)
    else:
        sparse_copy(source, destination)


def load_report(path):
    # Timed guest results include fractional seconds. Package metadata uses
    # its own stricter reader. Require our runner's exact JSON encoding.
    with path.open('rb') as stream:
        raw = stream.read((1 << 20) + 1)
    require(len(raw) <= 1 << 20, 'guest report exceeds 1 MiB')
    value = json.loads(raw)
    require(canonical(value) == raw, 'non-canonical guest report')
    return value


def component_disk(root, kit, work):
    info = load_report(root / 'report.json')
    disk = root / 'work.img'
    require(info['status'] == 'passed_native_component_rebuild'
            and info['storage']['backend'] == 'ata_primary_master'
            and set(info['seed']['tools']) == {*TOOLS, MAKE_PATH}
            and sha_file(disk) == info['b_disk_sha256']
            and info['donor_receipt_sha256'] == sha_file(FROZEN)
            and info['runner_sha256'] == sha_file(ROOT / 'tests/f31_native_rebuild_guest.py'),
            'a completed F31 ATA component run is required')
    profile, profile_sha = metadata_snapshot(kit / 'profile.json')
    bound = application_sdk_check(kit / 'sdk', profile)
    sdk = info['application_sdk']
    require(profile_sha == sdk['profile_file_sha256'] and profile['id'] == sdk['profile_id']
            and bound['tree_sha256'] == sdk['sdk_tree_sha256']
            and bound['sdk_manifest_sha256'] == sdk['sdk_manifest_sha256'],
            'component SDK differs')
    source = info['sources']['/src/wc_source.xpk']
    for phase in ('a', 'b'):
        require(read_outputs(work, disk, phase, profile, source) == info['outputs'][phase],
                'component outputs changed')
    for name, product in info['outputs']['a'].items():
        if not name.endswith('.map'):
            require(product == info['outputs']['b'][name], 'component builds differ: ' + name)
    require(sha_file(WC) == info['sources']['/src/wc.c'], 'different wc source')
    verify_installed(disk, {**info['sources'], **info['seed']['tools']}, work)
    return info


def seed_inputs(components, kit, donor_manifest, make_receipt):
    """Recover the entire original inventory, including specs, sysroot and licenses."""
    release = load_json(FROZEN)
    asset = next(item for item in release['assets'] if item['name'] == 'release_manifest.json')
    require(sha_file(donor_manifest) == asset['sha256']
            and sha_file(make_receipt) == components['make']['receipt_sha256'],
            'component tool receipts changed')
    guest = load_json(donor_manifest)['guest_files']
    prefixes = tuple('/usr/share/licenses/' + name + '/' for name in LICENSES)
    inventory = {name: value for name, value in guest.items()
                 if name in TOOLS or name.startswith(prefixes)}
    profile, profile_sha = metadata_snapshot(kit / 'profile.json')
    _, inventory[MAKE_PATH] = bind_make(make_receipt, profile_sha, components['application_sdk'])
    inventory['/usr/share/licenses/gnu_make/COPYING'] = sha_file(make_receipt.parent / 'COPYING')
    inventory[DRIVER_DIR + '/specs'] = hashlib.sha256(driver_specs(profile).encode()).hexdigest()
    inventory.update({name: sha_file(path) for name, path in sysroot_files(kit, profile).items()})
    seed = components['seed']
    require(len(inventory) == seed['files']
            and {name: inventory[name] for name in (*TOOLS, MAKE_PATH)} == seed['tools']
            and hashlib.sha256(canonical(inventory)).hexdigest() == seed['inventory_sha256'],
            'component Seed inventory differs')
    return inventory


def stages(units):
    yield 'tools', ('assembly', 'image_tool'), ('boot_media', *ASSEMBLY)
    for index, folder in enumerate(('core', 'runtime', 'arch/x86_64', 'platform/pc', 'shared')):
        prefix = '/src/kernel/' + folder + '/' if folder != 'shared' else '/src/shared/'
        targets = tuple(f'unit_{i:02d}.o' for i, name in enumerate(units) if name.startswith(prefix))
        # Keep the retry window bounded even when a compiler runs for many minutes.
        for first in range(0, len(targets), 2):
            group = targets[first:first + 2]
            yield f'compile_{index}_{first // 2}', group, group
    yield 'link', ('link',), LINK
    yield 'media', ('iso',), MEDIA


def exercise(guest, stage, cmd, *, expected=b'kind=exited code=', checks=(), timeout=600,
             code=0, lines=()):
    print(stage['name'], cmd, flush=True)
    start = time.monotonic()
    result = command(guest, cmd, expected, timeout)
    seconds = round(time.monotonic() - start, 3)
    if expected == SHELL_EXIT:
        output = result.splitlines()
        require(SHELL_EXIT + str(code).encode() in output and all(line in output for line in lines),
                'missing quiet shell result: ' + cmd)
    elif code is not None:
        check_result(result, code, lines)
    require(all(needle in result for needle in checks), 'missing command output: ' + cmd)
    after = list(resources(guest))
    require(after == stage['baseline'], 'resource drift: ' + cmd)
    stage['cases'].append({'command': cmd, 'seconds': seconds, 'resources_after': after,
                           'exit_code': code, 'marker': expected.decode()})
    (guest.log_dir / (guest.name + '_serial.log')).write_bytes(guest.output)


def build_stage(system, output, disk, identity, name, targets, units):
    guest = boot(system, output, disk, name, identity, 'ata')
    try:
        stage = {'name': name, 'baseline': list(resources(guest)), 'cases': []}
        if name == 'tools':
            for program, expected in (('gmake', b'4.4.1'), ('x86_64-elf-g++', b'16.2.0'),
                                      ('x86_64-elf-ld', b'2.47'), ('x86_64-elf-strip', b'2.47')):
                exercise(guest, stage, program + ' --version', checks=(expected,))
            exercise(guest, stage, 'exec-file /usr/bin/nasm -v', checks=(b'NASM version 2.16.03',))
        for target in targets:
            if target.startswith('unit_'):
                source = units[int(target[5:-2])]
                checks = ((' -c ' + source + ' -o /kernel/' + target).encode(), b'-ffreestanding')
            else:
                checks = {'image_tool': (b'/native/boot_media.c -o /kernel/boot_media',),
                          'assembly': (b'entry.asm', b'interrupts.asm', b'ap_trampoline.asm'),
                          'link': (b'-T /src/kernel/arch/x86_64/kernel.ld', b'boot-media: layout kernel='),
                          'iso': (b'kernel_loader_iso_file.asm', b'boot-media: ISO sectors=')}[target]
            exercise(guest, stage, MAKE + target, checks=checks, timeout=14400)
        exercise(guest, stage, 'sync', expected=b'[files] sync=ok', code=None)
        return stage
    finally:
        guest.close()


def read_products(disk, output, names):
    products = {}
    with Disk(disk, output, read_only=True) as fat:
        for name in names:
            exported = fat.export('/kernel/' + name)
            products[name] = {'bytes': exported.stat().st_size, 'sha256': sha_file(exported)}
            require(products[name]['bytes'] > 0, 'empty product: ' + name)
            if name.endswith('.o'):
                target_object(exported.read_bytes(), name)
            if name == 'boot_media':
                verify_elf(exported)
                require_stdio_marker(exported.read_bytes(), name)
            if name in (*LINK, *MEDIA):
                exported.replace(output / name)
            else:
                exported.unlink()
    return products


def load_segments(path):
    data = path.read_bytes()
    require(data[:7] == b'\x7fELF\x02\x01\x01' and struct.unpack_from('<HH', data, 16) == (2, 62),
            'expected x86-64 kernel ELF')
    entry, phoff = struct.unpack_from('<QQ', data, 24)
    size, count = struct.unpack_from('<HH', data, 54)
    require(entry == TARGET['kernel_base'] and (size, count) == (56, 3), 'kernel header mismatch')
    segments = []
    for index, permission in enumerate((5, 4, 6)):
        kind, flags, offset, address, physical, file_bytes, memory, alignment = struct.unpack_from(
            '<IIQQQQQQ', data, phoff + index * size)
        require(kind == 1 and flags == permission and address == physical and alignment == 4096
                and offset + file_bytes <= len(data) and 0 < file_bytes <= memory
                and address + memory < TARGET['kernel_virtual_limit'], 'unexpected kernel segment')
        segments.append((address, memory, flags, data[offset:offset + file_bytes]))
    return segments


def compare_bootstrap(system, output, binding):
    """Compare only loaded bytes. The new native build ID must replace the host ID."""
    host = load_segments(system / 'kernel_boot.elf')
    native = load_segments(output / 'kernel_boot.elf')
    old = binding['system']['build_id'].encode()
    new = binding['native_id'].encode()
    require(len(old) == len(new) == 16 and old != new, 'invalid comparison identities')
    result = []
    for original, rebuilt in zip(host, native, strict=True):
        address, memory, flags, data = original
        replaced = data.replace(old, new)
        result.append({'host_address': address, 'host_memory_bytes': memory, 'host_flags': flags,
                       'native_address': rebuilt[0], 'native_memory_bytes': rebuilt[1], 'native_flags': rebuilt[2],
                       'host_file_bytes': len(data), 'native_file_bytes': len(rebuilt[3]),
                       'id_offsets': [match.start() for match in re.finditer(old, data)],
                       'host_sha256': hashlib.sha256(data).hexdigest(),
                       'host_with_native_id_sha256': hashlib.sha256(replaced).hexdigest(),
                       'native_sha256': hashlib.sha256(rebuilt[3]).hexdigest(),
                       'equal_with_native_id': original[:3] == rebuilt[:3] and replaced == rebuilt[3]})
    require(result[1]['id_offsets'] and not result[0]['id_offsets'] and not result[2]['id_offsets'],
            'unexpected host build identity layout')
    for name in binding['embedded_modules']:
        require((system / ('user_' + name + '.image.elf')).read_bytes() in native[1][3],
                'missing original user module in new kernel: ' + name)
    return {'equal_with_native_id': all(row['equal_with_native_id'] for row in result),
            'segments': result, 'embedded_modules': len(binding['embedded_modules'])}


def verify_media(output, binding):
    kernel = output / 'kernel.elf'
    stripped = output / 'kernel_boot.elf'
    loads = load_segments(stripped)
    require(loads == load_segments(kernel) and binding['native_id'].encode() in loads[1][3],
            'stripping changed loadable kernel bytes or kernel identity differs')
    require(not subprocess.check_output([tool('nm'), '-u', kernel]), 'unresolved kernel symbol')
    sections = subprocess.check_output([tool('readelf'), '-SW', kernel], text=True)
    forbidden = ('.ctors', '.dtors', '.preinit_array', '.init_array', '.fini_array',
                 '.tdata', '.tbss', '.dynamic', '.interp')
    require(not any(name in sections for name in forbidden), 'kernel requires unsupported runtime')
    asm = subprocess.check_output([tool('objdump'), '-d', kernel], text=True)
    require(not re.search(r'\b(?:[xyz]mm\d+|mm[0-7]|st\([0-7]\))\b', asm), 'unexpected kernel FP/SIMD')
    symbols = {}
    for line in subprocess.check_output([tool('nm'), '-n', kernel], text=True).splitlines():
        fields = line.split()
        if len(fields) == 3:
            symbols[fields[2]] = int(fields[0], 16)
    inputs = [line[5:] for line in (output / 'kernel.map').read_text().splitlines() if line.startswith('LOAD ')]
    require(inputs == ['/kernel/' + obj for obj in binding['objects']], 'link map does not match object plan')
    with tempfile.TemporaryDirectory(dir=output) as scratch:
        root = Path(scratch)
        subprocess.run([tool('objcopy'), '-O', 'binary', kernel, root / 'kernel.bin'], check=True)
        length = (root / 'kernel.bin').stat().st_size
        layout = {'kernel_load_address': symbols['kernel_start'], 'kernel_memory_end': symbols['kernel_end'],
                  'kernel_rodata_start': symbols['rodata_start'], 'kernel_data_start': symbols['data_start'],
                  'kernel_bootstrap_tables': symbols['kernel_bootstrap_tables'],
                  'kernel_elf_bytes': stripped.stat().st_size, 'kernel_file_bytes': length,
                  'kernel_disk_sectors': (length + 511) // 512, 'iso_file_max_bytes': TARGET['iso_file_max_bytes']}
        expected = ''.join(f'%define {name} {value}\n' for name, value in layout.items())
        require((output / 'kernel_layout.inc').read_text() == expected, 'native layout differs')
        (root / 'empty').touch()
        subprocess.run([sys.executable, '-B', ROOT / 'scripts/make_iso.py',
                        '--boot', output / MEDIA[0], '--loader', output / MEDIA[1],
                        '--kernel', root / 'empty', '--file', 'KERNEL.ELF=' + str(stripped),
                        '--loader-slot', str(TARGET['iso_loader_slot_bytes']), '--output', root / 'reference.iso'],
                       check=True, stdout=subprocess.DEVNULL)
        require((root / 'reference.iso').read_bytes() == (output / MEDIA[2]).read_bytes(),
                'guest ISO differs from the independent host builder')
    return layout


def start_product(image, output, disk, binding, cpus, name):
    guest = Guest(image, name, iso=True, work_disk=disk,
                  work_disk_backend='ata', log_dir=output, cpus=cpus)
    try:
        guest.expect(b'xos64> ', timeout=120)
        require(b'[boot] event=kernel_enter arch=x86_64 build=' + binding['native_id'].encode()
                in guest.output, 'booted the wrong kernel')
        start = len(guest.output)
        send_bytes(guest, b'vmtest\r')
        guest.expect(b'vmtest result=pass', start=start, timeout=60)
        guest.expect(b'xos64> ', start=start, timeout=60)
        send_bytes(guest, b'run\r')
        guest.expect(f'[smp] event=runtime online={cpus}'.encode(), timeout=90)
        guest.expect_supervisor(trace=True, timeout=90)
        quiet_maintenance_guest(guest)
        stage = {'name': name, 'cpus': cpus, 'vmtest': 'pass', 'baseline': list(resources(guest)), 'cases': [],
                 'qemu': subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0]}
        return guest, stage
    except BaseException:
        guest.close()
        raise


def boot_product(output, disk, binding, cpus):
    guest, stage = start_product(output / MEDIA[2], output, disk, binding, cpus, f'boot_{cpus}')
    try:
        # On SMP the short demo can print argv before the loader finishes
        # printing its trace. Check complete quiet-shell lines for this case.
        exercise(guest, stage, 'trace off', expected=b'xsh: trace off', code=None)
        exercise(guest, stage, 'exec demo f31', expected=SHELL_EXIT, code=42,
                 lines=(b'[demo] bss=zero data=valid argc=2', b'arg[0]=demo', b'arg[1]=f31',
                        b'[demo] stderr=valid', b'[demo] handles=checked create=denied'))
        exercise(guest, stage, 'trace on', expected=b'xsh: trace on', code=None)
        exercise(guest, stage, 'exec fault readonly', expected=b'kind=faulted code=0', code=None,
                 checks=(b'vector=14',))
        exercise(guest, stage, 'exec-file /out/b/xypm info ' + PACKAGE,
                 lines=((b'id: ' + PACKAGE.encode()), b'sha256: ' + binding['package'].encode()))
        wc = WC.read_bytes()
        text = '%d %d %d %s' % (wc.count(b'\n'), len(wc.split()), len(wc), INSTALLED_SOURCE)
        exercise(guest, stage, 'exec-file /out/b/wc ' + INSTALLED_SOURCE, lines=(text.encode(),))
        exercise(guest, stage, 'exec-file /kernel/boot_media layout /kernel/kernel_boot.elf '
                 '/kernel/kernel_layout.inc', code=1, checks=(b'cannot create a fresh output',))
        exercise(guest, stage, 'sync', expected=b'[files] sync=ok', code=None)
        return stage
    finally:
        guest.close()


def compact_driver_inputs(files, binding, work):
    # GCC exports its driver's options as one COLLECT_GCC_OPTIONS string.
    # An XOS startup string is at most 256 bytes including its terminator.
    # Carry the original per-unit cc1plus flags in a local specs file instead.
    recipe = files['/native/units.mk']
    lines = recipe.read_text().splitlines()
    flags = lines[1].removeprefix('FLAGS := -specs=$(CFG)/kernel.specs ').split()
    headers = lines[2].removeprefix('HEADERS := ')
    require(len(lines) == 3 + 3 * len(binding['units']) and '-g3' in flags,
            'unexpected compiler recipe')
    template = files['/native/kernel.specs'].read_text().rstrip()
    require(template.endswith('*cc1plus:\n-nostdinc++'), 'unexpected compiler specs')
    flags.remove('-ffreestanding')
    flags.remove('-nostdinc++')
    # -g3 additionally asks the preprocessor for macro definitions.
    flags.append('-dD')
    compact = [lines[0]]
    for i, name in enumerate(binding['units']):
        phony, rule, invocation = lines[3 + 3 * i:6 + 3 * i]
        target = f'unit_{i:02d}.o'
        suffix = ' -c $< -o $(OUT)/' + target
        require(invocation.startswith('\t$(CXX) $(FLAGS) ') and invocation.endswith(suffix)
                and rule == target + ': ' + name.replace('/src/', '$(SRC)/'),
                'unexpected compiler command')
        extra = invocation.removeprefix('\t$(CXX) $(FLAGS) ').removesuffix(suffix)
        extra = extra.replace('$(HEADERS)', headers).replace('$(CFG)', '/native').replace('$(SRC)', '/src')
        require('$' not in extra and '%' not in extra, 'unexpanded GCC option')
        spec = work / f'u{i:02d}.specs'
        spec.write_text(template + ' ' + ' '.join(flags) + ' ' + extra + '\n\n')
        files['/native/' + spec.name] = spec
        compact.extend([phony, rule, '\t$(CXX) -specs=$(CFG)/' + spec.name + ' -ffreestanding' + suffix])
    generated = work / 'compact.mk'
    generated.write_text('\n'.join(compact) + '\n')
    files['/native/full_units.mk'] = recipe
    files['/native/units.mk'] = generated
    # Keep the same source identity for the original compile plan. The full
    # input manifest binds both representations and every driver file.
    binding['driver'] = {'full_recipe_sha256': sha_file(recipe), 'compact_recipe_sha256': sha_file(generated),
                         'specs': len(binding['units'])}


def build_inputs(args, work):
    system = args.system.resolve(strict=True)
    identity = system_identity(system)
    origin = args.components / 'work.img'
    components = component_disk(args.components, args.kit, work)
    seed = seed_inputs(components, args.kit, args.donor_manifest, args.make_receipt)
    verify_installed(origin, seed, work)
    files, binding = prepare_sources(system, args.nasm, work)
    compact_driver_inputs(files, binding, work)
    sources = {name: sha_file(path) for name, path in files.items()}
    binding.update(system=identity, source_files=sources, component_disk=components['b_disk_sha256'],
                   component_system=components['system'], application_sdk=components['application_sdk'],
                   package=components['sources']['/src/wc_source.xpk'], seed=components['seed'],
                   make=components['make'], donor_receipt_sha256=components['donor_receipt_sha256'],
                   runner_sha256=sha_file(Path(__file__)),
                   preparation_sha256=sha_file(ROOT / 'tests/f31_kernel_inputs.py'))
    require(binding['native_id'] != identity['build_id'], 'native and host identities must differ')
    return components, seed, files, binding


def run(args):
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=args.resume)
    receipt = output / 'report.json'
    system = args.system.resolve(strict=True)
    origin = args.components / 'work.img'
    with tempfile.TemporaryDirectory(dir=output) as staging:
        work = Path(staging)
        components, seed, files, binding = build_inputs(args, work)
        identity = binding['system']
        sources = binding['source_files']
        plan = list(stages(binding['units']))
        checkpoints = [stage[0] for stage in plan[:-1]]
        require(args.stop_after is None or args.stop_after in checkpoints,
                'stop-after must name an intermediate stage: ' + ', '.join(checkpoints))
        if args.resume:
            report = load_report(receipt)
            require(report['binding'] == binding
                    and report['status'] in ('in_progress', 'failed', 'verified_checkpoint'),
                    'cannot resume a different or completed build')
            done = len(report['stages'])
            require([row['name'] for row in report['stages']] == [stage[0] for stage in plan[:done]],
                    'checkpoint order differs')
            require(args.stop_after is None or args.stop_after in checkpoints[done:],
                    'requested checkpoint already completed')
            disk = output / f'generation_{done}.img'
            require(sha_file(disk) == report['disk_sha256'], 'checkpoint disk differs')
        else:
            disk = output / 'generation_0.img'
            copy_disk(origin, disk)
            require(sha_file(disk) == binding['component_disk'], 'component disk changed during copy')
            with Disk(disk, work) as fat:
                install(fat, files)
                require(fat.info('/kernel') is None, 'kernel output directory already exists')
                fat.command('mkdir', '/kernel')
                fat.command('sync')
            verify_installed(disk, sources, work)
            report = {'binding': binding, 'status': 'in_progress', 'stages': [], 'products': {},
                      'disk_sha256': sha_file(disk)}
            record(receipt, report)
    try:
        report['status'] = 'in_progress'
        report.pop('error', None)
        for index, (name, targets, outputs) in enumerate(plan):
            if index < len(report['stages']):
                continue
            with tempfile.TemporaryDirectory(dir=output) as staging:
                scratch = Path(staging)
                pending = scratch / 'build.img'
                copy_disk(disk, pending)
                require(sha_file(pending) == report['disk_sha256'], 'checkpoint changed')
                stage = build_stage(system, output, pending, identity, name, targets, binding['units'])
                products = read_products(pending, output, outputs)
                following = output / f'generation_{index + 1}.img'
                pending.replace(following)
                report['products'].update(products)
                report['disk_sha256'] = sha_file(following)
                report['stages'].append(stage)
                record(receipt, report)
                disk.unlink()
                disk = following
            if name == args.stop_after:
                products = report['products']
                require(set(products) == {item for _, _, names in plan[:index + 1] for item in names},
                        'incomplete checkpoint product set')
                hashes = {'/kernel/' + n: value['sha256'] for n, value in products.items()}
                verify_installed(disk, {**components['sources'], **seed, **sources, **hashes}, output)
                verify_system_identity(system, identity)
                require(sha_file(origin) == binding['component_disk']
                        and sha_file(args.nasm) == binding['nasm']['package_sha256']
                        and sha_file(disk) == report['disk_sha256'], 'inputs changed before checkpoint')
                report['status'] = 'verified_checkpoint'
                return
        products = report['products']
        require(set(products) == {'boot_media', *binding['objects'], *LINK, *MEDIA},
                'missing guest build products')
        hashes = {'/kernel/' + name: result['sha256'] for name, result in products.items()}
        verify_installed(disk, {**components['sources'], **seed, **sources, **hashes}, output)
        require(all(sha_file(output / name) == products[name]['sha256'] for name in (*LINK, *MEDIA)),
                'exported products changed')
        report['layout'] = verify_media(output, binding)
        report['comparison'] = compare_bootstrap(system, output, binding)
        report['boots'] = []
        for cpus in (1, 4):
            with tempfile.TemporaryDirectory(dir=output) as staging:
                check = Path(staging) / 'boot.img'
                copy_disk(disk, check)
                require(sha_file(check) == report['disk_sha256'], 'native boot disk changed')
                report['boots'].append(boot_product(output, check, binding, cpus))
                verify_installed(check, hashes, output)
        verify_system_identity(system, identity)
        require(sha_file(origin) == binding['component_disk']
                and sha_file(args.nasm) == binding['nasm']['package_sha256']
                and sha_file(output / MEDIA[2]) == products[MEDIA[2]]['sha256'],
                'inputs changed during native build')
        report['status'] = 'passed_native_kernel_boot'
    except Exception as error:
        report['status'] = 'failed'
        report['error'] = str(error)
        raise
    finally:
        record(receipt, report)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('system', 'kit', 'components', 'nasm', 'donor-manifest', 'make-receipt', 'output'):
        parser.add_argument('--' + option, required=True, type=Path)
    parser.add_argument('--resume', action='store_true', help='restart at the last synced stage')
    parser.add_argument('--stop-after', help='verify a completed intermediate stage and exit')
    run(parser.parse_args())
