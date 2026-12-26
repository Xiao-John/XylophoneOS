// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/interactium_abi.hpp>

namespace xos::interactium {

// The dispatcher sees only an owner-bound upload object and a private snapshot.
// Implementations must never return a pointer into client-writable storage.
class shared_buffer_backend {
public:
    virtual bool enabled() const = 0;
    virtual bool acquire(u64 owner, shared_buffer_payload& output) = 0;
    virtual bool snapshot(u64 token, u32 offset, u32 length, const u8*& output) = 0;
    virtual bool release(u64 token) = 0;
    virtual void close() = 0;
};

} // namespace xos::interactium
