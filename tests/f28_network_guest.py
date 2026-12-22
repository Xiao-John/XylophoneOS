#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""One real guest closure for F28 tree quotas, retained pages and link recovery."""
import argparse
import json
import os
from pathlib import Path
import re
import secrets
import socket
import sys
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from boot_smoke import Guest
from build_f28_network_probe import BINARY, INPUTS, empty_output, sha
from f20_ipc_resource_guest import snapshot as ipc_snapshot
from make_work_disk import create_fat32
from process_smoke import command, resources
from task_smoke import pump, send_bytes
from work_disk import transfer
from xos_app import tree_receipt


class EchoPeer:
    def __init__(self):
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.socket.bind(('127.0.0.1', 0)); self.socket.settimeout(.1)
        self.port = self.socket.getsockname()[1]
        self.allowed, self.exchanges = set(), []
        self.error = None
        self.lock, self.stop = threading.Lock(), threading.Event()
        self.worker = threading.Thread(target=self.run, daemon=True)

    def __enter__(self):
        self.worker.start(); return self

    def __exit__(self, *_):
        self.stop.set(); self.worker.join(timeout=1); self.socket.close()

    def allow(self, nonce):
        with self.lock: self.allowed.add(nonce.encode())

    def run(self):
        try:
            while not self.stop.is_set():
                try: data, peer = self.socket.recvfrom(2048)
                except socket.timeout: continue
                with self.lock:
                    if data not in self.allowed:
                        raise ValueError('unexpected UDP challenge: ' + repr(data))
                    if self.socket.sendto(data, peer) != len(data):
                        raise ValueError('short host echo send')
                    self.exchanges.append({'nonce': data.decode(), 'bytes': len(data), 'peer_port': peer[1]})
        except Exception as error:
            self.error = str(error)

    def require(self, nonce):
        with self.lock:
            if self.error or not any(item['nonce'] == nonce for item in self.exchanges):
                raise AssertionError(self.error or 'missing actual host UDP exchange: ' + nonce)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'fixtures', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    system, fixtures = args.system.resolve(strict=True), args.fixtures.resolve(strict=True)
    out = empty_output(args.output)
    os.environ.setdefault('XOS_QMP_TRANSPORT', 'pipe')
    report = {'status': 'not_run', 'checks': [], 'runner_sha256': sha(Path(__file__)),
              'profile': 'native SDK, locked lwIP, QEMU user network, host UDP echo',
              'not_run': ['glibc UDP entrypoints', 'physical NIC', 'long_duration_stress']}
    guest = None
    try:
        manifest = json.loads((system / 'manifest.json').read_bytes())
        receipt = json.loads((fixtures / 'receipt.json').read_bytes())

        def verify_inputs():
            # These test programs are built/bound separately below. Record any
            # drift from the OS build's historical test inputs without changing
            # its manifest, build ID, production sources or artifact receipts.
            detached_tests = {INPUTS[0], INPUTS[1], 'tests/f28_network_guest.py'}
            test_deltas = {}
            for path, digest in manifest['sources'].items():
                current_digest = sha(ROOT / path)
                if current_digest != digest:
                    if path not in detached_tests: raise ValueError('system source changed: ' + path)
                    test_deltas[path] = {'historical_sha256': digest, 'current_sha256': current_digest}
            for path in detached_tests - manifest['sources'].keys():
                test_deltas[path] = {'historical_sha256': None, 'current_sha256': sha(ROOT / path)}
            report['system_test_source_deltas'] = test_deltas
            for path, entry in manifest['artifacts'].items():
                if sha(system / path) != entry['sha256']: raise ValueError('system artifact changed: ' + path)
            if receipt['sources'] != {path: sha(ROOT / path) for path in INPUTS}:
                raise ValueError('fixture source receipt changed')
            if receipt['status'] != 'built_not_run' or receipt['libc_linked']:
                raise ValueError('expected the ordinary native fixture')
            if receipt['sdk_tree_sha256'] != tree_receipt(system / 'sdk')[0]:
                raise ValueError('fixture SDK differs from this system')
            if receipt['artifacts'] != {BINARY: sha(fixtures / BINARY)}:
                raise ValueError('fixture artifact receipt changed')
            for path, digest in receipt['runtime_inputs'].items():
                if sha(system / 'sdk' / path) != digest: raise ValueError('SDK runtime changed: ' + path)
            if sha(Path(__file__)) != report['runner_sha256']:
                raise ValueError('guest runner changed during run')

        verify_inputs()
        if 'net_lwip_inputs.json' not in manifest['artifacts']:
            raise ValueError('requires the actual locked lwIP backend')
        report.update(build_id=manifest['build_id'], image_sha256=sha(system / 'xos-install.iso'),
                      system_manifest_sha256=sha(system / 'manifest.json'),
                      fixture_receipt_sha256=sha(fixtures / 'receipt.json'),
                      sdk_tree_sha256=receipt['sdk_tree_sha256'], artifacts=receipt['artifacts'])

        def passed(case, **values):
            report['checks'].append({'case': case, 'status': 'passed', **values})
            print('PASS ' + case, flush=True)

        def record(label, pid, begin, timeout=30):
            prefix = f'{label} pid={pid} '.encode()
            found = guest.expect_any((prefix, b'F28_NETWORK_FAIL'), start=begin, timeout=timeout)
            if found != prefix: raise AssertionError(bytes(guest.output[begin:]).decode(errors='replace'))
            position = guest.output.find(prefix, begin)
            guest.expect(b'\n', start=position, timeout=10)
            match = re.search(re.escape(prefix) + rb'first=(\d+) second=(\d+)\r?\n', guest.output[position:])
            if not match: raise AssertionError('incomplete native marker: ' + label)
            return tuple(map(int, match.groups()))

        def launch(mode, marker, suffix=''):
            begin = len(guest.output)
            verb = 'spawn-command' if mode == 'tree' else 'spawn-file'
            reply = command(guest, f'{verb} /bin/f28net.elf {mode} {service} {peer.port} {suffix}'.rstrip(),
                            b'[loader] started pid=', timeout=30)
            match = re.search(rb'\[loader\] started pid=(\d+)', reply)
            if not match: raise AssertionError('missing native process identity')
            pid = int(match[1])
            values = record(marker, pid, begin, timeout=40)
            return pid, values, begin

        def wait(pid, kind='exited'):
            reply = command(guest, f'wait {pid}', b'[wait]', timeout=30)
            pattern = fr'\[wait\] pid={pid} kind={kind}(?: |\r?\n)'.encode()
            if not re.search(pattern, reply) or (kind == 'exited' and b'kind=exited code=0' not in reply):
                raise AssertionError('unexpected process completion: ' + repr(reply))

        def service_counts(sessions, connections):
            for _ in range(12):
                reply = command(guest, 'net-info', b'[net-info] sessions=', timeout=15)
                row = re.search(rb'\[net-info\] sessions=(\d+) connections=(\d+) udp_dropped=(\d+)', reply)
                if row and tuple(map(int, row.groups()[:2])) == (sessions, connections):
                    return {'sessions': sessions, 'connections': connections, 'udp_dropped': int(row[3])}
                pump(guest, .1)
            raise AssertionError('unexpected network service usage: ' + repr(reply))

        def reclaim(expected_resources, expected_ipc):
            for _ in range(30):
                actual, ipc = resources(guest), ipc_snapshot(guest)
                if (actual == expected_resources and ipc['pools'] == expected_ipc['pools'] and
                        ipc['details'] == expected_ipc['details']):
                    return {'resources': actual, 'ipc': ipc}
                pump(guest, .1)
            raise AssertionError(f'reclamation mismatch: {actual}, {ipc}; expected {expected_resources}, {expected_ipc}')

        def other_tree_echo():
            nonce = secrets.token_hex(16); peer.allow(nonce)
            reply = command(guest, f'exec-file /bin/f28net.elf echo {service} {peer.port} {nonce}',
                            b'kind=exited code=', timeout=30)
            if b'F28_OTHER_TREE_PASS' not in reply or b'kind=exited code=0' not in reply or b'F28_NETWORK_FAIL' in reply:
                raise AssertionError('independent tree echo failed: ' + repr(reply))
            peer.require(nonce)
            return nonce

        with tempfile.TemporaryDirectory(prefix='f28_network_', dir=out) as temporary, EchoPeer() as peer:
            disk = Path(temporary) / 'work.img'; create_fat32(disk, 512)
            transfer(disk, 'mkdir', '/bin')
            transfer(disk, 'import', '/bin/f28net.elf', fixtures / BINARY)
            report['initial_disk_sha256'] = sha(disk)
            guest = Guest(system / 'xos-install.iso', 'f28_network', iso=True, network=True,
                          work_disk=disk, network_device_id='xosnet0', log_dir=out,
                          network_capture=out / 'network.pcap')
            report['qemu_command'] = guest.command
            guest.expect(b'xos64> ', timeout=60); send_bytes(guest, b'run\r')
            guest.expect_supervisor(trace=True, timeout=60)
            command(guest, 'demo quiet', b'demo tasks'); pump(guest, .2)
            command(guest, 'audio stop', b'audio: service stopped')
            warmup = command(guest, 'net-probe 41', b'NET_USER_DRIVER_PASS', timeout=60)
            if b'[net] close=0' not in warmup: raise AssertionError('NIC warmup reset failed')
            before_service, before_ipc = resources(guest), ipc_snapshot(guest)
            begin = len(guest.output)
            started = command(guest, 'net-start 41', b'[net-start] pid=', timeout=60)
            match = re.search(rb'\[net-start\] pid=(\d+)', started)
            if not match: raise AssertionError('missing network service identity')
            service = int(match[1]); guest.expect(b'[net] ready native_v2=1', start=begin, timeout=60)
            service_counts(1, 0)
            baseline, baseline_ipc = resources(guest), ipc_snapshot(guest)
            report.update(service_pid=service, before_service=before_service, before_service_ipc=before_ipc,
                          baseline=baseline, baseline_ipc=baseline_ipc, echo_port=peer.port)

            page_pid, grants, _ = launch('pages', 'F28_PAGES_SATURATED')
            if not all(grants) or grants[0] == grants[1]: raise AssertionError('retained grants must be distinct')
            full_pages = ipc_snapshot(guest)
            delta = [full_pages['pools'][6] - baseline_ipc['pools'][6],
                     full_pages['pools'][8] - baseline_ipc['pools'][8],
                     full_pages['details'][2] - baseline_ipc['details'][2],
                     full_pages['details'][3] - baseline_ipc['details'][3]]
            if delta != [4, 8, 4, 8]: raise AssertionError('retained page accounting differs: ' + repr(delta))
            page_nonce = other_tree_echo()
            command(guest, f'kill {page_pid}', b'kill: accepted'); wait(page_pid, 'killed')
            page_recovery = reclaim(baseline, baseline_ipc); service_counts(1, 0)
            passed('four_retained_pages_deny_fifth_same_tree_keep_peer_echo_and_reclaim',
                   pid=page_pid, grants=grants, full_ipc=full_pages, other_tree_nonce=page_nonce, after=page_recovery)

            root_pid, saturation, begin = launch('tree', 'F28_TREE_SATURATED')
            domain, connections = saturation
            data = bytes(guest.output[begin:])
            members = re.findall(fr'F28_TREE_MEMBER pid={root_pid} first=(\d+) second=(\d+)\r?\n'.encode(), data)
            denied = re.findall(fr'F28_TREE_DENIED pid={root_pid} first=(\d+) second=(\d+)\r?\n'.encode(), data)
            children = [int(row[0]) for row in members]
            if (not domain or connections != 8 or len(children) != 4 or len(set(children)) != 4 or
                    any(int(row[1]) != domain for row in members) or len(denied) != 1 or
                    int(denied[0][1]) != domain or int(denied[0][0]) in children):
                raise AssertionError('missing authenticated same-root child saturation')
            tree_usage = service_counts(5, 8)
            tree_nonce = other_tree_echo()
            for pid in children: command(guest, f'kill {pid}', b'kill: accepted')
            record('F28_TREE_EXIT_PASS', root_pid, begin); wait(root_pid)
            tree_recovery = reclaim(baseline, baseline_ipc); service_counts(1, 0)
            passed('nested_domains_share_root_four_sessions_eight_connections_peer_echo_and_reclaim',
                   pid=root_pid, domain=domain, members=children, usage=tree_usage,
                   other_tree_nonce=tree_nonce, after=tree_recovery)

            links = []
            for _ in range(2):
                nonce = secrets.token_hex(16)
                recovered_nonce = ('b' if nonce[0] == 'a' else 'a') + nonce[1:]
                peer.allow(nonce); peer.allow(recovered_nonce)
                link_pid, old, begin = launch('link', 'F28_LINK_READY', nonce)
                peer.require(nonce)
                if not all(old): raise AssertionError('missing initial epoch/handle')
                links.append({'pid': link_pid, 'begin': begin, 'old_epoch': old[0], 'old_handle': old[1],
                              'nonce': nonce, 'recovered_nonce': recovered_nonce})
            down = guest.qmp('set_link', {'name': 'xosnet0', 'up': False})
            for link in links:
                retired = record('F28_LINK_RETIRED', link['pid'], link['begin'], timeout=15)
                if retired != (link['old_epoch'], link['old_handle']):
                    raise AssertionError('retired a different epoch or handle')
            up = guest.qmp('set_link', {'name': 'xosnet0', 'up': True})
            for link in links:
                recovered = record('F28_LINK_PASS', link['pid'], link['begin'], timeout=40)
                if recovered[0] != link['old_epoch'] or recovered[1] <= link['old_epoch']:
                    raise AssertionError('link did not recover into a new ready epoch')
                link['new_epoch'] = recovered[1]
                wait(link['pid']); peer.require(link['recovered_nonce'])
                del link['begin']
            link_recovery = reclaim(baseline, baseline_ipc); service_counts(1, 0)
            passed('one_qmp_link_loss_both_roots_retire_reconnect_and_echo_changed_nonces',
                   clients=links, qmp_down=down, qmp_up=up, after=link_recovery)

            stopped = command(guest, 'net-stop', b'kind=exited code=', timeout=60)
            if b'[net] close=0' not in stopped or b'kind=exited code=0' not in stopped:
                raise AssertionError('network service teardown failed')
            final = reclaim(before_service, before_ipc)
            passed('service_stop_restores_exact_pre_service_pages_tasks_completions_and_ipc', after=final)
            if peer.error or b'F28_NETWORK_FAIL' in guest.output:
                raise AssertionError(peer.error or 'native fixture reported a failure')
            report['udp_exchanges'] = list(peer.exchanges)
            verify_inputs(); report['status'] = 'passed'
    except (Exception, SystemExit) as error:
        report['status'] = 'failed' if guest else 'not_run'; report['error'] = str(error)
        raise
    finally:
        if guest:
            (out / 'serial.log').write_bytes(guest.output); guest.close()
        report['evidence_files'] = {path.name: sha(path) for path in out.iterdir()
                                    if path.is_file() and path.name != 'report.json'}
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f'PASS F28 network guest: {len(report["checks"])} checks')


if __name__ == '__main__':
    main()
