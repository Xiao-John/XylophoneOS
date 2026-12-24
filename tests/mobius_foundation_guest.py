#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""One bounded guest run for shared Mobius, fair capacity and native build coexistence."""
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
from build_mobius_multiwindow_probe import INPUTS
from interactium_guest import write_png
from make_work_disk import create_fat32
from prepare_glibc_gnu_seed import install
from process_smoke import command, resources
from task_smoke import pump, send_bytes
from xos_app import tree_receipt
from xypm_image import Disk


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def native_source():
    # A real, bounded translation unit; no synthetic CPU spinner or host build.
    lines = ['/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */']
    for index in range(384):
        lines.append(f'unsigned f29_native_{index}(unsigned x) {{')
        for step in range(32):
            lines.append(f'  x = (x ^ (x >> {(step % 15) + 1})) * {index * 2 + step * 4 + 3}u + {step}u;')
        lines.append('  return x;\n}')
    return '\n'.join(lines) + '\n'


def main():
    if not __debug__:
        raise SystemExit('guest checks require Python assertions')
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'fixture', 'native-seed', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--pcm', action='store_true', help='exercise the integrated Virtio PCM service')
    args = parser.parse_args()
    system, fixture, seed, out = (getattr(args, key).resolve() for key in
                                  ('system', 'fixture', 'native_seed', 'output'))
    if out == ROOT or (ROOT in out.parents and ROOT / 'build' not in out.parents):
        raise ValueError('output must be outside the source tree or below its build directory')
    out.mkdir(parents=True, exist_ok=False)
    os.environ.setdefault('XOS_QMP_TRANSPORT', 'pipe')
    report = {'status': 'failed', 'checks': [], 'screenshots': [], 'runner_sha256': sha(Path(__file__)),
              'profile': 'shared native SDK clients, production service, published native GCC',
              'not_run': ['hardware GPU/audio', 'long_duration_stress', 'new GNU runtime qualification']}
    guest = None
    try:
        manifest = json.loads((system / 'manifest.json').read_bytes())
        receipt = json.loads((fixture / 'receipt.json').read_bytes())
        seed_receipt = json.loads((seed / 'receipt.json').read_bytes())
        frozen_path = ROOT / 'docs/releases/release_0_0_2_1103.json'
        frozen = json.loads(frozen_path.read_bytes())
        if seed_receipt['source_release']['frozen_receipt_sha256'] != sha(frozen_path):
            raise ValueError('native Seed donor differs from the frozen release')
        seed_manifest_sha = next(item['sha256'] for item in frozen['assets'] if item['name'] == 'release_manifest.json')
        if sha(seed / 'release_manifest.json') != seed_manifest_sha:
            raise ValueError('native Seed published manifest differs')
        published_files = json.loads((seed / 'release_manifest.json').read_bytes())['guest_files']
        files = {}
        for destination, entry in seed_receipt['files'].items():
            path = (seed / entry['path']).resolve(strict=True)
            if (seed not in path.parents or sha(path) != entry['sha256'] or path.stat().st_size != entry['bytes'] or
                    entry['sha256'] != published_files.get(destination)):
                raise ValueError('native Seed input differs: ' + destination)
            files[destination] = path

        def verify_inputs():
            for path, digest in manifest['sources'].items():
                if sha(ROOT / path) != digest: raise ValueError('system source changed: ' + path)
            for path, entry in manifest['artifacts'].items():
                if sha(system / path) != entry['sha256']: raise ValueError('system artifact changed: ' + path)
            if receipt['sources'] != {p: sha(ROOT / p) for p in INPUTS}:
                raise ValueError('fixture source changed')
            if receipt['status'] != 'built_not_run' or receipt['libc_linked']:
                raise ValueError('expected ordinary native SDK fixture')
            if tree_receipt(system / 'sdk')[0] != receipt['sdk_tree_sha256']:
                raise ValueError('fixture SDK changed')
            for path, digest in receipt['artifacts'].items():
                if sha(fixture / path) != digest: raise ValueError('fixture artifact changed')
            for destination, path in files.items():
                if sha(path) != seed_receipt['files'][destination]['sha256']:
                    raise ValueError('native Seed tool changed: ' + destination)

        verify_inputs()
        report.update(system_build_id=manifest['build_id'], iso_sha256=sha(system / 'xos-install.iso'),
                      system_manifest_sha256=sha(system / 'manifest.json'),
                      fixture_receipt_sha256=sha(fixture / 'receipt.json'),
                      sdk_tree_sha256=receipt['sdk_tree_sha256'],
                      native_seed_receipt_sha256=sha(seed / 'receipt.json'),
                      native_seed_published_manifest_sha256=seed_manifest_sha,
                      native_seed=seed_receipt)

        def mark(name, **values):
            report['checks'].append({'case': name, 'status': 'passed', **values})
            print('PASS ' + name, flush=True)

        def snapshot(name):
            pump(guest, .2)
            ppm, png = out / (name + '.ppm'), out / (name + '.png')
            guest.qmp('screendump', {'filename': str(ppm)})
            raw = ppm.read_bytes(); header = b'P6\n800 600\n255\n'
            assert raw.startswith(header) and len(raw) == len(header) + 800 * 600 * 3
            pixels = raw[len(header):]; write_png(png, pixels, 800, 600)
            report['screenshots'].append({'file': png.name, 'sha256': sha(png)})
            return lambda x, y: tuple(pixels[(y * 800 + x) * 3:(y * 800 + x + 1) * 3])

        def event(kind, data):
            guest.qmp('input-send-event', {'events': [{'type': kind, 'data': data}]})
            pump(guest, .025)

        def click(x, y):
            for _ in range(9):
                event('rel', {'axis': 'x', 'value': -100})
                event('rel', {'axis': 'y', 'value': -100})
            for axis, distance in (('x', x), ('y', y)):
                while distance:
                    step = min(distance, 80); distance -= step
                    event('rel', {'axis': axis, 'value': step})
            event('btn', {'button': 'left', 'down': True})
            event('btn', {'button': 'left', 'down': False})

        def key(name, role, marker):
            start = len(guest.output)
            for down in (True, False):
                event('key', {'down': down, 'key': {'type': 'qcode', 'data': name}})
            guest.expect((marker + ' role=' + role).encode(), start=start, timeout=30)
            return bytes(guest.output[start:])

        def spawn(role, service):
            start = len(guest.output)
            prefix = ('MOBIUS_READY role=' + role).encode()
            command(guest, f'interactium-run --background /bin/mobwin.elf {role} {service} shared', prefix, timeout=40)
            ready = guest.output.find(prefix, start)
            guest.expect(b'\n', start=ready, timeout=15)
            data = bytes(guest.output[start:])
            assert ('MOBIUS_SHARED_READY role=' + role + ' bytes=65536').encode() in data
            match = re.search(rb'MOBIUS_READY role=\w+ pid=(\d+) window=(\d+)', data)
            assert match
            return tuple(map(int, match.groups()))

        def observe(expected):
            pattern = (rb'\[mobius-resources\] sampled_at_ns=(\d+) grants=(\d+)/(\d+) '
                       rb'attached=(\d+)/(\d+) sessions=(\d+)/(\d+) windows=(\d+)/(\d+) '
                       rb'drawables=(\d+)/(\d+) pending_inputs=(\d+)/(\d+)')
            keys = ('grants', 'attached', 'sessions', 'windows', 'drawables', 'pending_inputs')
            for _ in range(12):
                data = command(guest, 'interactium-resources', b'[mobius-resources]', timeout=20)
                match = re.search(pattern, data); assert match
                fields = list(map(int, match.groups()[1:]))
                counts = {key: {'used': used, 'capacity': capacity} for key, used, capacity in
                          zip(keys, fields[::2], fields[1::2], strict=True)}
                if all(counts[key]['used'] == used for key, used in expected.items()): return counts
                pump(guest, .1)
            raise AssertionError(f'desktop usage {counts}, expected {expected}')

        def reclaim(expected):
            for _ in range(30):
                actual = resources(guest)
                if actual == expected: return
                pump(guest, .1)
            raise AssertionError(f'resources {actual}, expected {expected}')

        def live(*pids):
            data = command(guest, 'ps', b'pid=', timeout=30)
            rows = {}
            for pid in pids:
                match = re.search(fr'pid={pid} name=[^\n]+ state=([RrNW]) ticks=(\d+)'.encode(), data)
                assert match, f'expected active process {pid}: {data!r}'
                rows[str(pid)] = {'state': match[1].decode(), 'ticks': int(match[2])}
            return rows

        with tempfile.TemporaryDirectory(prefix='xos_f29_foundation_', dir=out) as temporary:
            work = Path(temporary); disk = work / 'work.img'; create_fat32(disk, 512)
            source = out / 'background.c'; source.write_text(native_source())
            staged = dict(files)
            staged.update({'/bin/mobwin.elf': fixture / 'mobius_multiwindow.elf', '/src/f29/background.c': source})
            with Disk(disk, work) as backend:
                install(backend, staged)
                for directory in ('/out', '/out/f29', '/tmp'):
                    if backend.info(directory) is None: backend.command('mkdir', directory)
            report['native_translation_unit_sha256'] = sha(source)
            wav = out / 'pcm.wav'
            guest_options = {'pcm_capture': wav} if args.pcm else {}
            guest = Guest(system / 'xos-install.iso', 'foundation', iso=True, work_disk=disk, log_dir=out,
                          **guest_options)
            report['qemu_command'] = guest.command
            guest.expect(b'xos64> ', timeout=60); send_bytes(guest, b'run\r')
            guest.expect_supervisor(trace=True, timeout=60)
            command(guest, 'demo quiet', b'demo tasks'); command(guest, 'audio stop', b'xsh> ')
            initial = resources(guest); report['initial_resources'] = initial
            started = command(guest, 'interactium-start', b'[interactium-service] ready', timeout=45)
            service = int(re.search(rb'\[interactium-start\] pid=(\d+)', started)[1])
            display = int(re.search(rb'\[display-start\] pid=(\d+)', started)[1])
            baseline = resources(guest)
            lifecycle = command(guest, f'interactium-run /bin/mobwin.elf shared-lifecycle {service}',
                                b'kind=exited code=0', timeout=60)
            assert b'MOBIUS_SHARED_LIFECYCLE_PASS role=shared-lifecycle cycles=24 retained_revoke=1' in lifecycle
            reclaim(baseline)
            mark('real_shared_grants_24_cycles_manage_denied_retained_holder_revoked')

            occupied = command(guest, f'interactium-run --background /bin/mobwin.elf saturate {service} shared',
                               b'MOBIUS_SATURATED role=saturate windows=5', timeout=40)
            borrower = int(re.search(rb'\[loader\] started pid=(\d+)', occupied)[1])
            left, left_window = spawn('left', service); right, right_window = spawn('right', service)
            assert left != right and left_window != right_window
            allocation = observe({'sessions': 3, 'windows': 7, 'drawables': 7})
            pixels = snapshot('shared_windows_with_borrower')
            assert pixels(100, 100) == (40, 96, 192) and pixels(400, 240) == (208, 104, 48)
            command(guest, f'kill {borrower}', b'kill: accepted')
            command(guest, f'wait {borrower}', b'kind=killed')
            observe({'sessions': 2, 'windows': 2, 'drawables': 2})
            mark('single_owner_limit_five_preserves_peer_first_windows_and_independent_reclaim', resources=allocation)

            compile_command = ('spawn-command /usr/bin/x86_64-elf-gcc -B/usr/bin/ -O2 -c '
                               '/src/f29/background.c -o /out/f29/background.o')
            compiling = command(guest, compile_command, b'[loader] started pid=', timeout=45)
            compiler_pid = int(re.search(rb'\[loader\] started pid=(\d+)', compiling)[1])
            pcm_pid = 0; pcm_start = len(guest.output)
            if args.pcm:
                started = command(guest, 'pcm-start 57', b'[pcm-start] pid=', timeout=30)
                pcm_service = int(re.search(rb'\[pcm-start\] pid=(\d+)', started)[1])
                guest.expect(b'[pcm] ready', start=pcm_start, timeout=30)
                playing = command(guest, f'spawn pcm_probe {pcm_service} 5000', b'[loader] started pid=', timeout=30)
                pcm_pid = int(re.search(rb'\[loader\] started pid=(\d+)', playing)[1])
            click(100, 120)
            output = key('a', 'left', 'MOBIUS_DAMAGE')
            assert b'MOBIUS_KEY role=right code=30' not in output
            activity = live(compiler_pid, *([pcm_pid] if args.pcm else []))
            pixels = snapshot('shared_input_during_native_build')
            assert pixels(150, 150) == (32, 192, 112) and pixels(300, 240) == (40, 96, 192)
            mark('shared_damage_and_exclusive_input_while_native_gcc_and_optional_pcm_active', active=activity)
            key('s', 'left', 'MOBIUS_STAGED')
            assert snapshot('shared_staging_private')(150, 150) == (32, 192, 112)
            key('c', 'left', 'MOBIUS_CANCELLED')
            key('s', 'left', 'MOBIUS_STAGED'); key('p', 'left', 'MOBIUS_COMMITTED')
            assert snapshot('shared_commit')(150, 150) == (192, 32, 192)
            mark('shared_frame_private_staging_cancel_commit')
            if args.pcm:
                guest.expect(b'PCM_PROBE_PASS frames=240000', start=pcm_start, timeout=40)
                command(guest, f'wait {pcm_pid}', b'kind=exited code=0', timeout=30)
                command(guest, 'pcm-stop', b'[pcm-stop] exited', timeout=30)
            command(guest, f'wait {compiler_pid}', b'kind=exited code=0', timeout=180)
            mark('native_gcc_translation_unit_completed', command=compile_command)

            click(500, 350); key('s', 'right', 'MOBIUS_STAGED'); key('x', 'right', 'MOBIUS_CRASH')
            command(guest, f'wait {right}', b'kind=faulted', timeout=30)
            observe({'sessions': 1, 'windows': 1, 'drawables': 1})
            pixels = snapshot('shared_owner_fault')
            assert pixels(520, 370) == (39, 51, 66) and pixels(150, 150) == (192, 32, 192)
            click(100, 120); key('a', 'left', 'MOBIUS_DAMAGE')
            right, _ = spawn('right', service)
            click(500, 350); key('q', 'right', 'MOBIUS_CLOSED')
            command(guest, f'wait {right}', b'kind=exited code=0')
            click(100, 120); key('q', 'left', 'MOBIUS_CLOSED')
            command(guest, f'wait {left}', b'kind=exited code=0')
            reclaim(baseline)
            mark('shared_owner_fault_replacement_and_exact_recovery')

            left, _ = spawn('left', service)
            command(guest, f'kill {service}', b'kill: accepted')
            command(guest, f'wait {service}', b'kind=killed')
            guest.expect(b'MOBIUS_SERVICE_LOST role=left', timeout=20)
            command(guest, f'wait {left}', b'kind=exited code=0')
            command(guest, f'kill {display}', b'kill: accepted')
            command(guest, f'wait {display}', b'kind=killed')
            reclaim(initial)
            mark('service_loss_releases_client_mapping_and_all_services_return_resources')
            command(guest, 'sync', b'[files] sync=ok')
            assert b'MOBIUS_FAIL' not in guest.output
            guest.close(); (out / 'serial.log').write_bytes(guest.output); guest = None
            with Disk(disk, work, read_only=True) as backend:
                obj = backend.export('/out/f29/background.o')
                body = obj.read_bytes()
                assert body[:6] == b'\x7fELF\x02\x01' and struct.unpack_from('<H', body, 16)[0] == 1
                saved = out / 'background.o'; saved.write_bytes(body)
                report['native_object'] = {'sha256': sha(saved), 'bytes': len(body), 'elf_type': 'ET_REL'}
            if args.pcm:
                raw = wav.read_bytes()
                assert len(raw) > 44 and raw[:4] == b'RIFF' and raw[8:16] == b'WAVEfmt ' and raw[36:40] == b'data'
                assert struct.unpack_from('<IHHIIHH', raw, 16) == (16, 1, 2, 48000, 192000, 4, 16)
                payload = raw[44:]
                assert len(payload) % 4 == 0
                riff_bytes, = struct.unpack_from('<I', raw, 4)
                data_bytes, = struct.unpack_from('<I', raw, 40)
                assert riff_bytes in (0, len(raw) - 8) and data_bytes in (0, len(payload))
                samples = array.array('h', payload)
                if sys.byteorder != 'little': samples.byteswap()
                peak = max(map(abs, samples), default=0); assert peak > 0
                # Preserve QEMU's raw capture, including streaming size=0;
                # derive only the WAV length fields for a playable artifact.
                finalized = out / 'pcm-finalized.wav'
                with wave.open(str(finalized), 'wb') as audio:
                    audio.setparams((2, 2, 48000, 0, 'NONE', 'not compressed'))
                    audio.writeframes(payload)
                mark('pcm_device_capture_has_nonzero_samples', frames=len(payload) // 4,
                     channels=2, sample_width=2, rate=48000, peak=peak, sha256=sha(wav),
                     finalized_sha256=sha(finalized), streaming_chunk_lengths=not riff_bytes or not data_bytes)
            verify_inputs(); report['final_resources'] = initial; report['status'] = 'passed'
    except BaseException as error:
        report['error'] = str(error)
        raise
    finally:
        if guest:
            guest.close(); (out / 'serial.log').write_bytes(guest.output)
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS F29 foundation guest:', len(report['checks']), 'checks')


if __name__ == '__main__':
    main()
