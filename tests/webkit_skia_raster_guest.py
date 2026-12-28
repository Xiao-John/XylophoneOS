#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Qualify the locked Skia CPU drawing path in the XOS guest."""

import argparse
from hashlib import file_digest
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
port = root / 'src/ports/webkit'
sys.path[:0] = [str(root / 'scripts'), str(port)]
from raster.encoder_inputs import encoder_inputs
from boot_smoke import Guest
from make_work_disk import create_fat32
from process_smoke import command, resources
from task_smoke import send_bytes
from work_disk import transfer


def digest(path):
    with path.open('rb') as stream:
        return file_digest(stream, 'sha256').hexdigest()


def encoder_probes(args, target):
    """Admit a matching pair of WebPMux and Skia encoder probes."""
    if args.webp_target is None and args.sdk_kit is None:
        return ()
    if args.webp_target is None or args.sdk_kit is None:
        raise ValueError('Supply --webp-target and --sdk-kit together')
    mux = encoder_inputs(args.target, target, args.webp_target,
                         args.sdk_kit / 'sdk', args.sdk_kit / 'profile.json')
    fixture = root / 'tests/fixtures/webkit/skia_encoders.cpp'
    if (target['builder_sha256'] != digest(port / 'raster/build_target.py')
            or target['artifacts']['project/skia_encoders.cpp'] != digest(fixture)):
        raise ValueError('Skia encoder recipe or fixture changed')
    return (
        ('/mux.elf', args.webp_target / 'webp_mux.elf', mux['probe_sha256'], b'XOS_WEBP_MUX_PASS'),
        ('/encoders.elf', args.target / 'cmake/skia_encoders_probe', target['artifacts']['cmake/skia_encoders_probe'],
         b'XOS_SKIA_ENCODERS_PASS png=rgba jpeg=444 webp=lossless-icc empty=rejected'),
    )


def check_encoder_output(output, marker, before, after):
    exits = re.findall(rb'\[wait\] pid=\d+ kind=(\w+) code=(-?\d+)', output)
    markers = re.findall(re.escape(marker) + rb'\r?\n', output)
    if len(markers) != 1 or exits != [(b'exited', b'0')] or before != after:
        raise AssertionError(f'Unexpected encoder output, exit or resource use: {output[-2000:]!r}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('target', 'system', 'output'):
        parser.add_argument('--' + name, type=lambda value: Path(value).resolve(), required=True)
    parser.add_argument('--font-target', type=lambda value: Path(value).resolve(),
                        help='also exercise the positioned stream and FAT font with the locked font build')
    parser.add_argument('--webp-target', type=lambda value: Path(value).absolute(),
                        help='also exercise WebPMux and Skia PNG, JPEG and WebP encoding')
    parser.add_argument('--sdk-kit', type=lambda value: Path(value).absolute(),
                        help='verified C/C++ kit for the encoder probes')
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    image = args.system / 'xos-install.iso'
    system_receipt = args.system / 'manifest.json'
    target_receipt = args.target / 'manifest.json'
    system = json.loads(system_receipt.read_bytes())
    target = json.loads(target_receipt.read_bytes())
    if digest(image) != system['artifacts'][image.name]['sha256']:
        raise ValueError('System ISO differs from its build receipt')
    if target['status'] != 'target_skia_raster_linked':
        raise ValueError('The target Skia raster receipt is incomplete')
    for name, expected in target['artifacts'].items():
        artifact = (args.target / name).resolve()
        if not artifact.is_relative_to(args.target) or digest(artifact) != expected:
            raise ValueError(f'Raster artifact differs from its receipt: {name}')

    probes = encoder_probes(args, target)
    filename = 'cmake/skia_raster_probe'
    if args.font_target:
        font_manifest = args.font_target / 'manifest.json'
        font_input = args.font_target / 'sample.ttf'
        font_hash = json.loads(font_manifest.read_bytes())['artifacts']['sample.ttf']
        if (digest(font_manifest) != target['freetype_target_manifest_sha256']
                or digest(font_input) != font_hash):
            raise ValueError('Font input differs from the bound font build')
        stream_filename = 'cmake/skia_file_stream_probe'
        stream_hash = target['artifacts'][stream_filename]
    report = {'status': 'failed', 'build_id': system['build_id'], 'iso_sha256': digest(image),
              'system_manifest_sha256': digest(system_receipt), 'target_manifest_sha256': digest(target_receipt),
              'runner_sha256': digest(Path(__file__))}
    guest = None
    try:
        with tempfile.TemporaryDirectory(prefix='xos_webkit_raster_') as temporary:
            directory = Path(temporary)
            disk = directory / 'work.img'
            readback = directory / 'raster.elf'
            create_fat32(disk, 512)
            transfer(disk, 'import', '/raster.elf', args.target / filename)
            transfer(disk, 'export', '/raster.elf', readback)
            report['guest_probe_sha256'] = digest(readback)
            if report['guest_probe_sha256'] != target['artifacts'][filename]:
                raise ValueError('FAT staging altered the target Skia ELF')
            if args.font_target:
                for guest_path, artifact, expected in (('/stream.elf', args.target / stream_filename, stream_hash),
                                                        ('/dejavu.ttf', font_input, font_hash)):
                    staged = directory / Path(guest_path).name
                    transfer(disk, 'import', guest_path, artifact)
                    transfer(disk, 'export', guest_path, staged)
                    if digest(staged) != expected:
                        raise ValueError(f'FAT stage changed {guest_path}')
                report['file_stream'] = {'probe_sha256': stream_hash, 'font_sha256': font_hash, 'checks': []}
            if probes:
                report['encoding'] = {
                    'formats': target['encoding_formats'],
                    'webp_target_manifest_sha256': target['webp_target_manifest_sha256'],
                    'sdk_manifest_sha256': target['sdk_manifest_sha256'],
                    'sdk_profile_sha256': digest(args.sdk_kit / 'profile.json'),
                    'checks': [],
                }
                for path, local, expected, _ in probes:
                    staged = directory / Path(path).name
                    transfer(disk, 'import', path, local)
                    transfer(disk, 'export', path, staged)
                    if digest(staged) != expected:
                        raise ValueError(f'FAT stage changed {path}')
            guest = Guest(image, 'webkit_skia_raster', work_disk=disk, log_dir=args.output)
            report['qemu_version'] = subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0]
            guest.expect(b'xos64> ', timeout=30)
            send_bytes(guest, b'run\r')
            guest.expect_supervisor(trace=True, timeout=30)
            command(guest, 'demo quiet', b'demo tasks')
            report['resources_before'] = resources(guest)
            output = command(guest, 'exec-file /raster.elf', b'[wait] pid=', timeout=90)
            marker = b'WEBKIT_SKIA_RASTER_PASS 12x10 background=white clipped=blue overlap=red'
            exits = re.findall(rb'\[wait\] pid=\d+ kind=exited code=(\d+)', output)
            report['resources_after'] = resources(guest)
            if output.count(marker) != 1 or exits != [b'0'] or report['resources_before'] != report['resources_after']:
                raise AssertionError(f'Unexpected Skia output, exit or resource use: {output[-2000:]!r}')
            if args.font_target:
                stream_marker = b'XOS_SKIA_FILE_STREAM_PASS full=8192 tail=17 eof=0 offsets=preserved overflow=checked'
                text_marker = b'XOS_SKIA_FAT_FONT_PASS glyphs=59,50,54 ink=275'
                cases = (('/dejavu.ttf', 0, (stream_marker, text_marker)),
                         ('/missing.ttf', 3, (b'XOS_SKIA_FAT_FONT_UNAVAILABLE',)))
                for path, code, markers in cases:
                    output = command(guest, 'exec-file /stream.elf ' + path, b'[wait] pid=', timeout=90)
                    exits = re.findall(rb'\[wait\] pid=\d+ kind=exited code=(\d+)', output)
                    after = resources(guest)
                    if (any(output.count(marker) != 1 for marker in markers)
                            or exits != [str(code).encode()] or after != report['resources_before']):
                        raise AssertionError(f'Unexpected Skia file output, exit or resource use: {output[-2000:]!r}')
                    report['file_stream']['checks'].append({'path': path, 'exit_code': code,
                                                            'markers': [marker.decode() for marker in markers],
                                                            'resources_after': after})
            for path, _, expected, marker in probes:
                output = command(guest, 'exec-file ' + path, b'[wait] pid=', timeout=90)
                after = resources(guest)
                check_encoder_output(output, marker, report['resources_before'], after)
                report['encoding']['checks'].append({'path': path, 'probe_sha256': expected, 'exit_code': 0,
                                                     'marker': marker.decode(), 'resources_after': after})
            report['status'] = 'passed_subset'
            report['sample'] = {'width': 12, 'height': 10, 'background': 'white', 'clipped': 'blue', 'overlap': 'red'}
    finally:
        if guest:
            guest.close()
            (args.output / 'guest.serial.log').write_bytes(guest.output)
        (args.output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(report['status'])


if __name__ == '__main__':
    main()
