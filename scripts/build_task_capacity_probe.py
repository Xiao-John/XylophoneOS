#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Build the native capacity supervisor against the matching newly built SDK."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
from toolchain import tool, audit, COMMON_FLAGS, X86_FLAGS
from xos_app import tree_receipt
from build_dynamic_terminal_supervisor import native_payload as terminal_native_payload, payload_digest, read_image_layout
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tests'))
from shell_launch_support import bind_system, relative_file
from sdk_receipt import verify_sdk
ROOT = Path(__file__).resolve().parents[1]

def sha(path): return hashlib.sha256(path.read_bytes()).hexdigest()

SCOPE = 'explicit_task_capacity_supervisor_v1'

def bootstrap_layout(path):
    """A bootstrap-only image must not declare the startup-v3 exec contract."""
    layout = read_image_layout(path)
    if '.xos.exec' in layout.pop('section_names'):
        raise ValueError('capacity bootstrap image must not declare a .xos.exec startup marker')
    return layout

def native_payload(sdk):
    result = terminal_native_payload(sdk)
    for name in ('lib/libc.a', 'lib/libm.a'):
        result[name] = sha(relative_file(sdk, name))
    return result

def bind_supervisor(directory, root=ROOT):
    directory = Path(directory).resolve(strict=True)
    receipt = directory / 'receipt.json'; report = json.loads(receipt.read_bytes())
    if report.get('status') != 'built_not_run' or report.get('scope') != SCOPE:
        raise ValueError('completed explicit native capacity supervisor required')
    for name, expected in report['inputs'].items():
        if sha(relative_file(root, name)) != expected: raise ValueError('capacity supervisor input differs: ' + name)
    binary = directory / 'task_capacity.elf'
    if set(report['artifacts']) != {binary.name}: raise ValueError('unexpected capacity artifact inventory')
    if sha(binary) != report['artifacts'][binary.name]: raise ValueError('capacity ELF differs')
    if bootstrap_layout(binary) != report['loaded_image_layout']: raise ValueError('capacity ELF layout differs')
    if payload_digest(report['native_payload']) != report['native_payload_sha256']:
        raise ValueError('capacity native payload digest differs')
    metadata = {'version': 1, 'scope': SCOPE, 'receipt_sha256': sha(receipt), 'elf_sha256': sha(binary),
        'base_system_build_id': report['base_system_build_id'],
        'base_system_manifest_sha256': report['base_system_manifest_sha256'],
        'base_native_sdk_binding': report['base_native_sdk_binding'],
        'native_payload_sha256': report['native_payload_sha256'],
        'native_payload_files': len(report['native_payload']), 'guest_qualification': 'not_run'}
    return binary, metadata, report

def verify_native_payload(report, sdk):
    current = native_payload(Path(sdk))
    if current != report['native_payload']:
        raise ValueError('capacity supervisor/kernel native SDK payload differs')
    return payload_digest(current)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sdk', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    sdk = args.sdk.resolve(strict=True); out = args.output.resolve(); out.relative_to(ROOT / 'build')
    out.mkdir(parents=True, exist_ok=False)
    system = sdk.parent
    base = bind_system(system, ROOT); base_receipt = verify_sdk(sdk, base)
    base_manifest = sha(system / 'manifest.json'); payload = native_payload(sdk)
    inputs = dict(base['sources'])
    for name, expected in inputs.items():
        if sha(relative_file(ROOT, name)) != expected: raise ValueError('base source differs: ' + name)
    inputs[str((system / 'manifest.json').relative_to(ROOT))] = base_manifest
    paths = [ROOT / 'tests/fixtures/task_capacity_probe.cpp', ROOT / 'src/user/arch/x86_64/thread_core.cpp',
             ROOT / 'src/user/include/xos/thread_core.hpp', Path(__file__).resolve()]
    for name in ('thread_abi.hpp', 'resource_capacity.h', 'file_abi.hpp', 'process_abi.hpp'):
        source = ROOT / 'src/shared/include/xos' / name; paths.append(source)
        if sha(source) != sha(sdk / 'include/xos' / name): raise ValueError('SDK/source header differs: ' + name)
    sources = {str(path.relative_to(ROOT)): sha(path) for path in paths}; sdk_tree = tree_receipt(sdk)[0]
    commands = []; objects = []
    with (out / 'build.log').open('w') as log:
        for source in paths[:2]:
            target = out / (source.stem + '.o'); objects.append(target)
            command = [tool('g++'), *COMMON_FLAGS, *X86_FLAGS, '-ftls-model=local-exec',
                       '-I', str(ROOT / 'src/user/include'), '-isystem', str(sdk / 'include'),
                       '-c', str(source), '-o', str(target)]
            commands.append(command); subprocess.run(command, check=True, stdout=log, stderr=subprocess.STDOUT)
        binary = out / 'task_capacity.elf'
        command = [tool('g++'), *X86_FLAGS, '-nostdlib', '-static', '-no-pie',
                   '-Wl,--gc-sections,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096',
                   '-T', str(sdk / 'user.ld'), str(sdk / 'crt0.o'), *map(str, objects),
                   '-Wl,--start-group', str(sdk / 'lib/libxos.a'), str(sdk / 'lib/libxos_loader.a'),
                   '-L', str(sdk / 'lib'), '-lc', '-lm', '-lgcc', '-Wl,--end-group', '-o', str(binary)]
        commands.append(command); subprocess.run(command, check=True, stdout=log, stderr=subprocess.STDOUT)
        subprocess.run([tool('objcopy'), '--strip-debug', str(binary)], check=True, stdout=log, stderr=subprocess.STDOUT)
    if sdk_tree != tree_receipt(sdk)[0] or sources != {str(path.relative_to(ROOT)): sha(path) for path in paths}:
        raise ValueError('source/SDK changed during build')
    inputs.update(sources)
    if bind_system(system, ROOT) != base or verify_sdk(sdk, base) != base_receipt:
        raise ValueError('producer system or SDK changed')
    (out / 'receipt.json').write_text(json.dumps({'status': 'built_not_run', 'scope': SCOPE,
        'inputs': inputs, 'sdk_tree_sha256': sdk_tree, 'base_system_build_id': base['build_id'],
        'base_system_manifest_sha256': base_manifest, 'base_native_sdk_binding': base_receipt,
        'native_payload': payload, 'native_payload_sha256': payload_digest(payload),
        'loaded_image_layout': bootstrap_layout(binary), 'toolchain': audit(),
        'commands': commands, 'artifacts': {binary.name: sha(binary)}, 'guest': 'not_run',
        'profile': 'native bootstrap capacity supervisor with raw CRT and explicit startup-v1 libc initialization; thread-core workers use only raw SDK operations'}, indent=2) + '\n')
    print(binary)
if __name__ == '__main__': main()
