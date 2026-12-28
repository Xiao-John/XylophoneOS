# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Prepare the x86-64 BIOS kernel build using only source and the original user modules."""
import hashlib
from pathlib import Path
import re
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from toolchain import COMMON_FLAGS, TARGET, X86_FLAGS
from xypm_format import canonical, load_json, require, sha_file, strict_json, verify_package

FIXTURES = ROOT / 'tests/fixtures/f31_native_rebuild'
KERNEL_DIRS = ('core', 'runtime', 'arch/x86_64', 'platform/pc')
BLOBS = ('heartbeat', 'spinner', 'receiver', 'sender', 'probe', 'quitter')
ASSEMBLY = ('entry.o', 'interrupts.o', 'ap_trampoline.o')
TASKS_GC = ('--param=ggc-min-expand=8', '--param=ggc-min-heapsize=4096')


def digest(value):
    return hashlib.sha256(canonical(value)).hexdigest()


def module_headers(system, metadata, compact=None):
    # The system manifest covers each embedded ELF, but the C++ headers are
    # intermediate build files. Replay their encoding and verify the actual
    # bytes are present in the system being used as the bootstrap.
    kernel = (system / 'kernel_boot.elf').read_bytes()
    blobs = ['#pragma once', '#include <xos/types.hpp>', 'namespace xos::user_blobs {']
    for name in BLOBS:
        data = (system / ('user_' + name + '.bin')).read_bytes()
        require(data and data in kernel, 'bootstrap demo absent from kernel: ' + name)
        values = ', '.join('0x%02x' % byte for byte in data)
        blobs += [f'inline constexpr xos::u8 {name}[] = {{ {values} }};',
                  f'inline constexpr xos::u32 {name}_size = {len(data)};']
    blobs.append('}')
    require((system / 'user_blobs.hpp').read_bytes() == ('\n'.join(blobs) + '\n').encode(),
            'intermediate user demo header differs')

    header = ['#pragma once', '#include <xos/types.hpp>', 'namespace xos::user_images {',
              'struct segment { u64 address, offset, files, memory; u32 permissions; };',
              'struct module { const char* name; const u8* bytes; u64 size; };']
    modules = []
    for member in metadata['artifacts']:
        match = re.fullmatch(r'user_([a-z0-9_]+)\.image\.elf', member)
        if not match:
            continue
        name = match.group(1)
        data = (system / member).read_bytes()
        if data not in kernel:
            continue  # disk-only tool
        modules.append(name)
        values = ','.join('0x%02x' % byte for byte in data)
        header.append(f'inline constexpr u8 {name}[] = {{ {values} }};')
        if name not in ('supervisor', 'files'):
            continue
        suffix = '' if name == 'supervisor' else '_files'
        header.append(f'inline constexpr segment bootstrap_segments{suffix}[] = {{')
        entry, phoff = struct.unpack_from('<QQ', data, 24)
        stride, count = struct.unpack_from('<HH', data, 54)
        for index in range(count):
            kind, flags, offset, address, _, size, memory, _ = struct.unpack_from(
                '<IIQQQQQQ', data, phoff + index * stride)
            if kind == 1 and memory:
                header.append('{%d,%d,%d,%d,%d},' % (address, offset, size, memory, flags))
        header.extend(['};', f'inline constexpr u64 bootstrap_entry{suffix} = {entry};'])
    require(modules[:2] == ['supervisor', 'files'], 'unexpected bootstrap task inventory')
    header.append('inline constexpr module catalog[] = {')
    header.extend(f'{{"{name}", {name}, sizeof({name})}},' for name in modules[2:])
    header.extend(['};', '}'])
    require((system / 'user_images.hpp').read_bytes() == ('\n'.join(header) + '\n').encode(),
            'intermediate user program header differs')
    if compact is not None:
        # GCC 16 can embed the exact bytes directly. Avoid materializing hundreds
        # of thousands of integer tokens in a 256 MiB guest compiler process.
        lines = []
        for line in header:
            image = re.match(r'inline constexpr u8 ([a-z0-9_]+)\[\] = \{ ', line)
            if image:
                name = image.group(1)
                lines.extend([f'inline constexpr u8 {name}[] = {{',
                              f'#embed "modules/user_{name}.image.elf"', '};'])
            else:
                lines.append(line)
        compact.write_text('\n'.join(lines) + '\n')
    return modules


def nasm_files(package, system_id, work):
    port = ROOT / 'src/ports/nasm'
    lock = load_json(port / 'source_lock.json')
    names = {'usr/bin/nasm', 'usr/share/nasm/build_receipt.json', 'usr/share/licenses/thirdparty.nasm/LICENSE'}
    files = {}

    def capture(event, item, data):
        if item['path'] not in names:
            return
        path = '/' + item['path']
        if event == 'begin':
            files[path] = work / Path(path).name
            files[path].touch(exist_ok=False)
        if event == 'data':
            with files[path].open('ab') as output:
                output.write(data)

    verified = verify_package(package, sink=capture)
    manifest = verified['manifest']
    require(manifest['id'] == 'thirdparty.nasm' and manifest['upstream_version'] == lock['version']
            and set(files) == {'/' + path for path in names}, 'expected complete NASM XPK')
    info = strict_json(files['/usr/share/nasm/build_receipt.json'].read_bytes())
    require(info['recipe_sha256'] == sha_file(port / 'build.py')
            and info['input'] == {'archive': lock['archive'], 'sha256': lock['sha256']}
            and info['sdk']['sdk_build_id'] == system_id
            and [item['sha256'] for item in info['binaries'] if item['path'] == 'usr/bin/nasm']
            == [sha_file(files['/usr/bin/nasm'])], 'NASM build receipt mismatch')
    return files, {'package_sha256': verified['sha256'], 'version': lock['version'],
                   'archive_sha256': lock['sha256'], 'sdk_build_id': system_id,
                   'nasm_sha256': sha_file(files['/usr/bin/nasm'])}


def kernel_sources(metadata):
    folders = ['src/kernel/' + name for name in (*KERNEL_DIRS, 'include')]
    folders += ['src/shared/include', 'src/shared/runtime', 'src/boot/x86']
    suffixes = ('.h', '.hpp', '.inc', '.cpp', '.asm', '.ld')
    paths = {item.relative_to(ROOT).as_posix(): item
             for folder in folders for item in (ROOT / folder).rglob('*')
             if item.suffix in suffixes}
    prefixes = tuple(folder + '/' for folder in folders)
    expected = {name for name in metadata['sources']
                if name.endswith(suffixes) and name.startswith(prefixes)}
    require(set(paths) == expected, 'kernel source inventory differs')
    for name, item in paths.items():
        require(sha_file(item) == metadata['sources'][name], 'kernel source drift: ' + name)
    return {'/' + name: paths[name] for name in sorted(paths)}


def compile_rules(files, metadata):
    folders = ['/src/kernel/' + folder for folder in KERNEL_DIRS] + ['/src/shared/runtime']
    units = [name for folder in folders for name in sorted(files)
             if str(Path(name).parent) == folder and name.endswith('.cpp')]
    objects = ['entry.o', *(f'unit_{index:02d}.o' for index in range(len(units))), *ASSEMBLY[1:]]
    require(len(objects) + 16 <= 64, 'native link requires a response file')
    lines = ['OBJECTS := ' + ' '.join('$(OUT)/' + obj for obj in objects)]
    flags = [*COMMON_FLAGS, *X86_FLAGS]
    lines.append('FLAGS := -specs=$(CFG)/kernel.specs ' + ' '.join(flags))
    lines.append('HEADERS := -I$(CFG)/resource_include -I$(SRC)/kernel/include '
                 '-I$(SRC)/kernel -I$(SRC)/shared/include')
    linked = ['kernel_entry.o']
    for index, name in enumerate(units):
        out = '/' + name[1:].replace('/', '_') + '.o'
        commands = [c for c in metadata['commands'] if c[-1].endswith(out) and c[-2] == '-o'
                    and c[0].endswith('g++')]
        require(len(commands) == 1 and commands[0][1:1 + len(flags)] == flags
                and commands[0][-3].endswith(name), 'kernel compilation profile changed: ' + name)
        options = commands[0][1 + len(flags):commands[0].index('-I')]
        expected = []
        if name.endswith('/virtio_gpu.cpp'):
            expected = ['-DXOS_VGPU_' + key.upper() + '=' + str(metadata['virtio_gpu'][key])
                        for key in ('dma_page_limit', 'poll_limit')]
        require(options == expected, 'unexpected per-unit options')
        command = commands[0]
        root = command[-3][:-len(name)]
        build = command[-1][:-len(out)]
        includes = [build + '/resource_include', root + '/src/kernel/include', root + '/src/kernel',
                    root + '/src/shared/include', root + name.rsplit('/', 1)[0], build]
        expected_args = [item for folder in includes for item in ('-I', folder)]
        expected_args.extend(['-ffile-prefix-map=' + root + '=.', '-c'])
        require(command[command.index('-I'):-3] == expected_args, 'unexpected header search order')
        linked.append(out[1:])
        source = '$(SRC)/' + name.removeprefix('/src/')
        target = objects[index + 1]
        if name == '/src/kernel/runtime/tasks.cpp':
            options = [*options, *TASKS_GC]
        lines.extend([f'.PHONY: {target}', f'{target}: {source}',
                      '\t$(CXX) $(FLAGS) ' + ''.join(arg + ' ' for arg in options)
                      + '$(HEADERS) -I' + source.rsplit('/', 1)[0]
                      + ' -I$(CFG) -ffile-prefix-map=$(SRC)=./src -c $< -o $(OUT)/' + target])
    linked.extend(('kernel_interrupts.o', 'ap_trampoline.o'))
    commands = [c for c in metadata['commands'] if c[-1].endswith('/kernel.elf') and c[-2] == '-o']
    require(len(commands) == 1 and [Path(arg).name for arg in commands[0] if arg.endswith('.o')] == linked,
            'native build omits or reorders a kernel object')
    return units, objects, '\n'.join(lines) + '\n'


def bootstrap_header(system, metadata):
    # This generated header is an intermediate, outside the artifact list.
    # Reconstruct the exact quiet ATA boot settings from bound inputs.
    settings = {'EASTER_EGGS': int(TARGET['easter_eggs']), 'CAPACITY_PROBE': 0,
                'CLOCK_IRQ_PROBE': 0, 'VM1_PROBE': 0, 'COW1_PROBE': 0,
                'COW_FORK': int(metadata['cow_fork']), 'FILES_UNCERTAIN_PROBE': 0,
                'BLOCK_VIRTIO_INSTANCE': '0u', 'BLOCK_NVME_INSTANCE': '0u',
                'DMA_IOMMU_REQUIRED': 0, 'DMA_TRUSTED_COMPATIBILITY': 0}
    head = '#define XOS_BUILD_ID "' + metadata['build_id'] + '"\n'
    rest = ''.join(f'#define XOS_{name} {value}\n' for name, value in settings.items())
    require((system / 'build_info.hpp').read_bytes() == (head + rest).encode(),
            'unexpected build configuration header')
    return head, rest


def prepare_sources(system, package, work):
    metadata = load_json(system / 'manifest.json')
    require(metadata.get('quiet_demos_on_launch') and metadata['configuration'] == TARGET
            and metadata['storage_backend']['backend'] == 'ata_primary_master'
            and metadata['storage_backend']['dma_remapping'] == 'dma_denied'
            and not any(metadata.get(name) for name in ('clock_irq_probe', 'capacity_probe', 'vm1_probe',
                                                        'cow1_probe', 'files_uncertain_probe')),
            'expected the quiet, default ATA BIOS profile')
    files = kernel_sources(metadata)
    compact = work / 'user_images.hpp'
    modules = module_headers(system, metadata, compact)
    files['/native/user_images.hpp'] = compact
    for module in modules:
        name = 'user_' + module + '.image.elf'
        require(sha_file(system / name) == metadata['artifacts'][name]['sha256'],
                'embedded user module differs: ' + module)
        files['/native/modules/' + name] = system / name
    resource = 'resource_include/xos/resource_profile.h'
    require(sha_file(system / resource) == metadata['artifacts'][resource]['sha256'],
            'resource profile differs')
    for name in ('user_blobs.hpp', resource):
        files['/native/' + name] = system / name
    for name in ('kernel.mk', 'kernel.specs', 'boot_media.c'):
        files['/native/' + name] = FIXTURES / name
    units, objects, recipe = compile_rules(files, metadata)
    generated = work / 'units.mk'
    generated.write_text(recipe)
    files['/native/units.mk'] = generated
    tools, nasm = nasm_files(package, metadata['build_id'], work)
    files.update(tools)
    first, rest = bootstrap_header(system, metadata)
    inputs = {name: sha_file(item) for name, item in files.items()}
    identity = digest({'source_sha256': metadata['source_sha256'], 'files': inputs, 'nasm': nasm,
                       'base_header': first + rest})
    build_header = work / 'build_info.hpp'
    build_header.write_text('#define XOS_BUILD_ID "' + identity[:16] + '"\n' + rest)
    files['/native/build_info.hpp'] = build_header
    return files, {'native_id': identity[:16], 'native_source_sha256': identity,
                   'nasm': nasm, 'units': units, 'objects': objects, 'embedded_modules': modules,
                   'original_header_sha256': sha_file(system / 'build_info.hpp')}
