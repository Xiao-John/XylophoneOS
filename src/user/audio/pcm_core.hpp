// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/ipc_peer_budget_abi.hpp>
#include <xos/pcm_service_abi.hpp>

namespace xos::pcm {
// Authenticated IPC admission, inherited-domain quotas and per-session
// buffering are independent of device ownership.
class service_core {
public:
    void initialize(u64 controller) { controller_ = controller; }
    i64 attach(u64 peer, u64 now, const u64* domains = nullptr, u32 domain_count = 0);
    void detach(u32 slot);
    void expire(u64 now);
    bool alive(u32 slot) const { return slot < session_slots && sessions_[slot].peer; }
    u64 peer(u32 slot) const { return alive(slot) ? sessions_[slot].peer : 0; }
    bool dispatch(u32 slot, const message&, u32 bytes, u64 now, message&);
    // One 10-ms period is mixed into private storage, with saturating signed
    // samples. Returns false when no stream is active or two periods await DMA.
    bool render(u8* output, u32 frames, u64 device_end);
    void complete(u64 device_consumed);
    bool stopping() const { return stopping_; }
    u32 session_count() const;
private:
    struct session {
        u64 peer = 0, generation = 0, sequence = 0, last_active = 0;
        u64 accepted = 0, submitted = 0, consumed = 0, cancelled = 0, underruns = 0;
        u64 domains[ipc_peer_budget_max_domains]{};
        u32 head = 0, count = 0, domain_count = 0;
        bool active = false, handshaken = false;
    } sessions_[session_slots]{};
    u8 frames_[max_sessions][queue_frames * frame_bytes]{};
    struct period_state {
        u64 end = 0, generations[max_sessions]{};
        u32 frames[max_sessions]{};
    } periods_[2]{};
    u64 controller_ = 0, next_generation_ = 1;
    u32 period_head_ = 0, period_count_ = 0;
    bool stopping_ = false;
    void cancel(u32);
    bool domain_admits(const session&) const;
    snapshot information(u32) const;
};
}
