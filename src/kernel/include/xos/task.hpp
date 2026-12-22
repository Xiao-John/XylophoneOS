// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT content and prior Apache-2.0 grants are retained.
#pragma once
#include <xos/types.hpp>

namespace xos {
struct task_snapshot {
    u32 pid;
    u64 ticks;
    char name[12];
};

bool tasks_init();
[[noreturn]] void tasks_start();
u32 task_count();
task_snapshot task_at(u32 index);
}

namespace xos::arch {
void set_kernel_stack(u64 top);
}
