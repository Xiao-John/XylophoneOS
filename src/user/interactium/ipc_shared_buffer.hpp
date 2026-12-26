// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "shared_buffer.hpp"
#include <xos/ipc_v1.hpp>
#include <xos/vm_abi.hpp>

namespace xos::interactium {

class ipc_shared_buffer final : public shared_buffer_backend {
    u64 address_ = 0, owner_ = 0, grant_ = 0, retired_ = 0;
    u8* snapshot_ = nullptr;
    bool supported_ = false, retiring_ = false;

public:
    ipc_shared_buffer(u64 address, u8* snapshot, bool supported)
        : address_(address), snapshot_(snapshot), supported_(supported) {}
    bool enabled() const override { return supported_; }
    bool reusable() const { return grant_ == 0; }
    bool owned_by(u64 owner) const { return grant_ && owner_ == owner; }
    // One bounded attempt per event-loop pass. A pinned grant retains its slot
    // and owner until revoke succeeds; reconnect cannot accumulate old grants.
    void reap() {
        if (!retiring_ || !grant_) return;
        const i64 result = ipc_v1::grant_close(grant_);
        if (!result || result == static_cast<i64>(ipc_v1_error::invalid_handle)) {
            retired_ = grant_;
            grant_ = owner_ = 0; retiring_ = false;
        }
    }
    bool acquire(u64 owner, shared_buffer_payload& output) override {
        if (!supported_ || !snapshot_ || !owner || grant_) return false;
        u64 length = 0, map = 0, delegated = 0;
        if (ipc_v1::grant_create(0, shared_buffer_bytes, ipc_v1_grant_right_all, grant_, length))
            return false;
        owner_ = owner;
        retired_ = 0;
        if (length != shared_buffer_bytes ||
            ipc_v1::grant_map(grant_, address_, ipc_v1_grant_access::read, map, length) ||
            length != shared_buffer_bytes ||
            ipc_v1::grant_delegate(grant_, owner, 3, delegated) || delegated != grant_) {
            close(); return false;
        }
        output = {grant_, shared_buffer_bytes, 0};
        return true;
    }
    bool snapshot(u64 token, u32 offset, u32 length, const u8*& output) override {
        output = nullptr;
        if (!grant_ || retiring_ || token != grant_ || !length ||
            offset > shared_buffer_bytes || length > shared_buffer_bytes - offset) return false;
        // Each shared byte is loaded once, then all validation and staging use
        // only our private copy. Concurrent malicious writes cannot alter an
        // already-validated pixel or redirect the compositor's memory access.
        const auto* source = reinterpret_cast<const volatile u8*>(address_ + offset);
        for (u32 i = 0; i < length; ++i) snapshot_[i] = source[i];
        output = snapshot_;
        return true;
    }
    bool release(u64 token) override {
        if (!grant_ && token && token == retired_) return true;
        if (!grant_ || token != grant_) return false;
        retiring_ = true;
        reap();
        return grant_ == 0;
    }
    void close() override { if (grant_) { retiring_ = true; reap(); } }
};

} // namespace xos::interactium
