#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Finite real Virtio sound output, independent clients and reset/reopen."""
import argparse
import array
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import sys
import tempfile
import wave

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from boot_smoke import Guest
from make_work_disk import create_fat32
from process_smoke import command
from task_smoke import pump, send_bytes


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def validate_capture(capture):
    raw = capture.read_bytes()
    if len(raw) < 44 or raw[:4] != b'RIFF' or raw[8:16] != b'WAVEfmt ' or raw[36:40] != b'data':
        raise AssertionError('unexpected QEMU WAV container')
    riff_bytes, = struct.unpack_from('<I', raw, 4)
    fmt_bytes, encoding, channels, rate, byte_rate, frame_bytes, bits = struct.unpack_from('<IHHIIHH', raw, 16)
    data_bytes, = struct.unpack_from('<I', raw, 40)
    payload = raw[44:]
    if ((fmt_bytes, encoding, channels, rate, byte_rate, frame_bytes, bits) !=
            (16, 1, 2, 48000, 192000, 4, 16) or len(payload) % 4 or
            riff_bytes not in (0, len(raw) - 8) or data_bytes not in (0, len(payload))):
        raise AssertionError('unexpected captured PCM format or chunk lengths')
    # QEMU's WAV backend can leave its streaming size fields at zero even on
    # QMP quit. Preserve the original capture and derive a playable container
    # from its verified fixed-format payload; never fabricate sample bytes.
    samples = array.array('h', payload)
    if sys.byteorder != 'little':
        samples.byteswap()
    frames = len(payload) // 4
    peak = max(map(abs, samples), default=0)
    if frames < 240000 or peak < 3900 or not any(value == 0 for value in samples):
        raise AssertionError(f'missing real waveform or silence: frames={frames} peak={peak}')
    finalized = capture.with_name('output-finalized.wav')
    with wave.open(str(finalized), 'wb') as audio:
        audio.setparams((2, 2, 48000, 0, 'NONE', 'not compressed'))
        audio.writeframes(payload)
    return {'frames': frames, 'peak': peak, 'sha256': sha(capture),
            'streaming_chunk_lengths': not riff_bytes or not data_bytes,
            'finalized_sha256': sha(finalized)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    system, output = args.system.resolve(), args.output.resolve()
    if output == ROOT or ROOT in output.parents and ROOT / 'build' not in output.parents:
        parser.error('output must be external or inside build/')
    output.mkdir(parents=True, exist_ok=False)
    manifest = json.loads((system / 'manifest.json').read_bytes())
    # Check every compiled source and build entry point. Harness files may be
    # added after the image build and are independently captured in this report.
    for path, digest in manifest['sources'].items():
        if path.startswith(('src/', 'config/')) or path in ('scripts/build.py', 'scripts/user_build.py'):
            if sha(ROOT / path) != digest:
                raise ValueError('compiled source changed: ' + path)
    image = system / 'xos-install.iso'
    if sha(image) != manifest['artifacts']['xos-install.iso']['sha256']:
        raise ValueError('system image changed')
    os.environ.setdefault('XOS_QMP_TRANSPORT', 'pipe')
    capture = output / 'output.wav'
    report = {'status': 'failed', 'build_id': manifest['build_id'], 'iso_sha256': sha(image),
              'runner_sha256': sha(Path(__file__)), 'checks': [],
              'profile': 'QEMU modern Virtio sound, real finite 48 kHz stereo S16LE WAV output',
              'not_run': ['physical_sound_hardware', 'recording', 'resampling', 'long_duration_stress']}
    guest = None
    with tempfile.TemporaryDirectory(prefix='xos_pcm_guest_') as temporary:
        disk = Path(temporary) / 'work.img'
        create_fat32(disk, 512)
        try:
            guest = Guest(image, 'pcm_service', work_disk=disk, log_dir=output, pcm_capture=capture)
            report['command'] = guest.command
            guest.expect(b'xos64> ', timeout=30)
            start = len(guest.output)
            send_bytes(guest, b'run\r')
            guest.expect_supervisor(start=start, timeout=30)
            command(guest, 'demo quiet', b'demo', timeout=15)
            command(guest, 'pcm-start 57', b'[pcm-start] pid=', timeout=15)
            guest.expect(b'[pcm] ready rate=48000 channels=2 format=s16le sessions=4', timeout=15)
            match = re.search(rb'\[pcm-start\] pid=(\d+)', guest.output)
            if not match:
                raise AssertionError('missing service identity')
            service = int(match[1])
            report['service_pid'] = service
            command(guest, 'pcm-play 300', b'PCM_PROBE_PASS frames=14400', timeout=15)
            report['checks'].append('real_device_consumption_and_client_drain')
            clients = []
            concurrent_start = len(guest.output)
            for _ in range(4):
                data = command(guest, f'spawn pcm_probe {service} 5000', b'[loader] started pid=', timeout=15)
                child = re.search(rb'\[loader\] started pid=(\d+)', data)
                if not child:
                    raise AssertionError('missing client identity')
                clients.append(int(child[1]))
            pump(guest, .1)
            command(guest, 'pcm-info', b'[pcm-info] sessions=4 capacity=4 rate=48000', timeout=15)
            report['checks'].append('four_applications_and_reserved_controller')
            command(guest, f'exec pcm_probe {service} 100', b'PCM_CONNECT_FAIL', timeout=15)
            report['checks'].append('fifth_application_rejected_without_controller_starvation')
            command(guest, f'kill {clients[0]}', b'kill: accepted', timeout=15)
            pump(guest, .1)
            command(guest, 'pcm-info', b'[pcm-info] sessions=3 capacity=4 rate=48000', timeout=15)
            report['checks'].append('independent_client_exit_reclaims_session')
            guest.expect(b'PCM_PROBE_PASS frames=240000', start=concurrent_start, timeout=20)
            pump(guest, 1)
            completed = bytes(guest.output[concurrent_start:]).count(b'PCM_PROBE_PASS frames=240000')
            if completed != 3 or b'PCM_PROBE_FAIL' in guest.output:
                raise AssertionError(f'survivor completion count {completed}')
            command(guest, 'pcm-info', b'[pcm-info] sessions=0 capacity=4 rate=48000', timeout=15)
            report['checks'].append('three_survivors_drain_and_release_independently')
            command(guest, 'pcm-stop', b'[pcm-stop] exited', timeout=15)
            start = len(guest.output)
            command(guest, 'pcm-start 57', b'[pcm-start] pid=', timeout=15)
            guest.expect(b'[pcm] ready', start=start, timeout=15)
            command(guest, 'pcm-play 160', b'PCM_PROBE_PASS frames=7680', timeout=15)
            command(guest, 'pcm-stop', b'[pcm-stop] exited', timeout=15)
            report['checks'].append('confirmed_reset_releases_dma_and_allows_device_reopen')
            # Let the backend flush all sample bytes before reading the file.
            guest.qmp('quit')
            guest.process.wait(timeout=5)
            guest.close(); guest = None
            report['wave'] = validate_capture(capture)
            report['checks'].append('captured_waveform_and_underrun_silence')
            report['status'] = 'passed'
        except BaseException as error:
            report['error'] = str(error)
            raise
        finally:
            if guest is not None:
                guest.close()
            (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PCM_SERVICE_GUEST_PASS ' + ' '.join(report['checks']))


if __name__ == '__main__':
    main()
