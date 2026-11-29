# SPDX-License-Identifier: Apache-2.0
"""Validate the immutable public-package catalog accepted by Xsh."""
import ipaddress
import json
import re

from xypm_format import load_json, require


def load_catalog(path):
    catalog = load_json(path)
    require(isinstance(catalog, dict) and set(catalog) == {
        'registry_ip', 'blob_ip', 'ca_generation', 'ca_sha256', 'packages',
    }, 'invalid GHCR catalog fields')
    for key in ('registry_ip', 'blob_ip'):
        require(isinstance(catalog[key], str) and
                str(ipaddress.IPv4Address(catalog[key])) == catalog[key], 'invalid GHCR IPv4 pin')
    generation = catalog['ca_generation']
    require(type(generation) is int and 0 < generation < 2**64, 'invalid CA generation')
    digest = r'[0-9a-f]{64}'
    packages = catalog['packages']
    require(isinstance(catalog['ca_sha256'], str) and re.fullmatch(digest, catalog['ca_sha256']),
            'invalid CA digest')
    require(isinstance(packages, dict) and 0 < len(packages) <= 128, 'invalid GHCR package count')
    for name, entry in packages.items():
        require(re.fullmatch(r'[a-z][a-z0-9-]{0,39}', name) and isinstance(entry, dict)
                and set(entry) in ({'repository', 'manifest_sha256', 'xpk_sha256'},
                                   {'repository', 'channel'}), 'invalid package entry')
        require(isinstance(entry['repository'], str) and re.fullmatch(
            r'[a-z0-9]+(?:[._-][a-z0-9]+)*/[a-z0-9]+(?:[._-][a-z0-9]+)*', entry['repository'])
            and len(entry['repository']) <= 255, 'invalid repository name')
        if 'channel' in entry:
            require(entry['channel'] == 'stable-glibc-four-ports-v1', 'unsupported GHCR release channel')
            continue
        require(all(isinstance(entry[k], str) and re.fullmatch(digest, entry[k])
                    for k in ('manifest_sha256', 'xpk_sha256')), 'invalid package digest')
    return catalog


def header(catalog):
    lines = ['#pragma once', 'namespace xypm_ghcr_catalog {',
             'struct entry { const char* name; const char* repository; const char* manifest; const char* xpk; };']
    for key in ('registry_ip', 'blob_ip', 'ca_generation', 'ca_sha256'):
        lines.append(f'inline constexpr char {key}[] = {json.dumps(str(catalog[key]))};')
    lines.append('inline constexpr entry packages[] = {')
    for name, item in sorted(catalog['packages'].items()):
        fields = (name, item['repository'], item.get('channel') or 'sha256:' + item['manifest_sha256'],
                  item.get('xpk_sha256', ''))
        lines.append('    {' + ', '.join(map(json.dumps, fields)) + '},')
    return '\n'.join(lines + ['};', '}', ''])
