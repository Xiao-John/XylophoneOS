#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Verify pinned PinyinIME inputs and exercise the production context in offscreen Qt."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
PORT = ROOT / 'src/ports/qt6/input_method'
SOURCE = ROOT / 'tests/fixtures/mobius_input'
sys.path.insert(0, str(PORT))
from prepare_inputs import stage_inputs, verify_inputs, repertoire


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def sources():
    files = [Path(__file__), SOURCE / 'input_host.cpp', SOURCE / 'CMakeLists.txt']
    files += [p for p in PORT.rglob('*') if p.is_file() and '__pycache__' not in p.parts]
    return {str(p.relative_to(ROOT)): digest(p) for p in sorted(files)}


def negatives(prepared, out):
    results = []
    with TemporaryDirectory(dir=out) as temp:
        work = Path(temp) / 'work'
        destination = Path(temp) / 'staged'

        def reject(label, change):
            shutil.copytree(prepared, work)
            change(work)
            try:
                stage_inputs(work, destination)
            except ValueError:
                if destination.exists():
                    raise AssertionError('published ' + label)
                results.append(label)
            else:
                raise AssertionError('accepted ' + label)
            shutil.rmtree(work)

        def changed(path):
            with path.open('ab') as output:
                output.write(b'\0')

        def link(path):
            path.unlink()
            path.symlink_to(prepared / path.relative_to(work))

        def rewritten(root):
            manifest = root / 'manifest.json'
            doc = json.loads(manifest.read_bytes())
            changed(root / 'data/dict_pinyin.dat')
            doc['files']['data/dict_pinyin.dat'] = digest(root / 'data/dict_pinyin.dat')
            manifest.write_bytes((json.dumps(doc, indent=2, sort_keys=True) + '\n').encode())

        reject('changed dictionary', lambda root: changed(root / 'data/dict_pinyin.dat'))
        reject('changed font', lambda root: changed(root / 'data/mobius_hans.ttf'))
        reject('changed decoder', lambda root: changed(root / 'share/matrixsearch.cpp'))
        reject('changed header', lambda root: changed(root / 'include/matrixsearch.h'))
        reject('changed notice', lambda root: changed(root / 'licenses/pinyinime_notice.txt'))
        reject('missing notice', lambda root: (root / 'licenses/noto_sans_sc_ofl.txt').unlink())
        reject('extra file', lambda root: changed(root / 'userdict.dat'))
        reject('linked font', lambda root: link(root / 'data/mobius_hans.ttf'))
        reject('linked manifest', lambda root: link(root / 'manifest.json'))
        reject('rewritten inventory with changed dictionary', rewritten)
        shutil.copytree(prepared, work)
        try:
            stage_inputs(work, work / 'child')
        except ValueError:
            if (work / 'child').exists():
                raise AssertionError('created nested staging directory')
            results.append('staging nested in input')
        else:
            raise AssertionError('accepted nested staging directory')
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument('--pinyin-inputs', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    prepared = args.pinyin_inputs.absolute()
    out = args.output.resolve()
    if out.is_relative_to(prepared.resolve()):
        parser.error('choose an output outside the input tree')
    out.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'sources': sources(), 'sanitize': args.sanitize,
              'scope': 'host Qt Widgets, production input context and Qt resource files'}
    try:
        staged = out / 'pinyin_inputs'
        bindings = stage_inputs(prepared, staged)
        report['prepared_manifest_sha256'] = digest(staged / 'manifest.json')
        report['bindings'] = len(bindings)
        if len(set(bindings)) != len(bindings):
            raise AssertionError('duplicate input bindings')
        report['rejected_inputs'] = negatives(prepared, out)
        dictionary = staged / 'data/dict_pinyin.dat'
        codes = repertoire(dictionary.read_bytes())
        gb2312 = {ord(c) for value in range(0xa1a1, 0xf7ff)
                  for c in value.to_bytes(2, 'big').decode('gb2312', errors='ignore') if ord(c) > 127}
        if len(gb2312) != 7445 or not gb2312 <= codes:
            raise AssertionError('incomplete GB 2312 repertoire')
        report['gb2312_double_byte'] = len(gb2312)
        (out / 'repertoire.txt').write_bytes(''.join(map(chr, sorted(codes))).encode())
        report['coverage'] = len(codes)
        report['dictionary_sha256'] = digest(dictionary)
        report['typeface_sha256'] = digest(staged / 'data/mobius_hans.ttf')
        build = out / 'build'
        subprocess.run(['cmake', '-S', SOURCE, '-B', build, '-G', 'Ninja',
                        '-DINPUT_SANITIZE=' + ('ON' if args.sanitize else 'OFF'),
                        '-DXOS_PINYIN_INPUTS=' + str(staged)], check=True)
        subprocess.run(['cmake', '--build', build, '--parallel', '1'], check=True)
        with TemporaryDirectory(dir=out) as home:
            env = {**os.environ, 'HOME': home, 'QT_QPA_PLATFORM': 'offscreen',
                   'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1', 'UBSAN_OPTIONS': 'halt_on_error=1'}
            run = subprocess.run([build / 'input_host'], cwd=out, env=env, timeout=180, text=True,
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            (out / 'host.log').write_text(run.stdout)
            print(run.stdout, end='')
            run.check_returncode()
        lines = run.stdout.splitlines()
        report['qt'] = next(s[8:] for s in lines if s.startswith('HOST Qt '))
        report['checks'] = [s[5:] for s in lines if s.startswith('PASS ')]
        if (len(set(report['checks'])) != 47 or len(report['checks']) != 47
                or report['checks'][-1] != 'Mobius PinyinIME host'):
            raise AssertionError('incomplete Qt host checks')
        report['preedit_png_sha256'] = digest(out / 'preedit.png')
        for directory in (prepared, staged):
            verify_inputs(directory)
        if report['sources'] != sources():
            raise AssertionError('source changed during host verification')
        report['status'] = 'passed'
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2, sort_keys=True) + '\n')


if __name__ == '__main__':
    main()
