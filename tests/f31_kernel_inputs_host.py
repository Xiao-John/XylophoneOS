#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check native kernel inputs and reject profile changes before starting QEMU."""
import argparse
from copy import deepcopy
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from f31_kernel_inputs import (BLOBS, ROOT, TASKS_GC, bootstrap_header, compile_rules,
                               kernel_sources, module_headers, nasm_files, prepare_sources)
from process_wait_any_guest import system_identity, verify_system_identity
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from xypm_format import canonical, load_json, require, sha_file


def compare_embedding(system, files, scratch):
    """Compile the same production TU using each encoding and compare the full stripped objects."""
    root = scratch / 'embed'
    (root / 'modules').mkdir(parents=True)
    for name, source in files.items():
        if name == '/native/user_images.hpp' or name.startswith('/native/modules/'):
            shutil.copyfile(source, root / name.removeprefix('/native/'))
    source = ROOT / 'src/kernel/runtime/tasks.cpp'
    flags = [*COMMON_FLAGS, *X86_FLAGS, '-I', system / 'resource_include', '-I', ROOT / 'src/kernel/include',
             '-I', ROOT / 'src/kernel', '-I', ROOT / 'src/shared/include', '-I', source.parent]
    result = {}
    for label, extra in (('original', ()), ('compact', (*TASKS_GC, '-I', root))):
        obj = root / (label + '.o')
        stripped = root / (label + '_stripped.o')
        subprocess.run([tool('g++'), *flags, *extra, '-I', system, '-ffile-prefix-map=' + str(ROOT) + '=.',
                        '-c', source, '-o', obj], check=True)
        subprocess.run([tool('objcopy'), '--strip-debug', obj, stripped], check=True)
        result[label] = sha_file(stripped)
    require(result['original'] == result['compact'], 'embedded modules changed the stripped tasks object')
    return {'stripped_sha256': result['original'], 'original_bytes': (system / 'user_images.hpp').stat().st_size,
            'compact_bytes': (root / 'user_images.hpp').stat().st_size,
            'compiler': subprocess.check_output([tool('g++'), '--version'], text=True).splitlines()[0]}


def check(system, package, scratch, compare=False):
    identity = system_identity(system)
    metadata = load_json(system / 'manifest.json')
    files, native = prepare_sources(system, package, scratch)
    modules = ['/native/modules/user_' + name + '.image.elf' for name in native['embedded_modules']]
    references = re.findall(r'^#embed "([^"]+)"$', files['/native/user_images.hpp'].read_text(), re.M)
    require(['/native/' + path for path in references] == modules, 'wrong embedded module references')
    require(native['native_id'] != metadata['build_id'] and
            {name for name in files if name.endswith(('.o', '.a', '.elf', '.bin', '.iso'))} == set(modules),
        'unexpected prebuilt kernel input')
    for name in modules:
        require(files[name] == system / Path(name).name, 'unbound embedded module')
    original = {name: sha_file(item) for name, item in files.items()}
    with tempfile.TemporaryDirectory(dir=scratch) as other:
        sources, repeated = prepare_sources(system, package, Path(other))
        require(native == repeated and original == {name: sha_file(item) for name, item in sources.items()},
                'repeated generated inputs differ')
    checks = []

    def reject(label, operation, marker):
        try:
            operation()
        except ValueError as error:
            require(marker in str(error), 'unexpected rejection for ' + label + ': ' + str(error))
            checks.append({'case': label, 'diagnostic': str(error)})
            return
        raise AssertionError('accepted changed input: ' + label)

    header = scratch / 'base'
    header.mkdir()
    original_header = (system / 'build_info.hpp').read_text()
    (header / 'build_info.hpp').write_text(original_header.replace('XOS_DMA_IOMMU_REQUIRED 0',
                                                                 'XOS_DMA_IOMMU_REQUIRED 1'))
    reject('foreign_dma_config', lambda: bootstrap_header(header, metadata), 'unexpected build configuration')
    (header / 'build_info.hpp').write_text(original_header + '#define XOS_EXTRA_OPTION 1\n')
    reject('extra_build_option', lambda: bootstrap_header(header, metadata), 'unexpected build configuration')

    def commands(copy):
        return next(c for c in copy['commands'] if c[-1].endswith('/kernel.elf') and c[-2] == '-o')

    changed = deepcopy(metadata)
    link = commands(changed)
    link.remove(next(name for name in link if name.endswith('/kernel_entry.o')))
    reject('missing_entry', lambda: compile_rules(files, changed), 'omits or reorders')
    changed = deepcopy(metadata)
    link = commands(changed)
    link.insert(-2, '/kernel/extra.o')
    reject('extra_object', lambda: compile_rules(files, changed), 'omits or reorders')
    changed = deepcopy(metadata)
    changed['virtio_gpu']['dma_page_limit'] += 1
    reject('changed_gpu_limit', lambda: compile_rules(files, changed), 'unexpected per-unit options')
    changed = deepcopy(metadata)
    compiler = next(c for c in changed['commands'] if c[-1].endswith('src_kernel_runtime_tasks.cpp.o'))
    compiler.remove('-ffreestanding')
    reject('changed_cpp_profile', lambda: compile_rules(files, changed), 'kernel compilation profile changed')
    changed = deepcopy(metadata)
    compiler = next(c for c in changed['commands'] if c[-1].endswith('src_kernel_runtime_tasks.cpp.o'))
    compiler[compiler.index('-I') + 1] = '/foreign/include'
    reject('changed_header_search_order', lambda: compile_rules(files, changed), 'header search order')
    changed = deepcopy(metadata)
    changed['sources']['src/kernel/runtime/missing.inc'] = '0' * 64
    reject('missing_header', lambda: kernel_sources(changed), 'kernel source inventory differs')
    reject('nasm_built_with_another_sdk', lambda: nasm_files(package, '0' * 16, header),
           'NASM build receipt mismatch')

    # Only copy the generated inputs to be edited. Other artifacts are read-only.
    names = ['kernel_boot.elf', *('user_' + name + '.bin' for name in BLOBS)]
    names += [name for name in metadata['artifacts'] if name.endswith('.image.elf')]
    for name in names:
        shutil.copyfile(system / name, header / name)
    for name in ('user_blobs.hpp', 'user_images.hpp'):
        shutil.copyfile(system / name, header / name)
    for file, marker in (('user_images.hpp', 'intermediate user program header differs'),
                         ('user_blobs.hpp', 'intermediate user demo header differs')):
        original_data = (system / file).read_bytes()
        (header / file).write_bytes(original_data + b'\n')
        reject('modified_' + file, lambda: module_headers(header, metadata), marker)
        (header / file).write_bytes(original_data)
    embedding = compare_embedding(system, files, scratch) if compare else None
    verify_system_identity(system, identity)
    return {'status': 'passed', 'system': identity, 'inputs': len(files), 'units': len(native['units']),
            'embedded_modules': len(modules), 'embedding_comparison': embedding,
            'native_id': native['native_id'], 'nasm': native['nasm'], 'checks': checks,
            'runner_sha256': sha_file(Path(__file__))}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('system', 'nasm', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--compare-embedding', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        result = check(args.system, args.nasm, Path(directory), args.compare_embedding)
    with args.output.open('xb') as output:
        output.write(canonical(result))
    print('PASS', len(result['checks']), 'kernel input rejection checks')
