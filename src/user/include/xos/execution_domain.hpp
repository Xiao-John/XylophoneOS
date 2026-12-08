// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/execution_domain_abi.hpp>
#include <xos/sdk.hpp>
namespace xos::execution_domain {
inline request make_request(operation action, u64 binding = 0, u64 token = 0) {
    request value{}; value.version=version; value.size=sizeof(value); value.action=action;
    value.binding=binding; value.token=token; return value;
}
inline i64 invoke(const request& input, void* output = nullptr) {
    return sdk::syscall(sys_execution_domain,reinterpret_cast<u64>(&input),reinterpret_cast<u64>(output));
}
inline bool available(information& output) {
    information candidate{};
    if (invoke(make_request(operation::query),&candidate) || candidate.version!=version ||
        candidate.size!=sizeof(candidate) || candidate.profile!=profile_x86_64 ||
        candidate.features!=1 || candidate.reserved || candidate.reserved_tail) return false;
    output=candidate; return true;
}
inline bool available_extended(information& output) {
    auto query = make_request(operation::query);
    query.flags = query_extended;
    information candidate{};
    if (invoke(query,&candidate) || candidate.version!=version ||
        candidate.size!=sizeof(candidate) || candidate.profile!=profile_x86_64 ||
        candidate.features!=(1u | feature_controlled_memory) ||
        candidate.reserved || candidate.reserved_tail) return false;
    output=candidate; return true;
}
}
