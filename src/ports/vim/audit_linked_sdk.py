#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Index SDK archive members actually pulled into a receipt-bound Vim link."""
import argparse
from collections import defaultdict
import hashlib
import json
from pathlib import Path
import re
import shlex
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('build', 'sdk', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    receipt = json.loads((args.build / 'receipt.json').read_bytes())
    link_map = (args.build / 'link.map').read_bytes()
    if sha(link_map) != receipt['link_map_sha256']:
        raise ValueError('link map differs from Vim receipt')
    manifest_bytes = (args.sdk / 'manifest.json').read_bytes()
    if sha(manifest_bytes) != receipt['sdk_manifest_sha256']:
        raise ValueError('SDK manifest differs from Vim receipt')
    sdk_manifest = json.loads(manifest_bytes)
    ar = shutil.which('x86_64-elf-ar')
    if not ar or sha(Path(ar).read_bytes()) != sdk_manifest['tools']['x86_64-elf-ar']['sha256']:
        raise ValueError('archive tool differs from SDK manifest')
    readelf = shutil.which('x86_64-elf-readelf')
    if not readelf or sha(Path(readelf).read_bytes()) != sdk_manifest['tools']['x86_64-elf-readelf']['sha256']:
        raise ValueError('ELF inspection tool differs from SDK manifest')
    header = link_map.decode('utf-8', 'strict').split('Discarded input sections', 1)[0]
    refs = {}
    for archive, member in re.findall(r'([^\s()]+\.a)\(([^()]+)\)', header):
        name = Path(archive).name
        if name in ('libc.a', 'libm.a', 'libgcc.a', 'libxos_terminal.a'):
            if Path(archive).resolve() != (args.sdk / 'sysroot/usr/lib' / name).resolve():
                raise ValueError('linked SDK archive path differs: ' + name)
            if '/' in member or member in ('.', '..'):
                raise ValueError('invalid archive member')
            refs.setdefault(name, set()).add(member)
    if set(refs) != {'libc.a', 'libm.a', 'libgcc.a', 'libxos_terminal.a'}:
        raise ValueError('unexpected SDK archive references')
    result = {}
    for name, members in sorted(refs.items()):
        archive = args.sdk / 'sysroot/usr/lib' / name
        archive_sha = sha(archive.read_bytes())
        if sdk_manifest['artifacts'].get('usr/lib/' + name) != archive_sha:
            raise ValueError('SDK archive differs from manifest: ' + name)
        listed = subprocess.check_output([ar, 't', str(archive)], text=True).splitlines()
        if len(listed) != len(set(listed)) or not members.issubset(listed):
            raise ValueError('archive members missing or ambiguous: ' + name)
        result[name] = {'sha256': archive_sha, 'members': [
            {'name': member, 'sha256': sha(subprocess.check_output([ar, 'p', str(archive), member]))}
            for member in sorted(members)]}
    objects = defaultdict(list)
    object_root = args.sdk / 'configure'
    build_log = (args.sdk / 'make-lib.log').read_bytes()
    log_lines = build_log.decode('utf-8', 'replace').splitlines()
    required = {member['name'] for name in ('libc.a', 'libm.a') for member in result[name]['members']}
    for obj in object_root.rglob('*.o'):
        if obj.name in required:
            objects[(obj.name, sha(obj.read_bytes()))].append(obj.relative_to(object_root).as_posix())
    for name in ('libc.a', 'libm.a'):
        for member in result[name]['members']:
            matches = objects[(member['name'], member['sha256'])]
            if len(matches) != 1:
                raise ValueError('glibc build object match missing or ambiguous: ' + member['name'])
            member['build_object'] = matches[0]
            obj = object_root / matches[0]
            debug = subprocess.run([readelf, '--debug-dump=info', '--dwarf-depth=1', str(obj)],
                                   check=True, capture_output=True, text=True)
            names = re.findall(r'DW_AT_name\s*:\s*(?:\([^\n]*?\):\s*)?([^\n]+)', debug.stdout)
            dirs = re.findall(r'DW_AT_comp_dir\s*:\s*(?:\([^\n]*?\):\s*)?([^\n]+)', debug.stdout)
            unit = {'status': 'unresolved'}
            if len(names) == 1 and len(dirs) == 1:
                path = (Path(dirs[0].strip()) / names[0].strip()).resolve()
                for category, root in (('glibc_source', args.sdk / 'glibc-2.44'),
                                       ('generated', object_root)):
                    if path.is_relative_to(root.resolve()) and path.is_file():
                        unit = {'status': 'debug_info_clue', 'category': category,
                                'path': path.relative_to(root.resolve()).as_posix(),
                                'sha256': sha(path.read_bytes())}
                        break
            if unit['status'] == 'unresolved':
                dep_path = Path(str(obj) + '.d')
                if dep_path.is_file():
                    fields = dep_path.read_text().replace('\\\n', ' ').split(':', 1)
                    first = fields[1].split()[0] if len(fields) == 2 and fields[1].split() else ''
                    source = (args.sdk / 'glibc-2.44' / obj.parent.relative_to(object_root) / first).resolve()
                    lines = []
                    for number, line in enumerate(log_lines, 1):
                        if str(obj.resolve()) not in line or ' -c ' not in line:
                            continue
                        try:
                            command = shlex.split(line)
                            if command[command.index('-o') + 1] == str(obj.resolve()) and command[command.index('-c') - 1] == first:
                                lines.append(number)
                        except (ValueError, IndexError):
                            continue
                    source_root = (args.sdk / 'glibc-2.44').resolve()
                    if first and source.is_relative_to(source_root) and source.is_file() and len(lines) == 1:
                        unit = {'status': 'dependency_and_compile_log_clue', 'category': 'glibc_source',
                                'path': source.relative_to(source_root).as_posix(),
                                'sha256': sha(source.read_bytes()), 'compile_log_line': lines[0],
                                'dependency_sha256': sha(dep_path.read_bytes())}
            if unit.get('category') == 'generated':
                source_root = args.sdk / 'glibc-2.44'
                if unit['path'] == 'intl/plural.c':
                    source = source_root / 'intl/plural.y'
                    command_lines = [i for i, line in enumerate(log_lines, 1)
                                     if line.startswith('bison ') and str((object_root / unit['path']).resolve()) in line
                                     and ' plural.y' in line]
                    if len(command_lines) != 1:
                        raise ValueError('missing or ambiguous Bison generation command')
                    unit['generation'] = {'input': 'intl/plural.y', 'input_sha256': sha(source.read_bytes()),
                                          'build_log_line': command_lines[0],
                                          'notice': 'generated source includes Bison skeleton license and exception'}
                elif unit['path'].startswith('math/w_'):
                    stem = Path(unit['path']).stem
                    source = source_root / 'math' / (stem + '_template.c')
                    dep = Path(str(obj) + '.dt')
                    if not source.is_file() or not dep.is_file() or source.name not in dep.read_text():
                        raise ValueError('missing math wrapper template dependency')
                    unit['generation'] = {'template': 'math/' + source.name,
                                          'template_sha256': sha(source.read_bytes()),
                                          'dependency_sha256': sha(dep.read_bytes())}
            member['compilation_unit'] = unit
    support_bytes = (args.sdk / 'terminal_support/manifest.json').read_bytes()
    support = json.loads(support_bytes)
    if support['artifacts'].get('usr/lib/libxos_terminal.a') != result['libxos_terminal.a']['sha256']:
        raise ValueError('terminal support receipt archive differs')
    for member in result['libxos_terminal.a']['members']:
        index = member['name'].split('_', 1)[0]
        steps = [step for step in support['steps'] if step['name'] == 'compile-' + index]
        if len(steps) != 1 or steps[0]['exit_code'] != 0:
            raise ValueError('missing terminal compile receipt')
        command = steps[0]['command']
        source = Path(command[command.index('-c') + 1]).resolve().relative_to(ROOT).as_posix()
        output = Path(command[command.index('-o') + 1])
        if output.name != member['name'] or sha(output.read_bytes()) != member['sha256']:
            raise ValueError('terminal build object differs from archive member')
        installed = 'usr/share/xos/terminal-support/' + source
        source_hash = support['inputs'].get(source)
        if (not source_hash or support['artifacts'].get(installed) != source_hash or
                sdk_manifest['artifacts'].get(installed) != source_hash or
                sha((args.sdk / 'sysroot' / installed).read_bytes()) != source_hash):
            raise ValueError('terminal source differs from build and SDK receipts')
        member.update(source=source, source_sha256=source_hash, mapping='compile_receipt_and_object_match')
    output = {'status': 'member_inventory_only', 'link_map_sha256': sha(link_map),
              'sdk_manifest_sha256': receipt['sdk_manifest_sha256'],
              'glibc_build_log_sha256': sha(build_log),
              'terminal_support_manifest_sha256': sha(support_bytes),
              'archive_tool_sha256': sha(Path(ar).read_bytes()),
              'readelf_sha256': sha(Path(readelf).read_bytes()),
              'audit_recipe_sha256': sha(Path(__file__).read_bytes()),
              'archives': result,
              'caveat': 'Archive member bytes are indexed; source mapping and distribution obligations are not established.'}
    with args.output.open('x') as out:
        json.dump(output, out, indent=2)
        out.write('\n')
    print('Indexed', sum(len(a['members']) for a in result.values()), 'SDK archive members')


if __name__ == '__main__':
    main()
