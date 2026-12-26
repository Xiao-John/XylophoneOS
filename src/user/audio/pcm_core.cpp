// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "pcm_core.hpp"

namespace xos::pcm {
namespace {
// Both reads and writes can wrap at most once within a bounded transfer.
u32 contiguous_bytes(u32 start, u32 count) {
    const u32 remaining = queue_frames - start;
    return (count < remaining ? count : remaining) * frame_bytes;
}
}

u32 service_core::session_count() const {
    u32 count = 0;
    for (u32 i = 0; i < max_sessions; ++i) if (sessions_[i].peer) ++count;
    return count;
}
bool service_core::domain_admits(const session& candidate) const {
    if (candidate.peer == controller_) return true;
    // An unbudgeted peer belongs to one conservative shared bucket. For a
    // budgeted peer, every inherited ancestor domain must remain below quota.
    for (u32 domain = 0; domain < (candidate.domain_count ? candidate.domain_count : 1); ++domain) {
        const u64 id = candidate.domain_count ? candidate.domains[domain] : 0;
        u32 used = 0;
        for (u32 slot = 0; slot < max_sessions; ++slot) {
            const auto& member = sessions_[slot];
            if (!member.peer) continue;
            bool matches = !id && !member.domain_count;
            for (u32 i = 0; i < member.domain_count; ++i) matches |= member.domains[i] == id;
            if (matches) ++used;
        }
        if (used >= sessions_per_domain) return false;
    }
    return true;
}
i64 service_core::attach(u64 peer_pid, u64 now, const u64* domains, u32 domain_count) {
    if (!peer_pid || stopping_) return closed;
    if (domain_count > ipc_peer_budget_max_domains || (domain_count && !domains)) return invalid;
    session candidate{}; candidate.peer = peer_pid; candidate.domain_count = domain_count;
    for (u32 i = 0; i < domain_count; ++i) {
        if (!domains[i] || (i && domains[i] <= domains[i - 1])) return invalid;
        candidate.domains[i] = domains[i];
    }
    if (!next_generation_) return resources;
    for (const auto& item : sessions_) if (item.peer == peer_pid) return resources;
    if (!domain_admits(candidate)) return resources;
    const u32 begin = peer_pid == controller_ ? max_sessions : 0;
    const u32 end = peer_pid == controller_ ? session_slots : max_sessions;
    for (u32 i = begin; i < end; ++i) if (!sessions_[i].peer) {
        candidate.last_active = now; candidate.generation = next_generation_++;
        sessions_[i] = candidate;
        return i;
    }
    return resources;
}
void service_core::cancel(u32 slot) {
    auto& item = sessions_[slot];
    item.cancelled += item.count; item.head = item.count = 0; item.active = false;
    // Clear unsubmitted samples immediately; already mixed device periods are
    // owned by the service and finish within the bounded hardware queue.
    if (slot < max_sessions) for (auto& sample : frames_[slot]) sample = 0;
}
void service_core::detach(u32 slot) {
    if (alive(slot)) { cancel(slot); sessions_[slot] = {}; }
}
void service_core::expire(u64 now) {
    for (u32 slot = 0; slot < session_slots; ++slot) {
        if (!alive(slot)) continue;
        const auto& item = sessions_[slot];
        const u64 limit = item.handshaken ? idle_ns : handshake_timeout_ns;
        if (now >= item.last_active && now - item.last_active >= limit) detach(slot);
    }
}
snapshot service_core::information(u32 slot) const {
    const auto& item = sessions_[slot];
    return {sample_rate, channels, format_s16le, queue_frames, session_count(), max_sessions,
            item.accepted, item.submitted, item.consumed, item.cancelled, item.underruns, item.generation};
}
bool service_core::dispatch(u32 slot, const message& input, u32 bytes, u64 now, message& output) {
    output = {};
    if (!alive(slot) || bytes < header_bytes || input.revision != version || !input.sequence ||
        input.sequence <= sessions_[slot].sequence || input.result || input.flags || input.reserved ||
        input.frames > payload_bytes / frame_bytes ||
        bytes != header_bytes + (input.action == operation::write ? input.frames * frame_bytes : 0)) return false;
    auto& item = sessions_[slot];
    item.sequence = input.sequence;
    output.revision = version; output.action = input.action; output.sequence = input.sequence;
    output.object = item.generation;
    if (!input.deadline || now >= input.deadline || input.deadline - now > max_request_ns) {
        output.result = timeout; return true;
    }
    if ((input.action != operation::information || input.object) && input.object != item.generation) {
        output.result = denied; return true;
    }
    if (input.action != operation::write && (input.frames || input.rate || input.channel_count || input.format)) {
        output.result = invalid; return true;
    }
    if (!item.handshaken) {
        if (input.action != operation::information || input.object) { output.result = denied; return true; }
        item.handshaken = true;
    }
    item.last_active = now;
    if (input.action == operation::information || input.action == operation::status) {
        const snapshot value = information(slot);
        __builtin_memcpy(output.data, &value, sizeof(value));
        output.frames = sizeof(value); // Byte length for these two response kinds.
    } else if (input.action == operation::write) {
        if (slot >= max_sessions) { output.result = denied; return true; }
        if (input.rate != sample_rate || input.channel_count != channels || input.format != format_s16le) {
            output.result = unsupported; return true;
        }
        const u32 space = queue_frames - item.count;
        const u32 count = input.frames < space ? input.frames : space;
        if (!count && input.frames) { output.result = would_block; return true; }
        if (item.accepted > ~u64{0} - count) { output.result = resources; return true; }
        if (count) {
            const u32 tail = (item.head + item.count) % queue_frames;
            const u32 first = contiguous_bytes(tail, count);
            __builtin_memcpy(frames_[slot] + tail * frame_bytes, input.data, first);
            if (first < count * frame_bytes)
                __builtin_memcpy(frames_[slot], input.data + first, count * frame_bytes - first);
            item.active = true;
        }
        item.count += count; item.accepted += count;
        output.result = count;
    } else if (input.action == operation::drain) {
        if (item.count || item.submitted != item.consumed) output.result = would_block;
        else item.active = false;
    } else if (input.action == operation::cancel || input.action == operation::close) {
        cancel(slot);
    } else if (input.action == operation::stop) {
        if (item.peer != controller_) output.result = denied;
        else {
            stopping_ = true;
            for (u32 i = 0; i < session_slots; ++i) if (sessions_[i].peer) cancel(i);
        }
    } else output.result = unsupported;
    return true;
}
bool service_core::render(u8* output, u32 frames, u64 device_end) {
    if (!output || frames != 480 || period_count_ == 2 || stopping_) return false;
    bool active = false;
    for (u32 i = 0; i < max_sessions; ++i) active |= sessions_[i].peer && sessions_[i].active;
    if (!active) return false;
    auto& period = periods_[(period_head_ + period_count_) % 2]; period = {}; period.end = device_end;
    u32 sources[max_sessions], source_count = 0;
    for (u32 i = 0; i < max_sessions; ++i) {
        auto& item = sessions_[i];
        if (!item.peer || !item.active) continue;
        period.generations[i] = item.generation;
        period.frames[i] = item.count < frames ? item.count : frames;
        if (period.frames[i]) sources[source_count++] = i;
        if (period.frames[i] < frames && item.underruns != ~u64{0}) ++item.underruns;
    }
    // A single S16LE stream already has the output encoding and range.
    if (source_count <= 1) {
        u32 copied = 0;
        if (source_count) {
            const u32 slot = sources[0], head = sessions_[slot].head;
            const u32 first = contiguous_bytes(head, period.frames[slot]);
            copied = period.frames[slot] * frame_bytes;
            __builtin_memcpy(output, frames_[slot] + head * frame_bytes, first);
            if (first < copied) __builtin_memcpy(output + first, frames_[slot], copied - first);
        }
        if (copied < frames * frame_bytes)
            __builtin_memset(output + copied, 0, frames * frame_bytes - copied);
    } else {
        for (u32 frame = 0; frame < frames; ++frame) {
            i32 sums[channels]{};
            for (u32 source = 0; source < source_count; ++source) {
                const u32 i = sources[source];
                if (frame >= period.frames[i]) continue;
                const u32 base = ((sessions_[i].head + frame) % queue_frames) * frame_bytes;
                for (u32 channel = 0; channel < channels; ++channel) {
                    const u32 offset = base + channel * 2;
                    i32 sample = i32(frames_[i][offset]) | (i32(frames_[i][offset + 1]) << 8);
                    if (sample >= 32768) sample -= 65536;
                    sums[channel] += sample;
                }
            }
            for (u32 channel = 0; channel < channels; ++channel) {
                i32 sum = sums[channel];
                if (sum > 32767) sum = 32767;
                if (sum < -32768) sum = -32768;
                const u16 sample = static_cast<u16>(sum);
                output[frame * frame_bytes + channel * 2] = u8(sample);
                output[frame * frame_bytes + channel * 2 + 1] = u8(sample >> 8);
            }
        }
    }
    for (u32 i = 0; i < max_sessions; ++i) {
        auto& item = sessions_[i];
        const u32 count = period.frames[i];
        item.head = (item.head + count) % queue_frames; item.count -= count; item.submitted += count;
    }
    ++period_count_;
    return true;
}
void service_core::complete(u64 device_consumed) {
    while (period_count_ && periods_[period_head_].end <= device_consumed) {
        const auto& period = periods_[period_head_];
        for (u32 i = 0; i < max_sessions; ++i)
            if (sessions_[i].peer && sessions_[i].generation == period.generations[i])
                sessions_[i].consumed += period.frames[i];
        periods_[period_head_] = {}; period_head_ = (period_head_ + 1) % 2; --period_count_;
    }
}
}
