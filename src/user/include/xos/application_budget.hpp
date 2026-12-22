// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/sdk.hpp>
#include <xos/resource_capacity.h>

namespace xos::application_budget {
// Trusted launcher policy, not a kernel default or new authority. These are
// aggregate ceilings; ordinary per-process and physical limits still apply.
inline constexpr process_budget_vector limits{
    XOS_PROCESS_CAPACITY < 16 ? XOS_PROCESS_CAPACITY : 16,
    u64{process_max_pages} * 4,
    XOS_SYSTEM_THREAD_CAPACITY < 128 ? XOS_SYSTEM_THREAD_CAPACITY : 128,
    32, 2, process_max_pipes < 16 ? process_max_pipes : 16,
};

// Keep this composition object alive until the synchronous spawn returns.
// A fresh domain is installed while the owned child is still building, before
// terminal/desktop preparation and first runnable. Fork/spawn/exec inheritance
// then preserves this root even when a descendant installs a narrower domain.
struct launch {
    i64 (*prior_prepare)(u64, void*) = nullptr;
    void* prior_context = nullptr;

    static i64 prepare(u64 child, void* context) {
        if (!child || !context) return process_error_invalid;
        auto& self = *static_cast<launch*>(context);
        const i64 result = sdk::set_process_budget(child, limits);
        if (result) return result; // No unbudgeted fallback; loader aborts child.
        return self.prior_prepare ? self.prior_prepare(child, self.prior_context) : 0;
    }
    void install(sdk::spawn_options& options) {
        prior_prepare = options.prepare_child; prior_context = options.prepare_context;
        options.prepare_child = prepare; options.prepare_context = this;
    }
};
}
