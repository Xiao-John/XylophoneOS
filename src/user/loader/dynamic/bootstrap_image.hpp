// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "startup.hpp"

namespace xos::dynamic {
// The producer and runtime use the same static ELF inspector and reserved
// ranges. File length is bounded by the authenticated generation, rather than
// by the retired whole-image buffer size. Segment/page/TLS budgets still apply.
inline error inspect_bootstrap(elf::read_exact_fn read, void* context, u64 bytes,
                               elf::load_plan& output) {
    if (!bytes || bytes > generation_file_limit) return error::budget;
    const auto parsed = elf::inspect_reader(read, context, bytes, elf::machine_x86_64, output);
    if (parsed != elf::error::none)
        return parsed == elf::error::io ? error::io : error::header;
    for (u32 i = 0; i < output.count; ++i) {
        const auto& load = output.segments[i];
        const u64 first = load.address & ~u64{4095};
        const u64 end = (load.address + load.memory_bytes + 4095) & ~u64{4095};
        if ((first < thread_arena_end && thread_arena_begin < end) ||
            (first < capsule_end && XOS_DYNAMIC_STARTUP_ADDRESS < end)) return error::bounds;
    }
    return error::none;
}
}
