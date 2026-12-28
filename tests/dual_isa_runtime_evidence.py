#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Replay the boot decisions and MWH traces published for the combined builds."""
import gzip
import hashlib
import json
from pathlib import Path
import re

from mobius_desktop_snapshot import TREES, require
from mwh_execution_domain_guest import verify_all_views, verify_views, view_modes
from mwh_linux_process_guest import modes, verify_case
from mwh_process_linux_control import check_log

root = Path(__file__).resolve().parents[1] / 'docs/reports/dual_isa_runtime_1228'


def records(group, expected, directory=root):
    stream = group['serial']
    data = gzip.decompress((directory / stream['file']).read_bytes())
    result = {}
    position = 0
    for name, span in sorted(stream['records'].items(), key=lambda row: row[1]['offset']):
        require(span['offset'] == position and span['bytes'] > 0, 'invalid serial boundary ' + name)
        end = position + span['bytes']
        result[name] = data[position:end]
        position = end
    require(len(data) == position and len(result) == expected, 'incomplete serial ' + stream['file'])
    return result


def entered(data, system, arch='x86_64', cpus=1):
    boots = re.findall(rb'\[boot\] event=kernel_enter arch=(\S+) build=([0-9a-f]+)', data)
    require(boots == [(arch.encode(), system['build_id'].encode())], 'wrong kernel')
    require(re.findall(rb'\[smp\] event=runtime online=(\d+) ', data) == [str(cpus).encode()], 'wrong CPU count')


def firmware(index):
    systems, tests = index['systems'], index['boot']
    matrix = records(tests['matrix'], 44)
    bios = records(tests['identical_kernel'], 4)
    for n in (1, 4):
        entered(matrix[f'bios_x86_64_{n}cpu'], systems['x86_64_A'], cpus=n)
        for slot in ('A', 'B'):
            entered(bios[f'bios_{slot}_{n}cpu'], systems['x86_64_' + slot], cpus=n)
    for mode in ('direct', 'grub'):
        for arch in ('aarch64', 'x86_64'):
            prefix = f'{mode}_{arch}_'
            paths = {'default': b'A', 'activated': b'B', 'select_b': b'B', 'fallback': b'AB',
                     'fallback_from_b': b'BA', 'missing_a': b'AB', 'wrong_machine': b'AB'}
            if arch == 'x86_64':
                paths['smp'] = b'A'
            for name, slots in paths.items():
                raw = matrix[prefix + name]
                selected = re.findall(rb'\[bootmgr\] slot=([AB])', raw)
                require(b''.join(selected) == slots, prefix + name)
                require((b'[bootmgr] fallback' in raw) == (len(slots) == 2), 'unexpected fallback')
                if len(slots) == 2:
                    reason = {'missing_a': b'read', 'wrong_machine': b'elf'}.get(name, b'crc')
                    require(re.findall(rb'BOOT_ERROR: uefi_kernel_(\w+)', raw) == [reason], name)
                else:
                    require(b'BOOT_ERROR:' not in raw, name)
                entered(raw, systems[arch + '_' + slots[-1:].decode()], arch, 4 if name == 'smp' else 1)
            stops = {'bad_policy': b'uefi_policy_invalid', 'both_bad': b'uefi_no_bootable_slot'}
            if mode == 'direct':
                stops['escape'] = b'[bootmgr] return=firmware'
            else:
                stops['firmware'] = b'Boot Maintenance Manager'
            for name, marker in stops.items():
                raw = matrix[prefix + name]
                require(marker in raw and b'event=kernel_enter' not in raw, prefix + name)
    native = records(index['aarch64'], 5)
    for name in ('denied', 'absent', 'install', 'execute', 'restart'):
        entered(native[name], systems['aarch64_B' if name == 'denied' else 'aarch64_A'], 'aarch64')
    payload = records(tests['payload'], 13)
    markers = {'bundle_first': b'bundle installed:', 'bundle_repeat': b'bundle already present:',
               'bundle_conflict': b'bundle conflict:', 'bundle_bad_second_digest': b'bundle digest mismatch:',
               'reference_valid': b'boot payload source=file', 'reference_changed': b'boot payload source rejected',
               'recovery_first': b'maintenance: persistent recovery required'}
    for mode in ('direct', 'grub'):
        markers[mode + '_arm'] = b'hello from file'
        for phase in ('install', 'reboot'):
            key = mode + '_pc_' + phase
            markers[key] = ('\nXOS_' + mode.upper() + '_' + phase.upper() + '\n').encode()
    for name, marker in markers.items():
        arch = 'aarch64' if name.endswith('_arm') else 'x86_64'
        entered(payload[name], systems[arch + '_A'], arch)
        require(marker in payload[name], name)


def applications(index, cpus):
    run = index['mwh'][str(cpus)]
    logs = records(run, 5)
    verify_applications(logs, cpus, index['systems']['x86_64_applications'], run, index['same_elf'])


def verify_applications(logs, cpus, system, run, same):
    for kind in ('process', 'domain', 'pair'):
        entered(logs[kind], system, cpus=cpus)
        counts = re.findall(rb'\[resources\] free=(\d+) tasks=(\d+) completions=(\d+)', logs[kind])
        baseline = run['domain_baseline' if kind == 'domain' else 'before_and_after']
        require(len(counts) > 1 and all(list(map(int, row)) == baseline for row in (counts[0], counts[-1])),
                'resources not reclaimed: ' + kind)
    process = re.split(rb'(?m)^xsh> (?=exec-)', logs['process'])[1:]
    require(len(process) == run['v11'] == 30, 'incomplete Linux process run')
    for mode, block in zip(modes, process, strict=True):
        verify_case(mode, block, {})
    # On SMP the shell can migrate between its prompt and command echo.
    domain = re.split(rb'(?m)^xsh> (?:\[sched\] event=migrate pid=\d+ from=\d+ to=\d+\r?\n)*(?=exec-)',
                      logs['domain'])[1:]
    require(len(domain) == run['domain'] == 68, 'incomplete domain run')
    views = []
    for block in domain[:-1]:
        require(b'F11_DOMAIN_PASS' in block and b'F11_FAIL' not in block, 'domain result')
        name = block.splitlines()[0].decode().removeprefix('exec-driver /bin/domain_probe ')
        if name and name.split()[-1] in view_modes:
            views.append(verify_views(block, name))
    require(b'kind=killed' in domain[-1] and b'MWH_WRITE_RETURN_OK' not in domain[-1], 'unbound write')
    require(verify_all_views(views) == list(range(1, 176)), 'view cancellations')
    require(same['ubuntu_files']['bin/process_probe'] == same['probe'], 'process ELF')
    check_log(logs['ubuntu'].decode(), cpus, same['ubuntu_files'])
    lines = logs['xvfb'].decode().splitlines()
    require(lines.count(f'LINUX_CPUS {cpus}') == 1 and 'LINUX_PAIR_PASS' in lines, 'Xvfb control')
    for name, digest in same['x11'].items():
        require(lines.count(f'{digest}  /{name}') == 1, name)
    frames = [f'{digest}  {name}.rgb' for name, digest in same['x11_band_rgb'].items()]
    require(len(frames) == 8 and [row for row in lines if row.endswith('.rgb')] == frames, 'Xvfb bands')


def main():
    manifest = json.loads((root / 'manifest.json').read_bytes())
    actual = {f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in root.iterdir() if f.name != 'manifest.json'}
    require(manifest == {'version': 1, 'files': actual}, 'report manifest')
    index = json.loads((root / 'results.json').read_bytes())
    require(index['trees'] == {k: TREES[k] for k in ('combined_boot', 'combined_mwh')}, 'source trees')
    firmware(index)
    for n in (1, 4):
        applications(index, n)
    print('PASS 61 boot and payload traces, five ARM sessions and two MWH/Xvfb groups')


if __name__ == '__main__':
    main()
