// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/format.hpp>
#include "../../arch/aarch64/bootstrap.hpp"

namespace xos::platform {
[[noreturn]] void continue_boot(const boot_info& info, const memory_region*) {
    if (!arch::bootstrap_verified(info)) {
        format::text("[boot] result=failed reason=arm_bootstrap\r\n");
        arch::halt();
    }
    format::text("[arm] el=1 mmu=on wx=verified regions=");
    format::decimal(info.region_count);
    format::text("\r\n[boot] result=ready stage=A0\r\n");
    arch::halt();
}
}
