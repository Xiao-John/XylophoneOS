// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../audio/pcm_core.hpp"
#include "../drivers/virtio_sound.hpp"
#include <xos/channel_io.hpp>
#include <xos/device.hpp>

namespace {
using namespace xos;
pcm::service_core core;
virtio_sound::driver sound;
struct session {
    ipc_channel channel{};
    pcm::message reply{};
    u64 deadline = 0;
    bool pending = false, delivered = false, close_after = false;
} sessions[pcm::session_slots];
pcm::message incoming;
u8 period[virtio_sound::period_bytes];
u64 now() { return static_cast<u64>(sdk::syscall(sys_clock_monotonic)); }
void close_channel(ipc_channel& channel) {
    if (channel.send) (void)sdk::ipc_channel_close(channel.send);
    if (channel.receive) (void)sdk::ipc_channel_close(channel.receive);
    channel = {};
}
void detach(u32 slot) { close_channel(sessions[slot].channel); sessions[slot] = {}; core.detach(slot); }
i64 bootstrap(u64& grant, u64& controller) {
    channel_info channel{};
    if (sdk::channel_get(0, channel) || channel.rights != channel_receive ||
        !channel.peer_pid || channel.peer_pid != channel.controller_pid) return pcm::denied;
    pcm::bootstrap message{};
    const i64 received = sdk::channel_receive_wait(channel.handle, &message, sizeof(message), now() + 3000000000ull);
    (void)sdk::channel_close(channel.handle);
    if (received != sizeof(message) || message.revision != pcm::version || message.size != sizeof(message) || !message.grant)
        return pcm::invalid;
    grant = message.grant; controller = channel.controller_pid;
    return 0;
}
}
extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    u64 grant = 0, controller = 0;
    i64 result = bootstrap(grant, controller);
    if (!result) result = sound.open(virtio_sound::native_transport(), grant);
    if (result) {
        sdk::print("[pcm] initialization="); sdk::signed_decimal(result); sdk::print("\n"); return 2;
    }
    core.initialize(controller);
    result = sdk::ipc_name_publish(pcm::service_name);
    if (result) { (void)sound.close(); return 3; }
    sdk::print("[pcm] ready rate=48000 channels=2 format=s16le sessions=4\n");
    u32 cursor = 0;
    u64 stop_deadline = 0;
    for (;;) {
        result = sound.poll(); if (result) break;
        core.complete(sound.consumed_frames());
        const u64 lifecycle_clock = now();
        if (lifecycle_clock == ~u64{0}) { result = pcm::io; break; }
        core.expire(lifecycle_clock);
        bool replies = false;
        for (u32 step = 0; step < pcm::session_slots; ++step) {
            const u32 slot = (cursor + step) % pcm::session_slots;
            auto& item = sessions[slot];
            if (!item.channel.send) continue;
            if (!core.alive(slot)) { detach(slot); continue; }
            const i64 ready = sdk::ipc_wait(item.channel.send, ipc_wait_mode::try_send);
            if (ready && ready != process_error_would_block) { detach(slot); continue; }
            const u64 clock = now();
            if (clock == ~u64{0}) { result = pcm::io; break; }
            // Retire a consumed reply before receiving the next request. Each slot
            // still handles at most one request and one nonblocking send per turn.
            if (item.delivered && !ready) {
                if (item.close_after) { detach(slot); continue; }
                item.pending = item.delivered = false;
            }
            if (item.pending && clock >= item.deadline) { detach(slot); continue; }
            if (item.delivered) { replies = true; continue; }
            if (!item.pending) {
                if (core.stopping()) continue;
                const i64 received = sdk::ipc_recv(item.channel.receive, &incoming, sizeof(incoming));
                if (received == sdk::ipc_error_empty) continue;
                const u64 received_at = now();
                if (received < pcm::header_bytes || received_at == ~u64{0} ||
                    !core.dispatch(slot, incoming, u32(received), received_at, item.reply)) { detach(slot); continue; }
                item.pending = true;
                item.close_after = incoming.action == pcm::operation::close && !item.reply.result;
                // An already expired request gets a bounded timeout reply.
                item.deadline = received_at + pcm::reply_timeout_ns;
                if (incoming.deadline > received_at && incoming.deadline < item.deadline)
                    item.deadline = incoming.deadline;
            }
            const u32 length = pcm::header_bytes + item.reply.frames;
            const i64 sent = sdk::ipc_send(item.channel.send, &item.reply, length);
            if (!sent) item.delivered = true;
            else if (sent != sdk::ipc_error_full) { detach(slot); continue; }
            replies = true;
        }
        if (result) break;
        cursor = (cursor + 1) % pcm::session_slots;
        if (core.stopping()) {
            if (!stop_deadline) stop_deadline = now() + pcm::reply_timeout_ns;
            if (!replies || now() >= stop_deadline) break;
        } else {
            for (u32 count = 0; count < pcm::session_slots; ++count) {
                ipc_channel channel{};
                const i64 accepted = sdk::ipc_name_try_accept(channel);
                if (accepted == process_error_would_block) break;
                if (accepted) { result = accepted; break; }
                const u64 accepted_at = now();
                if (accepted_at == ~u64{0}) { close_channel(channel); result = pcm::io; break; }
                ipc_peer_budget_snapshot send_peer{}, receive_peer{};
                const bool authenticated = !sdk::ipc_endpoint_peer_budget(channel.send, send_peer) &&
                    !sdk::ipc_endpoint_peer_budget(channel.receive, receive_peer) &&
                    !__builtin_memcmp(&send_peer, &receive_peer, sizeof(send_peer));
                const i64 slot = authenticated ? core.attach(send_peer.peer_pid, accepted_at,
                    send_peer.domain_ids, send_peer.domain_count) : pcm::denied;
                if (slot < 0) close_channel(channel);
                else sessions[u32(slot)].channel = channel;
            }
            if (result) break;
            while (sound.in_flight() < virtio_sound::hardware_periods) {
                const u64 end = sound.submitted_frames() + virtio_sound::period_frames;
                if (!core.render(period, virtio_sound::period_frames, end)) break;
                result = sound.submit(period, virtio_sound::period_frames);
                if (result) break;
            }
        }
        if (result) break;
        const u64 clock = now();
        if (clock > ~u64{0} - 1000000 || sdk::syscall(sys_sleep_until, clock + 1000000)) { result = pcm::io; break; }
    }
    (void)sdk::ipc_name_unpublish(pcm::service_name);
    for (u32 i = 0; i < pcm::session_slots; ++i) detach(i);
    const i64 stopped = sound.close();
    if (!result) result = stopped;
    sdk::print("[pcm] stopped result="); sdk::signed_decimal(result); sdk::print("\n");
    return result ? 4 : 0;
}
