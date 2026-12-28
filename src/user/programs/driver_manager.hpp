// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "driver_state.hpp"
#include "driver_probe.hpp"
#include <xos/device.hpp>

namespace xos::driver {

// Only the bootstrap supervisor owns this table and can prepare these children.
struct profile {
    const char* name;
    const char* mode;
    const char* image;
    const char* argument;
    u64 rights;
    driver_probe::kind protocol;
};
constexpr u64 base_rights = device_right_query | device_right_mmio | device_right_dma;
constexpr profile stack{"net", "stack", "net_service", "serve", base_rights | device_right_irq,
                        driver_probe::kind::net_stack};
constexpr profile raw{"net", "raw", "net_service", "serve_raw", base_rights | device_right_irq,
                      driver_probe::kind::net_raw};
constexpr profile output{"pcm", "output", "pcm_service", nullptr, base_rights, driver_probe::kind::pcm_output};
constexpr profile probe{"net", "probe", "net_service", "probe", raw.rights, raw.protocol};
#ifdef XOS_NET_DNS_PROBE
constexpr profile dns_probe{"net", "probe_dns", "net_service", "probe_dns", raw.rights, raw.protocol};
#endif

#ifdef XOS_DRIVER_HAS_STACK
constexpr bool has_stack = XOS_DRIVER_HAS_STACK;
constexpr bool dma_enabled = XOS_DRIVER_DMA_ENABLED;
constexpr u64 boot_instance = XOS_DRIVER_BOOT_INSTANCE;
#else
constexpr bool has_stack = false, dma_enabled = false;
constexpr u64 boot_instance = 0;
#endif
inline manager owned{};
inline const profile& selected(const slot& item) {
    if (&item == &owned.pcm) return output;
    return sdk::equal(item.mode, raw.mode) ? raw : stack;
}

// All paths that consume a supervised exit, including Xsh wait, dispatch it
// before any terminal recovery or reporting that could return early.
inline i64 wait_child(u64 child, process_status& status, bool poll) {
    auto* item = owned.find(child);
    const u64 attempt = item ? item->attempt : 0;
    const i64 result = sdk::wait_flags(child, status, poll ? process_wait_nonblocking : 0);
    if (item && !result) {
        if (!owned.collect(child, attempt, status)) item->uncertain("identity", process_error_invalid);
    } else if (item && result != process_error_would_block) {
        item->wait_result = result;
        item->uncertain("wait", result);
    }
    return result;
}

// True only when this poll establishes that the same child is still live.
inline bool refresh_exit(slot& item) {
    process_status status{};
    return item.pid && wait_child(item.pid, status, true) == process_error_would_block;
}

inline u64 deadline_for(const slot& item) {
    const i64 now = sdk::syscall(sys_clock_monotonic);
    const i64 budget = &item == &owned.pcm ? 3000000000LL : 2000000000LL;
    return now < 0 || now > 0x7fffffffffffffffLL - budget ? 0 : static_cast<u64>(now + budget);
}

inline void check(slot& item) {
    if (!refresh_exit(item) || !item.can_check()) return;
    const u64 deadline = deadline_for(item);
    if (!deadline) { item.uncertain("clock", device_io); return; }
    const i64 result = driver_probe::check(selected(item).protocol, item.pid, deadline);
    const i64 now = sdk::syscall(sys_clock_monotonic);
    if (!result && now < 0) item.uncertain("clock", device_io);
    else item.checked(result, now < 0 ? 0 : static_cast<u64>(now));
    refresh_exit(item);
}

inline i64 await_exit(slot& item, u64 deadline) {
    process_status status{};
    for (;;) {
        const i64 result = wait_child(item.pid, status, true);
        if (result != process_error_would_block) return result;
        const i64 now = sdk::syscall(sys_clock_monotonic);
        if (now < 0) return device_io;
        const u64 current = static_cast<u64>(now);
        if (current >= deadline) return device_timeout;
        const u64 next = deadline - current < thread_tick_ns ? deadline : current + thread_tick_ns;
        if (sdk::syscall(sys_sleep_until, next)) return device_io;
    }
}

inline void stop(slot& item) {
    const u64 deadline = deadline_for(item);
    if (!deadline) { item.uncertain("clock", device_io); return; }
    if (!item.begin_stop()) return;
    bool submitted = false, rejected = false;
    const i64 result = driver_probe::stop(selected(item).protocol, item.pid, deadline, submitted, &rejected);
    if (result) {
        if (rejected) item.stop_rejected("stop_rejected", result);
        else if (submitted) item.uncertain("stop_reply", result);
        else item.stop_rejected("stop_connect", result);
        refresh_exit(item);
        return;
    }
    item.stop_acknowledged();
    const i64 waited = await_exit(item, deadline);
    if (waited) item.uncertain("wait", waited);
}

struct launch {
    const profile& spec;
    u64 instance;
    const char* stage = "spawn";
    u64 grant = 0;
    u32 channel = 0;

    static i64 prepare(u64 child, void* context) {
        auto& self = *static_cast<launch*>(context);
        device_output access{};
        self.stage = "grant";
        const i64 result = device::grant(child, self.instance, self.spec.rights, access);
        if (result) return result;
        self.grant = access.token;
        self.stage = "channel";
        const channel_create request{channel_version, sizeof(channel_create), sdk::pid(), child,
            static_cast<u32>(self.spec.argument ? sizeof(net::bootstrap) : sizeof(pcm::bootstrap)), 0};
        const i64 opened = sdk::channel_open(request);
        if (opened < 0) return opened;
        self.channel = static_cast<u32>(opened);
        self.stage = "start";
        return 0;
    }

    i64 send() const {
        if (spec.argument) {
            const net::bootstrap message{net::version, sizeof(net::bootstrap), grant};
            return sdk::ipc_send(channel, &message, sizeof(message));
        }
        const pcm::bootstrap message{pcm::version, sizeof(pcm::bootstrap), grant};
        return sdk::ipc_send(channel, &message, sizeof(message));
    }

    void rollback(slot& item) const {
        // The loader aborts a building child on spawn failure. The kernel also
        // closes its channel and revokes its grant, so stale handles are expected.
        if (channel) item.close_result = sdk::channel_close(channel);
        if (grant) item.revoke_result = device::revoke(grant);
        item.cleanup_pending = (item.close_result && item.close_result != process_error_denied) ||
                               (item.revoke_result && item.revoke_result != device_stale);
    }
};

inline void spawn(slot& item, const profile& spec, u32 image) {
    if (!image) { item.failed("image", process_error_invalid); return; }
    launch transaction{spec, item.instance};
    sdk::spawn_options options{};
    options.stdio[0] = -2;
    options.prepare_child = launch::prepare;
    options.prepare_context = &transaction;
    const char* arguments[]{spec.image, spec.argument};
    const i64 child = sdk::spawn_image_options(image, spec.argument ? 2 : 1, arguments, options);
    if (child < 0) {
        transaction.rollback(item);
        item.failed(transaction.stage, child);
        return;
    }
    item.started(static_cast<u64>(child));
    const i64 sent = transaction.send();
    // A successful send transfers consumption to the driver. Closing the
    // shared channel here would discard its pending bootstrap message.
    if (!sent) return;
    item.uncertain("bootstrap", sent);
    item.awaiting_exit = true;
    item.kill_result = sdk::syscall(10, item.pid);
    transaction.rollback(item);
    const i64 waited = await_exit(item, deadline_for(item));
    if (waited) item.wait_result = waited;
}

// Keep each diagnostic within one console write, even with a concurrent service.
struct line {
    char data[256];
    u32 used = 0;
    void append(const char* text) {
        while (*text && used + 1 < sizeof(data)) data[used++] = *text++;
    }
    void number(u64 value) {
        char digits[20];
        u32 count = 0;
        do { digits[count++] = static_cast<char>('0' + value % 10); value /= 10; } while (value);
        while (count && used + 1 < sizeof(data)) data[used++] = digits[--count];
    }
    void integer(i64 value) {
        if (value < 0) append("-");
        number(value < 0 ? u64{0} - static_cast<u64>(value) : static_cast<u64>(value));
    }
    void emit() {
        data[used++] = '\n';
        (void)sdk::write(1, data, used);
        used = 0;
    }
};

inline void describe(const slot& item, bool detail = false) {
    const profile& spec = selected(item);
    line row{};
    row.append("[driver] "); row.append(spec.name);
    row.append(" mode="); row.append(item.attempt ? item.mode : spec.mode);
    row.append(" instance="); row.number(item.instance);
    row.append(" phase="); row.append(name(item.state));
    row.append(" attempt="); row.number(item.attempt);
    row.append(" pid="); row.number(item.pid);
    row.append(" stage="); row.append(item.stage);
    row.append(" result="); row.integer(item.result);
    if (item.state == phase::ready) {
        row.append(" last_success_ns="); row.number(item.last_success_ns);
    }
    if (item.status.pid) {
        row.append(" outcome=");
        row.append(item.status.outcome == process_outcome::exited ? "exited" :
                   item.status.outcome == process_outcome::killed ? "killed" : "faulted");
        row.append(" exit_code="); row.integer(item.status.code);
        if (item.status.outcome == process_outcome::faulted) {
            row.append(" vector="); row.number(item.status.vector);
        }
    }
    if (item.stop_pending) row.append(" stop_effect=unknown");
    if (item.cleanup_pending || item.awaiting_exit) row.append(" cleanup=pending");
    row.emit();
    if (!detail) return;
    row.append("[driver-info] image="); row.append(spec.image);
    row.append(" bus=pci rights=query,mmio,dma");
    if (spec.rights & device_right_irq) row.append(",irq");
    if (item.state != phase::ready) {
        row.append(" last_success_ns="); row.number(item.last_success_ns);
    }
    if (item.status.pid) { row.append(" last_pid="); row.number(item.status.pid); }
    if (item.previous.attempt) {
        row.append(" previous_attempt="); row.number(item.previous.attempt);
        row.append(" previous_phase="); row.append(name(item.previous.state));
    }
    row.emit();
    if (item.close_result || item.revoke_result || item.kill_result || item.wait_result) {
        row.append("[driver-cleanup] close="); row.integer(item.close_result);
        row.append(" revoke="); row.integer(item.revoke_result);
        row.append(" kill="); row.integer(item.kill_result);
        row.append(" wait="); row.integer(item.wait_result);
        row.emit();
    }
}

} // namespace xos::driver
