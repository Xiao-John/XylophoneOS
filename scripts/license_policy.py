# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Strict source license exception and historical baseline checks."""
import json
import re
from pathlib import PurePosixPath

DEFAULT_LICENSE = 'LicenseRef-MITNC-1.0'
SOURCE_SUFFIXES = {'.cpp', '.hpp', '.py', '.asm', '.c', '.h', '.s', '.S', '.sh', '.ld'}
SPDX = re.compile(r'^\s*(?:#|//|;|/\*|\*)\s*SPDX-License-Identifier:\s*(.*?)\s*(?:\*/)?\s*$', re.MULTILINE)


def canonical_path(value, *, prefix=False):
    if not isinstance(value, str) or not value or '\\' in value or any(ord(ch) < 32 or ord(ch) == 127 for ch in value):
        raise ValueError('invalid exception path')
    raw = value[:-1] if prefix and value.endswith('/') else value
    parts = raw.split('/')
    if any(part in ('', '.', '..') for part in parts) or raw.startswith('/'):
        raise ValueError(f'noncanonical path: {value!r}')
    if prefix and (not value.endswith('/') or len(parts) < 3):
        raise ValueError(f'overbroad or non-directory prefix: {value!r}')
    return value


def load_policy(root):
    def unique(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError(f'duplicate JSON key: {key}')
            result[key] = value
        return result
    data = json.loads((root / 'licenses/mitnc_exceptions.json').read_text(), object_pairs_hook=unique)
    if not isinstance(data, dict) or set(data) != {'version', 'exceptions'} or type(data['version']) is not int or data['version'] != 1 or not isinstance(data['exceptions'], list):
        raise ValueError('exceptions: expected version 1 and exceptions array')
    seen = set()
    for entry in data['exceptions']:
        if not isinstance(entry, dict) or set(entry) not in ({'path', 'license', 'reason', 'upstream_notice', 'purpose'}, {'prefix', 'license', 'reason', 'upstream_notice', 'purpose'}):
            raise ValueError('invalid exception fields')
        key = 'path' if 'path' in entry else 'prefix'
        value = canonical_path(entry[key], prefix=key == 'prefix')
        if value.rstrip('/') in seen:
            raise ValueError(f'duplicate exception: {value}')
        seen.add(value.rstrip('/'))
        if any(not isinstance(entry[k], str) or not entry[k].strip() for k in ('license', 'reason', 'upstream_notice', 'purpose')):
            raise ValueError(f'empty exception field: {value}')
        canonical_path(entry['upstream_notice'])
        if not (root / entry['upstream_notice']).resolve().is_relative_to(root.resolve()) or not (root / entry['upstream_notice']).is_file():
            raise ValueError(f'exception notice missing: {entry["upstream_notice"]}')
        target = root / value.rstrip('/')
        if not target.resolve().is_relative_to(root.resolve()):
            raise ValueError(f'exception target escapes repository: {value}')
        if (key == 'prefix' and not target.is_dir()) or (key == 'path' and not target.is_file()):
            raise ValueError(f'exception target missing: {value}')
        if entry['license'] == 'preserve-per-file' and (key != 'path' or not value.endswith('.patch')):
            raise ValueError(f'preserve-per-file requires an exact patch path: {value}')
        if (entry['license'], entry['purpose']) not in {('Apache-2.0', 'preserve_compatible_license'), ('MIT AND Apache-2.0', 'preserve_compatible_license'), ('MIT', 'preserve_compatible_license'), ('LicenseRef-newlib-wcwidth', 'preserve_compatible_license'), ('LicenseRef-newlib-wcwidth', 'preserve_upstream'), ('preserve-per-file', 'preserve_upstream')}:
            raise ValueError(f'unrecognized exception license/purpose: {value}')
    entries = data['exceptions']
    for index, entry in enumerate(entries):
        if 'prefix' not in entry:
            continue
        for other in entries[index + 1:]:
            if other.get('path', other.get('prefix', '')).startswith(entry['prefix']):
                raise ValueError(f'overlapping exceptions: {entry["prefix"]}')
        for other in entries[:index]:
            if other.get('path', other.get('prefix', '')).startswith(entry['prefix']):
                raise ValueError(f'overlapping exceptions: {entry["prefix"]}')
    return entries


def header_expressions(relative, content):
    """Read SPDX declarations from the leading comment block, within 12 lines."""
    suffix = PurePosixPath(relative).suffix
    markers = ('#',) if suffix in ('.py', '.sh') else (';',) if suffix == '.asm' else ('//', '/*')
    if suffix in ('.s', '.S'):
        markers = ('#', '//', '/*')
    if not suffix:
        markers = ('#',)
    found = []
    in_block = False
    for line in content.splitlines()[:12]:
        text = line.strip()
        if not text:
            continue
        if in_block:
            match = SPDX.match(line)
            if match:
                found.append(match.group(1).strip())
            if '*/' in text:
                in_block = False
            continue
        if not text.startswith(markers):
            break
        match = SPDX.match(line)
        if match:
            found.append(match.group(1).strip())
        if text.startswith('/*') and '*/' not in text:
            in_block = True
    return found


def check_source(relative, content, exceptions, component_sources, legacy, changed):
    """Return a failure message, or None. changed is relative to the MIT baseline."""
    canonical_path(relative)
    matches = [e for e in exceptions if relative == e.get('path') or ('prefix' in e and relative.startswith(e['prefix']))]
    if len(matches) > 1:
        return f'overlapping exceptions: {relative}'
    expressions = header_expressions(relative, content)
    if relative in component_sources:
        return None if component_sources[relative] in expressions else f'Component source SPDX mismatch: {relative}'
    if matches:
        expected = matches[0]['license']
        if expected == 'preserve-per-file':
            return None
        return None if expected in expressions else f'Exception source SPDX mismatch: {relative}'
    if relative in legacy and relative not in changed:
        return None
    if relative in legacy and relative in changed and not any('MIT' in re.split(r'\s+(?:AND|OR)\s+', expr.strip('() ')) for expr in expressions):
        return f'Changed legacy source missing MIT identifier: {relative}'
    if not any(DEFAULT_LICENSE in re.split(r'\s+(?:AND|OR)\s+', expr.strip('() ')) for expr in expressions):
        return f'Source missing {DEFAULT_LICENSE} identifier: {relative}'
    return None


def is_source(relative, content):
    return PurePosixPath(relative).suffix in SOURCE_SUFFIXES or content.startswith('#!')
