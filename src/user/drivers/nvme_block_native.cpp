// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "nvme_block.hpp"
#include <xos/device.hpp>
#include <xos/thread_abi.hpp>
namespace xos::nvme_block {
namespace {
i64 control(void*, device_operation op, u64 token, const void* input, u32 bytes, device_output* out) {
    return device::invoke(op, token, input, bytes, out);
}
u64 now(void*) { return static_cast<u64>(sdk::syscall(sys_clock_monotonic)); }
void wait(void*) { (void)sdk::syscall(sys_sleep_until, now(nullptr) + 1000000); }
u64 read(void*, u64 address, u32) { return *reinterpret_cast<volatile u32*>(address); }
void write(void*, u64 address, u32, u64 value) { *reinterpret_cast<volatile u32*>(address) = static_cast<u32>(value); }
}
transport native_transport() { return {nullptr, control, now, wait, read, write}; }
}
