// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT content and prior Apache-2.0 grants are retained.
#include <xos/boot_info.hpp>
#include <xos/format.hpp>
#include <xos/platform.hpp>
#include "build_info.hpp"

#if XOS_CAPACITY_PROBE
extern "C" const xos::u8 capacity_probe_begin[];
extern "C" const xos::u8 capacity_probe_end[];
#endif

namespace {
volatile xos::u64 bss_probe[512];
volatile xos::u64 data_probe = 0x584f535f44415441;
}

extern "C" [[noreturn]] void kernel_main(const xos::boot_info* info,
                                         const xos::memory_region* regions) {
    xos::platform::debug_init(info);
    xos::format::text("[boot] event=kernel_enter arch=");
    xos::format::text(xos::arch::name());
    xos::format::text(" build=" XOS_BUILD_ID "\r\n");
#ifdef XOS_RELEASE_VERSION
    xos::format::text("[boot] XylophoneOS " XOS_RELEASE_VERSION "\r\n");
#endif
    if (info == nullptr ||
        xos::validate_boot_info(*info, regions) != xos::boot_error::none) {
        xos::format::text("[boot] result=failed reason=invalid_boot_info\r\n");
        xos::arch::halt();
    }
    for (xos::usize i = 0; i < 512; ++i) {
        if (bss_probe[i] != 0) {
            xos::format::text("[boot] result=failed reason=bss_not_zero\r\n");
            xos::arch::halt();
        }
    }
    if (data_probe != 0x584f535f44415441) {
        xos::format::text("[boot] result=failed reason=data_corrupt\r\n");
        xos::arch::halt();
    }
    xos::format::text("[boot] event=boot_info_valid memory_map=complete\r\n");
    xos::format::text("[boot] event=runtime_checked bss=zero data=valid\r\n");

#if XOS_CAPACITY_PROBE
    const auto bytes = static_cast<xos::u64>(capacity_probe_end - capacity_probe_begin);
    for (xos::u64 i = 0; i < bytes; ++i) {
        if (capacity_probe_begin[i] != 0xa5) {
            xos::format::text("[boot] result=failed reason=capacity_probe_corrupt\r\n");
            xos::arch::halt();
        }
    }
    xos::format::text("[boot] capacity_probe_verified bytes=");
    xos::format::decimal(bytes);
    xos::format::text("\r\n");
#endif
    xos::platform::continue_boot(*info, regions);
}
