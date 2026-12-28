#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Export the next F31 compile checkpoint from a verified guest and host replay."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory

from f31_compile_trace import replay, verify
from f31_kernel_rebuild_guest import ASSEMBLY, load_report, stages
from shell_launch_support import bind_system
from toolchain import tool
from xypm_format import canonical, require, sha_file


def bootstrap_objects(system, binding, host, work):
    names = {'entry.o': 'kernel_entry.o', 'interrupts.o': 'kernel_interrupts.o',
             'ap_trampoline.o': 'ap_trampoline.o'}
    require(set(names) == set(ASSEMBLY), 'unexpected assembly object set')
    for index, unit in enumerate(binding['units']):
        names[f'unit_{index:02d}.o'] = unit.removeprefix('/').replace('/', '_') + '.o'
    old = binding['system']['build_id'].encode()
    new = binding['native_id'].encode()
    require(len(old) == len(new) == 16 and old != new, 'invalid build identities')
    results = {}
    for name, item in host.items():
        guest, recipe = item['guest'], item['host_recipe']
        obj = system / names[name]
        stripped = work / name
        subprocess.run([tool('objcopy'), '--strip-debug', obj, stripped], check=True)
        data = stripped.read_bytes()
        offsets = [match.start() for match in re.finditer(old, data)]
        replacement = hashlib.sha256(data.replace(old, new)).hexdigest()
        require(replacement == guest['stripped_sha256'] == recipe['stripped_sha256']
                and len(data) == guest['stripped_bytes'] == recipe['stripped_bytes'],
                'different object after build ID replacement: ' + name)
        bootstrap = {'bytes': obj.stat().st_size, 'sha256': sha_file(obj),
                     'stripped_bytes': len(data), 'stripped_sha256': sha_file(stripped)}
        results[name] = {**item, 'bootstrap_name': names[name], 'bootstrap': bootstrap,
                         'recipe_matches_guest': True, 'bootstrap_matches_guest': not offsets,
                         'bootstrap_id_offsets': offsets, 'bootstrap_with_native_id_sha256': replacement}
    return results


def export(args):
    checkpoint = args.base / 'checkpoint.json'
    original = json.loads((checkpoint if checkpoint.exists() else args.base / 'report.json').read_bytes())
    prior = verify(args.base, args.progress)
    previous = original['disk_sha256']
    history = list(original['stages'])
    for folder in args.progress:
        delta = json.loads((folder / 'progress.json').read_bytes())
        history.append(delta['stage'])
        previous = delta['disk_sha256']
    for item in history:
        for case in item['cases']:
            case['command'] = case['command'].replace('${XOS_GUEST_ROOT}', '')
    guest = load_report(args.kernel / 'report.json')
    host = load_report(args.host)
    binding = guest['binding']
    require(binding == original['binding'] and guest['status'] == 'verified_checkpoint'
            and host['status'] == 'passed' and host['system'] == binding['system']
            and host['native_id'] == binding['native_id']
            and host['runner_sha256'] == sha_file(Path(__file__).with_name('f31_checkpoint_host.py')),
            'different host or source')
    require(host['host_recipe']['comparison']['equal_with_native_id']
            and host['host_recipe']['changed_text_detected']
            and host['host_recipe']['objects'] == len(binding['objects']),
            'incomplete host recipe replay')
    count = len(guest['stages'])
    stage = guest['stages'][-1]
    name = stage['name']
    plan = list(stages(binding['units']))
    require(count == len(history) + 1 and guest['stages'][:-1] == history
            and name.startswith('compile_') and name == host['checkpoint'] == plan[count - 1][0],
            'expected the next compile checkpoint')
    disk = args.kernel / f'generation_{count}.img'
    require(sha_file(disk) == host['disk_sha256'] == guest['disk_sha256'], 'disk changed')
    identity = binding['system']
    manifest = bind_system(args.system, args.source.resolve(strict=True))
    require(sha_file(args.system / 'manifest.json') == identity['system_manifest_sha256']
            and manifest['build_id'] == identity['build_id']
            and manifest['source_sha256'] == identity['source_sha256']
            and manifest['artifacts']['xos-install.iso']['sha256'] == identity['iso_sha256']
            and manifest['artifacts']['sdk/manifest.json']['sha256'] == identity['sdk_manifest_sha256'],
            'system binding mismatch')
    raw = (args.kernel / (name + '_serial.log')).read_bytes()
    targets = replay(guest, stage, raw)
    require(set(host['objects']) == {*prior, *targets, *ASSEMBLY}, 'missing host object')
    for key, value in host['objects'].items():
        require(all(value['guest'][k] == v for k, v in guest['products'][key].items()),
                'different guest object: ' + key)
    with TemporaryDirectory(dir=args.host.parent) as scratch:
        objects = bootstrap_objects(args.system, binding, host['objects'], Path(scratch))
    trace = name + '_serial.txt'
    lines = '\n'.join(line.rstrip() for line in raw.decode('utf-8').splitlines()) + '\n'
    for case in stage['cases']:
        case['command'] = case['command'].replace('/native/', '${XOS_GUEST_ROOT}/native/')
    result = {'stage': stage, 'previous_disk': previous, 'disk_sha256': guest['disk_sha256'],
              'objects': objects, 'host_runner': host['runner_sha256'],
              'resume_rejections': host['resume_rejections'],
              'serial': {trace: {'raw_serial_sha256': hashlib.sha256(raw).hexdigest(),
                                 'debug_prefix_replacements': {}}}}
    args.output.mkdir(parents=True, exist_ok=False)
    files = {trace: lines.encode(), 'progress.json': canonical(result)}
    for key, data in files.items():
        (args.output / key).write_bytes(data)
    verify(args.base, [*args.progress, args.output])
    meta = {key: sha_file(args.output / key) for key in files}
    (args.output / 'manifest.json').write_bytes(canonical({'version': 1, 'files': meta}))
    print('PASS', name, len(objects), 'matching objects after build ID substitution')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('base', 'source', 'system', 'kernel', 'host', 'output'):
        parser.add_argument('--' + option, type=Path, required=True)
    parser.add_argument('--progress', type=Path, action='append', default=[])
    export(parser.parse_args())
