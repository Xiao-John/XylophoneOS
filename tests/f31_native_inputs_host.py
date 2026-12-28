#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Reject substituted production inputs without booting an expensive native build."""
import argparse
from pathlib import Path
import shutil
import tempfile

from f31_native_rebuild_guest import link_inputs, source_package, source_project
from prepare_glibc_gnu_seed import bind_make
from xypm_format import canonical, load_json, require, sha_file, verify_package
from xypm_sdk_profile import metadata_snapshot


def check(args, work):
    profile, digest = metadata_snapshot(args.kit / 'profile.json')
    source_project(args.xypm_project, args.kit, profile)
    bind_make(args.make_receipt, digest, profile['sdk_binding'])
    checks = []

    def reject(name, operation, diagnostic):
        try:
            operation()
        except ValueError as error:
            require(diagnostic in str(error), 'unexpected rejection for ' + name + ': ' + str(error))
            checks.append({'case': name, 'diagnostic': str(error), 'rejected': True})
            return
        raise AssertionError('accepted changed input: ' + name)

    copy = work / 'project'
    shutil.copytree(args.xypm_project, copy)
    receipt = copy / 'build/build_receipt.json'
    candidate = load_json(receipt)
    main = copy / 'src/main.cpp'
    original = main.read_bytes()
    main.write_bytes(b'#define XYP_TEST_FAULTS 1\n' + original)

    def verify_source():
        source_project(copy, args.kit, profile)

    reject('changed_source', verify_source, 'project inputs changed')
    candidate['inputs']['src/main.cpp'] = sha_file(main)
    receipt.write_bytes(canonical(candidate))
    reject('substituted_source_with_updated_receipt', verify_source, 'xypm source differs from this checkout')
    main.write_bytes(original)
    candidate['inputs']['src/main.cpp'] = sha_file(main)
    header = copy / 'src/xypm_profile.hpp'
    header.write_bytes(header.read_bytes().replace(b'return false;', b'return true;'))
    candidate['inputs']['src/xypm_profile.hpp'] = sha_file(header)
    receipt.write_bytes(canonical(candidate))
    reject('profile_feature_drift_with_updated_receipt', verify_source, 'unexpected xypm profile header')

    make = load_json(args.make_receipt)
    make['sdk_manifest_sha256'] = '0' * 64
    changed = work / 'make.json'
    changed.write_bytes(canonical(make))
    reject('foreign_make_sdk', lambda: bind_make(changed, digest, profile['sdk_binding']),
           'GNU Make receipt mismatch: sdk_manifest_sha256')
    archive, _ = source_package(work, profile)
    reject('wrong_source_xpk_digest', lambda: verify_package(archive, profile, expected_sha256='0' * 64),
           'package SHA-256 mismatch')
    link_map = work / 'wc.map'
    link_map.write_text('LOAD /sysroot/usr/lib/xos_start.o\nLOAD /out/a/wc.o\nLOAD /sysroot/lib/libc.a\n')
    reject('partial_foreign_link_map', lambda: link_inputs(link_map, 'a', 'wc.map', profile),
           'unexpected link inputs')
    return checks


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('kit', 'xypm-project', 'make-receipt', 'output'):
        parser.add_argument('--' + option, required=True, type=Path)
    arguments = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        results = check(arguments, Path(directory))
    with arguments.output.open('xb') as output:
        output.write(canonical({'status': 'passed', 'checks': results}))
    print('PASS', len(results), 'production input rejection checks')
