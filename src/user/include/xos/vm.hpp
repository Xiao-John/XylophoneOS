// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/sdk.hpp>
#include <xos/vm_abi.hpp>

namespace xos::sdk {
inline i64 vm_call(const vm_request& request) {
    return syscall(sys_vm, reinterpret_cast<u64>(&request));
}
inline i64 vm_capacity(vm_capacity_info& output) {
    const vm_request request{vm_abi_version, sizeof(vm_request), static_cast<u32>(vm_operation::capacity),
                             0, reinterpret_cast<u64>(&output), sizeof(output), 0, 0, 0, 0, 0};
    return vm_call(request);
}
inline i64 vm_reserve(u64 address, u64 length, u64 alignment = vm_page_size, bool exact = false) {
    const vm_request request{vm_abi_version, sizeof(vm_request), static_cast<u32>(vm_operation::reserve),
                             exact ? vm_exact_nonreplace : 0, address, length, alignment, 0, 0, 0, 0};
    return vm_call(request);
}
inline i64 vm_change(vm_operation operation, u64 address, u64 length,
                     vm_protection protection = vm_protection::none) {
    const vm_request request{vm_abi_version, sizeof(vm_request), static_cast<u32>(operation), 0,
                             address, length, 0, static_cast<u32>(protection), 0, 0, 0};
    return vm_call(request);
}
// A zero address lets the kernel select the range. Success consumes the
// delegated call handle and returns the mapped address.
inline i64 vm_map_pager(u64 address, u64 length, u64 endpoint_handle,
                        u64 backing_cookie, u64 fault_timeout_ns) {
    const vm_pager_request request{vm_abi_version, sizeof(vm_pager_request),
        static_cast<u32>(vm_operation::map_pager), 0, address, length,
        endpoint_handle, backing_cookie, fault_timeout_ns, 0};
    return syscall(sys_vm, reinterpret_cast<u64>(&request));
}
// The recipient permits the provider to retain immutable grant backing.
inline i64 vm_map_pager_shared(u64 address, u64 length, u64 endpoint_handle,
                              u64 backing_cookie, u64 fault_timeout_ns) {
    const vm_pager_request request{vm_abi_version, sizeof(vm_pager_request),
        static_cast<u32>(vm_operation::map_pager_shared), 0, address, length,
        endpoint_handle, backing_cookie, fault_timeout_ns, 0};
    return syscall(sys_vm, reinterpret_cast<u64>(&request));
}
// Reads use the supplied backing. Writes belong only to the consumer.
inline i64 vm_map_pager_private(u64 address, u64 length, u64 endpoint_handle,
                               u64 backing_cookie, u64 fault_timeout_ns) {
    const vm_pager_request request{vm_abi_version, sizeof(vm_pager_request),
        static_cast<u32>(vm_operation::map_pager_private), 0, address, length,
        endpoint_handle, backing_cookie, fault_timeout_ns, 0};
    return syscall(sys_vm, reinterpret_cast<u64>(&request));
}
// This operation requires the complete range returned at map time.
inline i64 vm_unmap_pager(u64 address, u64 length) {
    return vm_change(vm_operation::unmap_pager, address, length);
}
}
