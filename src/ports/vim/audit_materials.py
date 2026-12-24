#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Collect bounded source-notice clues and actual ncurses archive members for a Vim build.

This is a screening tool; it does not assign legal conclusions or infer that a
same-basename file was compiled without a compiler dependency record.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shlex
import subprocess


def sha(data):
    return hashlib.sha256(data).hexdigest()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('build', 'ncurses', 'output'):
        p.add_argument('--' + name, type=Path, required=True)
    a = p.parse_args()
    receipt = json.loads((a.build / 'receipt.json').read_bytes())
    library = a.ncurses / 'build/lib/libncursesw.a'
    link_map = (a.build / 'link.map').read_bytes()
    if sha(link_map) != receipt['link_map_sha256'] or sha(library.read_bytes()) != receipt['ncurses_sha256']:
        raise ValueError('link map or archive differs from Vim receipt')
    runtime = a.build / 'runtime'
    notice = re.compile(r'(?i)\b(?:copyright|licen[cs]e|GPL|LGPL|permission is hereby granted)\b')
    inventory = []
    tree = hashlib.sha256()
    for path in sorted(p for p in runtime.rglob('*') if p.is_file()):
        data = path.read_bytes()
        tree.update(path.relative_to(runtime).as_posix().encode() + b'\0' + hashlib.sha256(data).digest())
        matches = [i for i, line in enumerate(data.decode('utf-8', 'replace').splitlines(), 1)
                   if notice.search(line)]
        inventory.append({'path': path.relative_to(runtime).as_posix(), 'sha256': sha(data),
                          'notice_line_numbers': matches})
    if len(inventory) != receipt['runtime_files'] or tree.hexdigest() != receipt['runtime_tree_sha256']:
        raise ValueError('runtime tree differs from receipt')
    source = a.ncurses / 'ncurses-6.5'
    built = a.ncurses / 'build'
    generators = {
        'comp_captab': ['ncurses/tinfo/MKcaptab.sh', 'ncurses/tinfo/MKcaptab.awk', 'include/Caps', 'include/Caps-ncurses'],
        'comp_userdefs': ['ncurses/tinfo/MKuserdefs.sh', 'include/Caps', 'include/Caps-ncurses'],
        'names': ['ncurses/tinfo/MKnames.awk', 'include/Caps', 'include/Caps-ncurses'],
        'fallback': ['ncurses/tinfo/MKfallback.sh', 'misc/terminfo.src'],
    }
    names = sorted(set(re.findall(r'libncursesw\.a\(([^)]+)\)', link_map.decode('utf-8', 'replace'))))
    if not names:
        raise ValueError('link map contains no ncurses members')
    log_lines = (a.ncurses / 'make.log').read_text(errors='replace').splitlines()
    members = []
    for name in names:
        if '/' in name or name in ('.', '..'):
            raise ValueError('invalid archive member name')
        blob = subprocess.check_output(['x86_64-elf-ar', 'p', str(library), name])
        obj = built / 'objects' / name
        if sha(obj.read_bytes()) != sha(blob):
            raise ValueError('archive member differs from build object: ' + name)
        stem = Path(name).stem
        matches = list(source.rglob(stem + '.c')) + list(built.rglob(stem + '.c'))
        if len(matches) != 1:
            raise ValueError('ambiguous source candidate: ' + name)
        path = matches[0]
        generated = path.is_relative_to(built)
        commands = []
        for line_number, line in enumerate(log_lines, 1):
            if '-c ' not in line or '-o ../objects/' + name not in line:
                continue
            fields = shlex.split(line)
            if '-c' in fields and '-o' in fields and fields[fields.index('-o') + 1] == '../objects/' + name:
                compiled = (built / 'ncurses' / fields[fields.index('-c') + 1]).resolve()
                if compiled != path.resolve():
                    raise ValueError('compile command source differs: ' + name)
                commands.append(line_number)
        if len(commands) != 1:
            raise ValueError('missing or ambiguous compile log entry: ' + name)
        item = {'member': name, 'sha256': sha(blob),
                'source_candidate': ('generated/' if generated else 'upstream/') +
                                    path.relative_to(built if generated else source).as_posix(),
                'source_sha256': sha(path.read_bytes()), 'source_mapping': 'unique_basename_and_compile_log',
                'compile_log_line': commands[0]}
        if generated:
            if stem not in generators:
                raise ValueError('unregistered generated member: ' + name)
            item['generators'] = [{'path': q, 'sha256': sha((source / q).read_bytes())} for q in generators[stem]]
        else:
            source_lines = path.read_bytes().decode('utf-8', 'replace').splitlines()
            item['notice_line_numbers'] = [i for i, line in enumerate(source_lines, 1)
                                           if re.search(r'(?i)copyright|permission is hereby granted|license', line)]
            item['standard_permission_phrase_present'] = any('Permission is hereby granted' in line
                                                             for line in source_lines)
        members.append(item)
    output = {'status': 'screening_only', 'runtime_files': inventory, 'ncurses_members': members,
              'link_map_sha256': sha(link_map), 'ncurses_archive_sha256': sha(library.read_bytes()),
              'ncurses_compile_log_sha256': sha((a.ncurses / 'make.log').read_bytes()),
              'caveat': 'Source matching uses build-log commands; individual license obligations remain unreviewed.'}
    with a.output.open('x') as stream:
        json.dump(output, stream, indent=2, ensure_ascii=False)
        stream.write('\n')
    print('Indexed', len(inventory), 'runtime files and', len(members), 'ncurses members')


if __name__ == '__main__':
    main()
