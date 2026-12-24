// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "session_channel.hpp"

namespace mobius::session {
// Owned by the GUI thread. Only the startup handshake waits for the peer.
class client {
    connection channel_;
    command pending_{};
    u64 next_id_ = 2;
    bool sent_ = false;

    bool from_controller(const response& reply) const {
        return reply.controller_generation == channel_.peer_generation() &&
               reply.desktop_generation == channel_.self_generation();
    }
    bool matches_pending(const response& reply) const {
        if (!sent_ || reply.request_id != pending_.request_id || reply.deadline_ns != pending_.deadline_ns)
            return false;
        if (pending_.action == operation::list_running) {
            if (reply.action != operation::running_snapshot || (reply.result != error::ok && reply.count))
                return false;
            for (u32 i = 0; i < reply.count; ++i) {
                const auto& item = reply.records[i];
                if (item.phase != state::running || !item.pid || !item.generation) return false;
                for (u32 j = 0; j < i; ++j)
                    if (reply.records[j].pid == item.pid || reply.records[j].request_id == item.request_id)
                        return false;
            }
            return true;
        }
        const bool launch = pending_.action == operation::launch;
        if (reply.action != (launch ? operation::launch_result : operation::request_result))
            return false;
        if (!reply.count) return reply.result != error::ok;
        const auto& app = reply.records[0];
        return reply.count == 1 && app.request_id == (launch ? pending_.request_id : pending_.target) &&
               (!launch || same_text(app.app_id, pending_.app_id));
    }
    void clear_request() { pending_ = {}; sent_ = false; }
    i64 finish_wait(error result, u64& reconcile) {
        if (sent_ && pending_.action == operation::launch) {
            reconcile = pending_.request_id;
            result = error::unknown_outcome;
        }
        clear_request();
        return i64(result);
    }
    i64 disconnect(u64& reconcile) {
        channel_.close();
        return finish_wait(error::closed, reconcile);
    }
public:
    bool busy() const { return pending_.request_id != 0; }
    bool connected() const { return channel_.incoming() != 0; }

    i64 open() {
        const auto adopted = channel_.adopt();
        if (adopted) return adopted;
        const u64 now = clock_ns();
        if (!now || now >= ~u64{0} - request_ns) { channel_.close(); return i64(error::failed); }
        command hello{operation::hello, 1, now + request_ns, channel_.peer_generation(), channel_.self_generation(), 0, {}};
        const auto frame = encode(hello);
        auto rc = xos::sdk::channel_send_wait(channel_.outgoing(), &frame, sizeof(frame), hello.deadline_ns);
        response_frame reply{};
        if (!rc) rc = xos::sdk::channel_receive_wait(channel_.incoming(), &reply, sizeof(reply), hello.deadline_ns);
        response parsed{};
        if (rc != sizeof(reply) || !decode(reply, parsed) || !from_controller(parsed) ||
            parsed.action != operation::hello_result || parsed.request_id != hello.request_id || parsed.count ||
            parsed.deadline_ns != hello.deadline_ns || parsed.result != error::ok ||
            clock_ns() >= hello.deadline_ns || !channel_.live()) {
            channel_.close();
            return rc < 0 ? rc : i64(error::invalid);
        }
        return 0;
    }
    bool request(operation action, const char* app_id = nullptr, u64 target = 0) {
        if (busy() || !connected() || next_id_ == ~u64{0}) return false;
        const bool launch = action == operation::launch;
        switch (action) {
        case operation::launch:
            if (!app_id || !valid_text(app_id) || target) return false;
            break;
        case operation::query_request:
            if (app_id || !target) return false;
            break;
        case operation::list_running:
            if (app_id || target) return false;
            break;
        default: return false;
        }
        const u64 now = clock_ns(), budget = operation_budget_ns(action);
        if (!now || now >= ~u64{0} - budget) return false;
        pending_ = {action, next_id_++, now + budget, channel_.peer_generation(), channel_.self_generation(), target, {}};
        if (launch) for (u32 i = 0; app_id[i]; ++i) pending_.app_id[i] = app_id[i];
        return true;
    }
    // Each tick attempts at most one send and one receive. A submitted launch is
    // reconciled by its original request ID, including when the reply arrives late.
    i64 poll(response& output, u64& reconcile) {
        reconcile = 0;
        if (!channel_.live()) return disconnect(reconcile);
        const auto now = clock_ns();
        if (!now) return disconnect(reconcile);
        if (busy() && now >= pending_.deadline_ns) return finish_wait(error::timeout, reconcile);
        if (busy() && !sent_) {
            const auto frame = encode(pending_);
            const auto result = xos::sdk::ipc_send(channel_.outgoing(), &frame, sizeof(frame));
            if (!result) sent_ = true;
            else if (result != xos::sdk::ipc_error_full) return disconnect(reconcile);
        }
        response_frame incoming{};
        const auto received = xos::sdk::ipc_recv(channel_.incoming(), &incoming, sizeof(incoming));
        if (received == xos::sdk::ipc_error_empty) return 0;
        if (received != sizeof(incoming) || !decode(incoming, output) || !from_controller(output))
            return disconnect(reconcile);
        const u64 received_at = clock_ns();
        if (!received_at) return disconnect(reconcile);
        if (output.action == operation::application_event) {
            if (output.result != error::ok || output.count != 1 || output.records[0].request_id != output.request_id ||
                output.request_id >= next_id_) return disconnect(reconcile);
            return output.deadline_ns > received_at ? 1 : 0;
        }
        if (output.request_id < (busy() ? pending_.request_id : next_id_)) {
            const bool stale_reply = output.request_id > 1 && output.deadline_ns <= received_at &&
                (output.action == operation::launch_result || output.action == operation::request_result ||
                 output.action == operation::running_snapshot);
            return stale_reply ? 0 : disconnect(reconcile);
        }
        if (!matches_pending(output)) return disconnect(reconcile);
        if (received_at >= pending_.deadline_ns) return finish_wait(error::timeout, reconcile);
        clear_request();
        return 1;
    }
};
}
