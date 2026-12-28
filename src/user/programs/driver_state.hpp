// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include <xos/process_abi.hpp>

namespace xos::driver {

enum class phase : u8 { idle, preparing, starting, ready, stopping, uncertain, exited, failed };

inline const char* name(phase state) {
    switch (state) {
    case phase::idle: return "idle";
    case phase::preparing: return "preparing";
    case phase::starting: return "starting";
    case phase::ready: return "ready";
    case phase::stopping: return "stopping";
    case phase::uncertain: return "uncertain";
    case phase::exited: return "exited";
    case phase::failed: return "failed";
    }
    return "invalid";
}

// Mode and stage point to supervisor-owned literals. No grant or endpoint
// survives in diagnostics. The kernel-authenticated exit remains in status.
struct record {
    phase state = phase::idle;
    const char* mode = "none";
    u64 instance = 0, attempt = 0, pid = 0, last_success_ns = 0;
    const char* stage = "none";
    i64 result = 0;
    i64 close_result = 0, revoke_result = 0, kill_result = 0, wait_result = 0;
    bool stop_pending = false, stop_accepted = false, cleanup_pending = false, awaiting_exit = false;
    process_status status{};
};

struct slot : record {
    record previous{};

    bool active() const {
        return state != phase::idle && state != phase::failed && state != phase::exited;
    }

    bool can_check() const {
        return pid && !awaiting_exit && !stop_pending && !stop_accepted && !cleanup_pending &&
               (state == phase::starting || state == phase::ready || state == phase::uncertain);
    }

    bool started(u64 child) {
        if (state != phase::preparing || !child) return false;
        pid = child;
        state = phase::starting;
        stage = "bootstrap";
        return true;
    }

    void failed(const char* where, i64 error) {
        if (state != phase::preparing) return;
        stage = where;
        result = error;
        state = cleanup_pending ? phase::uncertain : phase::failed;
    }

    void uncertain(const char* where, i64 error) {
        if (!active()) return;
        // An inconclusive wait during recovery must not hide the original failure.
        if (state != phase::uncertain || !(cleanup_pending || awaiting_exit || stop_pending || stop_accepted)) {
            stage = where;
            result = error;
        }
        state = phase::uncertain;
    }

    void checked(i64 error, u64 now_ns) {
        if (!can_check()) return;
        if (error) {
            uncertain("check", error);
            return;
        }
        state = phase::ready;
        stage = "check";
        result = 0;
        last_success_ns = now_ns;
    }

    bool begin_stop() {
        if (!can_check()) return false;
        state = phase::stopping;
        stage = "stop";
        result = 0;
        stop_pending = true;
        return true;
    }

    // Use only for a definite rejection or failure before dispatch.
    void stop_rejected(const char* where, i64 error) {
        if (state != phase::stopping) return;
        stop_pending = false;
        uncertain(where, error);
    }

    void stop_acknowledged() {
        if (state != phase::stopping) return;
        stop_pending = false;
        stop_accepted = true;
        stage = "wait";
    }
};

struct manager {
    slot net{}, pcm{}, probe{};
    u64 last_attempt = 0;

    bool begin(slot& target, u64 instance, const char* mode) {
        if (!instance || instance > 65536 || !mode || target.active() || last_attempt == ~u64{0})
            return false;
        if ((net.active() && net.instance == instance) || (pcm.active() && pcm.instance == instance) ||
            (probe.active() && probe.instance == instance)) return false;
        target.previous = static_cast<const record&>(target);
        static_cast<record&>(target) = record{};
        target.state = phase::preparing;
        target.attempt = ++last_attempt;
        target.instance = instance;
        target.mode = mode;
        target.stage = "prepare";
        return true;
    }

    slot* find(u64 pid) {
        if (!pid) return nullptr;
        if (net.pid == pid) return &net;
        if (pcm.pid == pid) return &pcm;
        if (probe.pid == pid) return &probe;
        return nullptr;
    }

    // Capture attempt before calling wait. A consumed exit belongs to exactly
    // one attempt, even if a later child ever receives the same numeric PID.
    bool collect(u64 pid, u64 attempt, const process_status& status) {
        auto* current = find(pid);
        if (!current || current->attempt != attempt || status.pid != pid) return false;
        current->status = status;
        current->pid = 0;
        current->awaiting_exit = false;
        if (current->cleanup_pending) current->state = phase::uncertain;
        else if (status.outcome == process_outcome::exited && status.code == 0)
            current->state = phase::exited;
        else current->state = phase::failed;
        return true;
    }
};

} // namespace xos::driver
