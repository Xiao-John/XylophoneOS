#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the production speaker release with a last remote write during retirement."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    source = (ROOT / 'src/kernel/arch/x86_64/tasks.cpp').read_text()
    start = source.index('void release_pc_speaker(process_record* task) {')
    end = source.index('\nvoid revoke_pc_speaker_controller', start)
    fixture = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
using u32 = std::uint32_t;
using u64 = std::uint64_t;
struct process_record {
    u64 pid = 42;
    u32 io_window_first = 0x3f8, io_window_length = 8;
    bool pc_speaker_io = true, pc_speaker_lease_started = true;
    u64 pc_speaker_deadline_ns = 100;
};
u64 pio_speaker_owner = 42, pio_speaker_controller = 7;
bool audible = true, retired = false;
u32 process_cpu_mask(process_record*) { return 2; }
void synchronize_user_io_permissions(u32 mask, u32 first, u32 length, bool speaker) {
    assert(mask == 2 && first == 0x3f8 && length == 8 && !speaker);
    assert(pio_speaker_owner == 42 && pio_speaker_controller == 7);
    // The remote CPU may issue one final permitted OUT before its ACK.
    audible = true;
    retired = true;
}
namespace platform {
void pc_speaker_stop() { assert(retired); audible = false; }
}
'''
    fixture += source[start:end]
    fixture += r'''
int main() {
    process_record task;
    release_pc_speaker(&task);
    assert(retired && !audible && !task.pc_speaker_io);
    assert(!pio_speaker_owner && !pio_speaker_controller);
    assert(!task.pc_speaker_lease_started && !task.pc_speaker_deadline_ns);
    std::puts("PIO_REVOCATION_ORDER_PASS last_remote_write_silenced ownership_retained_until_ack");
}
'''
    with tempfile.TemporaryDirectory(prefix='xos_pio_order_') as temporary:
        path = Path(temporary)
        (path / 'probe.cpp').write_text(fixture)
        subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-O2',
                        '-Wall', '-Wextra', '-Werror', str(path / 'probe.cpp'),
                        '-o', str(path / 'probe')], check=True)
        subprocess.run([str(path / 'probe')], check=True)


if __name__ == '__main__':
    main()
