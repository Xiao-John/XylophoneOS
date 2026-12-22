// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "virtio_sound.hpp"
#include <xos/device.hpp>
#include <xos/thread_abi.hpp>

namespace xos::virtio_sound {
namespace {
i64 native_control(void*, device_operation op, u64 token, const void* input, u32 bytes, device_output* out) {
    return device::invoke(op, token, input, bytes, out);
}
u64 native_now(void*) { return static_cast<u64>(sdk::syscall(sys_clock_monotonic)); }
void native_wait(void*) {
    const u64 now = native_now(nullptr);
    if (now < ~u64{0} - 1000000) (void)sdk::syscall(sys_sleep_until, now + 1000000);
}
u64 native_read(void*, u64 address, u32 bytes) {
    if (bytes == 1) return *reinterpret_cast<volatile u8*>(address);
    if (bytes == 2) return *reinterpret_cast<volatile u16*>(address);
    return *reinterpret_cast<volatile u32*>(address);
}
void native_write(void*, u64 address, u32 bytes, u64 value) {
    if (bytes == 1) *reinterpret_cast<volatile u8*>(address) = static_cast<u8>(value);
    else if (bytes == 2) *reinterpret_cast<volatile u16*>(address) = static_cast<u16>(value);
    else *reinterpret_cast<volatile u32*>(address) = static_cast<u32>(value);
}
}
transport native_transport() { return {nullptr, native_control, native_now, native_wait, native_read, native_write}; }
}
