// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "linux_threads.hpp"
#include "linux_descriptors.hpp"
#include "linux_identity.hpp"
#include "linux_message.hpp"
#include "linux_pipe_vectors.hpp"
#include "linux_epoll.hpp"
#include "linux_poll.hpp"
#include "linux_futex_op.hpp"
#include "linux_signal_frame.hpp"
#include "linux_spawn.hpp"
#include <xos/process_abi.hpp>
#include <xos/thread_abi.hpp>

namespace xos::mwh {
void diagnostic(const char* message, i64 value);
namespace {
namespace ed = execution_domain;
constexpr u32 signal_depth_limit = 8;
struct active_signal {
    signal_frame_location location;
    u32 number;
};
// Only a successful park records a nonzero address. A captured wait whose
// signal was discarded can repeat the comparison with its original deadline.
struct futex_wait {
    u64 address, deadline;
    u32 expected;
    bool private_wait;
};
struct pending_io {
    linux_description* description;
    u64 data; // Snapshot of an eventfd write, otherwise the original address.
    u64 size, number;
    u32 flags;
    bool write;
    bool attached = false;
    bool vectored() const { return number == 46 || number == 47; }
    bool io_vectors() const { return number == 19 || number == 20; }
    bool ready() const {
        if (description->is_pipe()) return description->pipe_can_transfer(write, size);
        if (description->is_socket())
            return write ? description->socket_write_ready(size, attached) : (description->socket_ready() & 1) != 0;
        return write ? description->writable(data) : description->readable();
    }
};
struct epoll_wait {
    linux_description* queue;
    u64 output;
    u32 maximum;
};
enum class delay_kind { sleep, suspend, signal_wait, io, poll, epoll };
struct deadline_wait {
    u64 deadline, remainder;
    u64 saved_mask = 0;
    delay_kind kind = delay_kind::sleep;
    u64 wanted = 0, info = 0;
    bool temporary_mask = false, expiry_requested = false;
    bool suspended() const { return kind == delay_kind::suspend; }
    bool collecting() const { return kind == delay_kind::signal_wait; }
    bool broker_timeout() const {
        return (kind == delay_kind::poll || kind == delay_kind::epoll) && (temporary_mask || remainder);
    }
    i64 timeout_result() const { return collecting() ? -11 : 0; }
};
struct linux_thread {
    u64 native_tid, thread_pointer, clear_tid, robust_head, signal_mask;
    u32 tid;
    futex_wait wait;
    deadline_wait delay;
    pending_io io;
    epoll_wait epoll;
    u64 pending_signals;
    bool pipe_from_io;
    signal_stack alternate;
    u32 signal_depth;
    active_signal signals[signal_depth_limit];
};
struct signal_action { u64 handler, flags, restorer, mask; };
struct linux_timespec { i64 seconds, nanoseconds; };
static_assert(sizeof(signal_action) == 32 && sizeof(linux_timespec) == 16);
// The root has the full context pool. Each child has one controlled
// context. Keep poll snapshots and attachment pins indexed by the actual
// storage cell, independent of process selection.
constexpr u32 task_limit = ed::context_limit + linux_process_limit - 1;
static linux_thread tasks[task_limit];
static linux_poll_wait polls[task_limit];
static linux_message messages[task_limit];
static linux_pipe_vectors vectors[task_limit];
linux_poll_wait& poll_for(const linux_thread& thread) { return polls[&thread - tasks]; }
linux_pipe_vectors& vectors_for(const linux_thread& thread) { return vectors[&thread - tasks]; }
linux_message& message_for(const linux_thread& thread) { return messages[&thread - tasks]; }
struct thread_range {
    u32 index;
    linux_thread* begin() const { return tasks + (index ? ed::context_limit + index - 1 : 0); }
    linux_thread* end() const { return begin() + (index ? 1 : ed::context_limit); }
    linux_thread& operator[](u32 i) const { return begin()[i]; }
};
static thread_range threads{};
struct thread_group {
    signal_action actions[64];
    u64 pending, targets[64], binding;
    u32 pid, exit_signal;
    bool has_children;
};
static thread_group groups[linux_process_limit];
static thread_group* group = groups;
static bool signal_frames_available;
static bool signal_interrupts_available;
static bool deadline_waits_available;
static bool word_updates_available;
static linux_descriptors* io_descriptors;
static linux_epoll subscriptions;
static u32 next_tid = 2;
constexpr u64 unblockable_signals = (u64{1} << 8) | (u64{1} << 18);
constexpr u64 signal_restorer = 0x04000000, signal_onstack = 0x08000000, signal_restart = 0x10000000,
              signal_nodefer = 0x40000000, signal_resethand = 0x80000000;
constexpr u64 linux_futex = 202;
constexpr i64 interrupted = -4;
constexpr u32 signal_segv = 11, signal_pipe = 13, signal_stop = 19;
constexpr u64 clone_vm = 0x100, clone_fs = 0x200, clone_files = 0x400;
constexpr u64 clone_sighand = 0x800, clone_thread = 0x10000, clone_sysvsem = 0x40000;
constexpr u64 clone_settls = 0x80000, clone_parent_settid = 0x100000;
constexpr u64 clone_child_cleartid = 0x200000, clone_child_settid = 0x1000000;
constexpr u64 required_clone_flags = clone_vm | clone_fs | clone_files | clone_sighand | clone_thread;
constexpr u64 supported_clone_flags = required_clone_flags | clone_sysvsem | clone_settls |
                                      clone_parent_settid | clone_child_cleartid | clone_child_settid;

thread_result reply(i64 value) { return {thread_action::reply, value}; }
thread_result fatal() { return {thread_action::fatal, -5}; }
i64 linux_error(i64 value) {
    if (value >= 0) return value;
    switch (static_cast<ed::result>(value)) {
    case ed::result::address: return -14;
    case ed::result::resources: return -11;
    case ed::result::again: return -11;
    case ed::result::timeout: return -110;
    case ed::result::denied: return -1;
    case ed::result::unsupported: return -38;
    default: return -22;
    }
}
i64 atomic_word(u64 binding, u64 token, u64 address, u32 action, u32 value = 0, u32 expected = 0) {
    auto request = ed::make_request(ed::operation::word_atomic, binding, token);
    request.address = address; request.flags = action; request.value = value; request.length = expected;
    return ed::invoke(request);
}
i64 wake_word(u64 binding, u64 token, u64 address, u32 count) {
    auto request = ed::make_request(ed::operation::context_wake, binding, token);
    request.address = address; request.length = count;
    return ed::invoke(request);
}
// The generic kernel queue is keyed by address and mapping identity. Linux
// also distinguishes PRIVATE and shared futex keys. This consumer permits one
// active namespace at an address and rejects a mixed wait explicitly; a wake
// for the other namespace must never reach the generic queue.
bool opposite_wait(u64 address, bool private_wait) {
    for (const auto& thread : threads)
        if (thread.wait.address && thread.wait.address == address && thread.wait.private_wait != private_wait)
            return true;
    return false;
}
i64 wake_futex(u64 binding, u64 token, u64 address, u32 count, bool private_wait) {
    if (opposite_wait(address, private_wait)) {
        // Validate the pointer even when this namespace has no waiters.
        const auto value = atomic_word(binding, token, address, ed::word_load);
        return value < 0 ? value : 0;
    }
    return wake_word(binding, token, address, count);
}
linux_thread* find_thread(u64 native_tid) {
    for (auto& thread : threads) if (thread.native_tid == native_tid) return &thread;
    return nullptr;
}
constexpr u64 signal_bit(u32 number) { return u64{1} << (number - 1); }
bool signal_ignored(u32 number, const signal_action& action) {
    return action.handler == 1 || (!action.handler && (number == 17 || number == 23 || number == 28));
}
bool signal_job_control(u32 number) { return number >= 18 && number <= 22; }
bool signal_has_frame(const signal_action& action) {
    return action.handler > 1 && (action.flags & signal_restorer) && action.restorer;
}
bool signal_eligible(const linux_thread& thread, u32 number) {
    if (!thread.native_tid) return false;
    const auto& action = group->actions[number - 1];
    const u64 bit = signal_bit(number);
    // A synchronous waiter can take a blocked signal without a handler
    // frame. Its real mask must survive a direct kernel timeout.
    if (thread.delay.collecting() && (thread.delay.wanted & bit)) return true;
    return !signal_ignored(number, action) && !(thread.signal_mask & bit) &&
        (!action.handler || thread.signal_depth < signal_depth_limit);
}
i64 request_signal_interrupt(u64 binding, u64 tid) {
    auto request = ed::make_request(ed::operation::context_interrupt, binding);
    request.value = tid;
    return ed::invoke(request);
}
i64 select_process_signal_target(u64 binding, u32 number, const linux_thread* current) {
    auto& selected = group->targets[number - 1];
    if (!signal_interrupts_available || selected ||
        (current && signal_eligible(*current, number))) return 0;
    for (const auto& peer : threads) {
        if (!signal_eligible(peer, number)) continue;
        const auto result = request_signal_interrupt(binding, peer.native_tid);
        if (result == static_cast<i64>(ed::result::stale)) continue;
        if (!result) selected = peer.native_tid;
        return result;
    }
    return 0;
}
void reconsider_process_signal_targets(u64 binding, u64 tid, const linux_thread* current) {
    if (!signal_interrupts_available) return;
    for (u32 number = 1; number <= 31; ++number) {
        auto& target = group->targets[number - 1];
        if (target != tid || (current && signal_eligible(*current, number))) continue;
        target = 0;
        if (group->pending & signal_bit(number))
            (void)select_process_signal_target(binding, number, current);
    }
}
thread_result signal_send(u64 binding, const ed::event& event, const linux_thread& sender) {
    if (!signal_frames_available) return reply(-38);
    const auto* args = event.arguments;
    const bool by_pid = event.number == 62;
    const bool tgkill = event.number == 234;
    const auto number = static_cast<u32>(args[tgkill ? 2 : 1]);
    const auto id = static_cast<i32>(args[tgkill ? 1 : 0]);
    if (number > 64) return reply(-22);
    if (by_pid ? id <= 0 : (id <= 0 || (tgkill && static_cast<i32>(args[0]) <= 0)))
        return reply(by_pid ? -95 : -22);
    if ((by_pid && static_cast<u32>(id) != group->pid) ||
        (tgkill && static_cast<u32>(args[0]) != group->pid)) return reply(-3);

    linux_thread* target = nullptr;
    if (!by_pid) {
        for (auto& candidate : threads) {
            if (candidate.native_tid && candidate.tid == static_cast<u32>(id)) {
                target = &candidate;
                break;
            }
        }
        if (!target) return reply(-3);
    }
    if (!number) return reply(0);
    if (number > 31 || number == signal_stop) return reply(-95);
    const auto& action = group->actions[number - 1];
    if ((!action.handler && signal_job_control(number)) || (action.handler > 1 && !signal_has_frame(action)))
        return reply(-95);

    const u64 bit = signal_bit(number);
    if (signal_ignored(number, action)) {
        // kill(pid, ...) checks the addressed leader's real mask before
        // choosing a recipient. An unblocked sender must not discard an
        // ignored signal being synchronously collected by the leader.
        const linux_thread* addressed = target;
        if (!addressed) {
            for (const auto& peer : threads)
                if (peer.native_tid && peer.tid == group->pid) { addressed = &peer; break; }
        }
        if (addressed) {
            if (!(addressed->signal_mask & bit)) return reply(0);
        } else {
            // The virtual leader has exited. Preserve blocked signals if
            // every surviving thread masks them.
            for (const auto& peer : threads)
                if (peer.native_tid && !(peer.signal_mask & bit)) return reply(0);
        }
    }
    // Broker policy is single threaded. A peer may be captured as soon as the
    // kernel accepts its request, but its new event is read after this send
    // finishes committing the pending bit.
    if (target) {
        if (signal_interrupts_available && target != &sender && signal_eligible(*target, number)) {
            const auto status = request_signal_interrupt(binding, target->native_tid);
            if (status) return reply(status == static_cast<i64>(ed::result::stale) ? -3 : linux_error(status));
        }
        if (number == signal_pipe && !(target->pending_signals & bit)) target->pipe_from_io = false;
        target->pending_signals |= bit;
    } else {
        const auto status = select_process_signal_target(binding, number, &sender);
        if (status) return reply(linux_error(status));
        group->pending |= bit;
    }
    return reply(0);
}
thread_result signal_terminate(u64 binding, const ed::event& event, u32 number, const char* reason) {
    auto request = ed::make_request(ed::operation::complete, binding, event.token);
    request.flags = ed::complete_exit;
    request.value = 128 + number;
    if (ed::invoke(request)) return fatal();
    group->exit_signal = number;
    diagnostic(reason, number);
    return {thread_action::consumed, 0, true};
}
bool signal_state(ed::operation operation, u64 binding, const ed::event& event, ed::frame_state& state) {
    auto request = ed::make_request(operation, binding, event.token);
    request.buffer = reinterpret_cast<u64>(&state);
    request.length = sizeof(state);
    return ed::invoke(request) == 0;
}
thread_result signal_altstack(u64 binding, const ed::event& event, linux_thread& thread, target_copy copy) {
    if (!signal_frames_available) return reply(-38);
    const auto input = event.arguments[0], output = event.arguments[1];
    if (!input && !output) return reply(0);
    signal_stack requested{};
    if (input && copy(input, &requested, sizeof(requested), false) != sizeof(requested)) return reply(-14);
    ed::frame_state state{};
    if (!signal_state(ed::operation::context_snapshot, binding, event, state)) return fatal();
    auto old = thread.alternate.query(state.stack);
    if (input) {
        const i64 error = thread.alternate.configure(requested, state.stack);
        if (error) return reply(error);
    }
    // Linux installs the new registration before copying the old one out.
    if (output && copy(output, &old, sizeof(old), true) != sizeof(old)) return reply(-14);
    return reply(0);
}
struct pending_signal {
    u64* queue;
    u32 number;
    i32 code;
};
pending_signal next_signal(linux_thread& thread, u64 mask, bool collecting = false) {
    u64* queues[] = {&thread.pending_signals, &group->pending};
    for (auto* queue : queues) {
        u64 ready = *queue & ~mask;
        while (ready) {
            const auto number = static_cast<u32>(__builtin_ctzll(ready) + 1);
            const auto bit = signal_bit(number);
            ready &= ~bit;
            const auto& action = group->actions[number - 1];
            const auto designated = queue == &group->pending ? group->targets[number - 1] : 0;
            // The interrupt picks whom to wake, not who owns a shared
            // pending signal. A synchronous poll can claim it first.
            if (!collecting && designated && designated != thread.native_tid) continue;
            if (collecting || (!signal_ignored(number, action) && (action.handler || !signal_job_control(number)))) {
                if (!collecting && action.handler && thread.signal_depth == signal_depth_limit) continue;
                const bool directed = queue == &thread.pending_signals;
                const bool broken_pipe = number == signal_pipe && thread.pipe_from_io;
                return {queue, number, directed && !broken_pipe ? -6 : 0};
            }
            *queue &= ~bit;
            if (queue == &group->pending) group->targets[number - 1] = 0;
        }
    }
    return {};
}
void dequeue_signal(const pending_signal& pending) {
    *pending.queue &= ~signal_bit(pending.number);
    if (pending.queue == &group->pending) group->targets[pending.number - 1] = 0;
}
i64 take_waited_signal(linux_thread& thread, const deadline_wait& wait, target_copy copy) {
    const auto pending = next_signal(thread, ~wait.wanted, true);
    if (!pending.number) return 0;
    dequeue_signal(pending);
    diagnostic("MWH_SIGWAIT_DEQUEUE ", pending.number);
    if (wait.info) {
        auto info = make_signal_info(pending.number, pending.code, static_cast<i32>(group->pid));
        // Linux dequeues first. An invalid output does not requeue the signal.
        if (copy(wait.info, &info, sizeof(info), true) != sizeof(info)) return -14;
    }
    return pending.number;
}
i64 copy_remaining(const deadline_wait& sleep, target_copy copy) {
    const auto now = sdk::syscall(sys_clock_monotonic);
    if (now < 0) return -5;
    const u64 left = sleep.deadline > static_cast<u64>(now) ? sleep.deadline - static_cast<u64>(now) : 0;
    linux_timespec remaining{static_cast<i64>(left / 1000000000), static_cast<i64>(left % 1000000000)};
    return copy(sleep.remainder, &remaining, sizeof(remaining), true) == sizeof(remaining) ? 0 : -14;
}
bool restartable_futex(const ed::frame_state& state) {
    // Both a syscall trap and a claimed park retain the SYSCALL registers.
    // R10 is the original timeout pointer, including for WAIT_BITSET.
    const auto operation = state.rsi & 0x7f;
    return state.rax == linux_futex && (operation == 0 || operation == 9) && !state.r10;
}
thread_result deliver_signal(u64 binding, const ed::event& event, linux_thread& thread,
                             target_copy copy, const i64* syscall_result, const ed::frame_state* resume = nullptr,
                             u32 returning_number = 0, const u64* io_number = nullptr) {
    const auto pending = next_signal(thread, thread.signal_mask);
    if (!pending.number) return {thread_action::unhandled, 0};
    auto& action = group->actions[pending.number - 1];
    if (!action.handler)
        return signal_terminate(binding, event, pending.number, "MWH_SIGNAL_TERMINATE ");

    ed::frame_state state{};
    if (resume) state = *resume;
    else {
        if (!signal_state(ed::operation::context_snapshot, binding, event, state))
            return signal_terminate(binding, event, signal_segv, "MWH_SIGNAL_BAD_FRAME ");
        if (syscall_result && *syscall_result == interrupted && thread.delay.kind == delay_kind::sleep &&
            thread.delay.remainder) {
            // Only a real delivery writes a relative remainder. A discarded
            // signal retries the original deadline without touching user memory.
            const auto error = copy_remaining(thread.delay, copy);
            state.rax = static_cast<u64>(error ? error : interrupted);
        } else if (syscall_result && *syscall_result == interrupted && (action.flags & signal_restart) &&
            (restartable_futex(state) || (io_number && state.rax == *io_number))) {
            // Use the real two-byte x86-64 SYSCALL again after rt_sigreturn.
            // The handler sees the restart point and may edit it.
            if (state.instruction < process_user_begin + 2)
                return signal_terminate(binding, event, signal_segv, "MWH_SIGNAL_BAD_FRAME ");
            state.instruction -= 2;
            diagnostic("MWH_SIGNAL_RESTART ", thread.tid);
        } else if (syscall_result) {
            state.rax = static_cast<u64>(*syscall_result);
        }
    }
    signal_frame_location location{};
    // The handler runs under the temporary mask. The editable user frame
    // holds the mask from before the wait for the eventual sigreturn.
    const bool temporary = thread.delay.suspended() || thread.delay.temporary_mask;
    const u64 saved_mask = temporary ? thread.delay.saved_mask : thread.signal_mask;
    const signal_delivery delivery{action.handler, action.restorer, saved_mask, pending.number,
                                   pending.code, (action.flags & signal_onstack) != 0,
                                   static_cast<i32>(group->pid)};
    const auto& bounds = thread.signal_depth ? thread.signals[thread.signal_depth - 1].location.bounds
                                            : disabled_stack;
    if (!signal_has_frame(action) ||
        !write_signal_frame(copy, state, delivery, thread.alternate, bounds, location) ||
        !signal_state(ed::operation::context_restore, binding, event, state))
        return signal_terminate(binding, event, signal_segv, "MWH_SIGNAL_BAD_FRAME ");

    dequeue_signal(pending);
    thread.signals[thread.signal_depth++] = {location, pending.number};
    thread.delay = {};
    if (thread.alternate.flags & stack_autodisarm) thread.alternate = disabled_stack;
    thread.signal_mask |= action.mask;
    if (!(action.flags & signal_nodefer)) thread.signal_mask |= signal_bit(pending.number);
    thread.signal_mask &= ~unblockable_signals;
    if (action.flags & signal_resethand) action.handler = 0;
    reconsider_process_signal_targets(binding, thread.native_tid, &thread);
    if (signal_interrupts_available && next_signal(thread, thread.signal_mask).number)
        (void)request_signal_interrupt(binding, thread.native_tid);
    if (returning_number) diagnostic("MWH_SIGNAL_RETURN ", returning_number);
    diagnostic("MWH_SIGNAL_DELIVER ", pending.number);
    return {thread_action::consumed, 0};
}
thread_result signal_return(u64 binding, const ed::event& event, linux_thread& thread, target_copy copy) {
    if (!signal_frames_available) return reply(-38);
    ed::frame_state state{};
    u64 mask = 0;
    if (!thread.signal_depth || !signal_state(ed::operation::context_snapshot, binding, event, state) ||
        !read_signal_frame(copy, state, thread.signals[thread.signal_depth - 1].location, mask,
                           thread.alternate))
        return signal_terminate(binding, event, signal_segv, "MWH_SIGNAL_BAD_FRAME ");

    const u32 number = thread.signals[--thread.signal_depth].number;
    thread.signals[thread.signal_depth] = {};
    thread.signal_mask = mask & ~unblockable_signals;
    reconsider_process_signal_targets(binding, thread.native_tid, &thread);
    const auto delivery = deliver_signal(binding, event, thread, copy, nullptr, &state, number);
    if (delivery.action != thread_action::unhandled) return delivery;
    if (!signal_state(ed::operation::context_restore, binding, event, state))
        return signal_terminate(binding, event, signal_segv, "MWH_SIGNAL_BAD_FRAME ");
    diagnostic("MWH_SIGNAL_RETURN ", number);
    return {thread_action::consumed, 0};
}
bool timespec_ns(const linux_timespec& value, u64& result) {
    if (value.seconds < 0 || value.nanoseconds < 0 || value.nanoseconds >= 1000000000) return false;
    if (static_cast<u64>(value.seconds) > (~u64{0} - static_cast<u64>(value.nanoseconds)) / 1000000000)
        return false;
    result = static_cast<u64>(value.seconds) * 1000000000 + static_cast<u64>(value.nanoseconds);
    return true;
}
thread_result clone_context(u64 binding, const ed::event& event, linux_thread& parent) {
    const auto* args = event.arguments;
    const u64 flags = args[0];
    if ((flags & required_clone_flags) != required_clone_flags || (flags & ~supported_clone_flags))
        return reply(-22);
    if (!args[1] || (args[1] & 15)) return reply(-14);
    linux_thread* child = nullptr;
    for (auto& candidate : threads) if (!candidate.native_tid) { child = &candidate; break; }
    if (!child || next_tid > 0x3fffffff) return reply(-11);
    const u64 tls = (flags & clone_settls) ? args[4] : parent.thread_pointer;
    ed::context_seed seed{1, sizeof(seed), 0, args[1], tls, 0};
    auto prepare = ed::make_request(ed::operation::context_prepare, binding, event.token);
    prepare.buffer = reinterpret_cast<u64>(&seed); prepare.length = sizeof(seed);
    const auto native_tid = ed::invoke(prepare);
    if (native_tid <= 0) return reply(linux_error(native_tid));
    struct tid_publication { u64 address; u32 previous; } published[2]{};
    u32 count = 0;
    i64 error = 0;
    const u64 addresses[2] = {(flags & clone_parent_settid) ? args[2] : 0,
                              (flags & clone_child_settid) ? args[3] : 0};
    for (u32 i = 0; i < 2; ++i) {
        if (!(flags & (i ? clone_child_settid : clone_parent_settid))) continue;
        const u64 address = addresses[i];
        if (count && address == published[0].address) continue;
        const auto old = atomic_word(binding, event.token, address, ed::word_exchange, next_tid);
        if (old < 0) { error = linux_error(old); break; }
        published[count++] = {address, static_cast<u32>(old)};
    }
    if (!error) {
        auto start = ed::make_request(ed::operation::context_start, binding, event.token);
        start.value = static_cast<u64>(native_tid);
        const auto result = ed::invoke(start);
        if (result) error = linux_error(result);
    }
    if (error) {
        bool restored = true;
        while (count) {
            const auto& item = published[--count];
            // A concurrent user write owns its new value; restore only our TID.
            if (atomic_word(binding, event.token, item.address, ed::word_compare_exchange,
                            item.previous, next_tid) < 0) restored = false;
        }
        auto abort = ed::make_request(ed::operation::context_abort, binding, event.token);
        abort.value = static_cast<u64>(native_tid);
        if (ed::invoke(abort) || !restored) return fatal();
        return reply(error);
    }
    *child = {};
    child->native_tid = static_cast<u64>(native_tid);
    child->thread_pointer = tls;
    child->clear_tid = (flags & clone_child_cleartid) ? args[3] : 0;
    child->signal_mask = parent.signal_mask;
    child->alternate = disabled_stack;
    child->tid = next_tid;
    return reply(next_tid++);
}
i64 monotonic_deadline(target_copy copy, u64 input, bool absolute, bool realtime, u64& deadline,
                       bool zero_poll = false) {
    linux_timespec time{};
    if (copy(input, &time, sizeof(time), false) != sizeof(time)) return -14;
    u64 requested = 0;
    if (!timespec_ns(time, requested)) return -22;
    if (!requested && zero_poll) {
        deadline = 0;
        return 0;
    }
    const auto before = sdk::syscall(sys_clock_monotonic);
    if (before < 0) return -5;
    if (absolute && !realtime) {
        if (requested == ed::deadline_infinite) return -22;
        deadline = requested;
        return 0;
    }
    auto origin = before;
    if (absolute) {
        // Bracket the wall sample with monotonic samples. Using the later
        // sample avoids an early timeout due to the conversion itself.
        const auto wall = sdk::syscall(sys_clock_realtime);
        origin = sdk::syscall(sys_clock_monotonic);
        if (wall < 0 || origin < before) return -95;
        if (requested <= static_cast<u64>(wall)) {
            deadline = 0;
            return 0;
        }
        requested -= static_cast<u64>(wall);
    }
    if (requested >= ed::deadline_infinite - static_cast<u64>(origin)) return -22;
    deadline = static_cast<u64>(origin) + requested;
    return 0;
}
thread_result park_deadline(u64 binding, const ed::event& event, linux_thread& thread, deadline_wait wait) {
    auto request = ed::make_request(ed::operation::context_delay, binding, event.token);
    // A native timeout resumes the target directly. Mask restoration and
    // ppoll writeback must happen first, under an exclusive event token.
    request.timeout_ns = wait.broker_timeout() ? ed::deadline_infinite : wait.deadline;
    request.value = static_cast<u64>(wait.timeout_result());
    const auto result = ed::invoke(request);
    if (result == static_cast<i64>(ed::result::timeout)) return reply(wait.timeout_result());
    if (result) return reply(linux_error(result));
    thread.delay = wait;
    const char* marker = wait.suspended() ? "MWH_SUSPEND_PARKED " : "MWH_SLEEP_PARKED ";
    if (wait.collecting()) marker = "MWH_SIGWAIT_PARKED ";
    if (wait.kind == delay_kind::poll) marker = "MWH_POLL_PARKED ";
    if (wait.kind == delay_kind::epoll) marker = "MWH_EPOLL_PARKED ";
    if (wait.kind == delay_kind::io)
        marker = thread.io.description->is_pipe() ? "MWH_PIPE_PARK " :
                 thread.io.description->is_socket() ? "MWH_SOCKET_PARK " :
                 thread.io.write ? "MWH_EVENTFD_WRITE_PARKED " : "MWH_EVENTFD_READ_PARKED ";
    diagnostic(marker, thread.tid);
    return {thread_action::consumed, 0};
}
i64 poll_deadline(i32 timeout, u64& deadline) {
    deadline = timeout ? ed::deadline_infinite : 0;
    if (timeout > 0) {
        const auto start = sdk::syscall(sys_clock_monotonic);
        if (start < 0) return -5;
        const auto duration = static_cast<u64>(timeout) * 1000000;
        if (duration >= ed::deadline_infinite - static_cast<u64>(start)) return -22;
        deadline = static_cast<u64>(start) + duration;
    }
    return 0;
}
bool drop_epoll_wait(linux_thread& thread) {
    auto* queue = thread.epoll.queue;
    thread.epoll = {};
    if (!queue) return true;
    if (!io_descriptors || io_descriptors->unpin(*queue)) return false;
    subscriptions.prune();
    return true;
}
// Poll and epoll share the signal transition. The broker serializes signal
// generation, interest snapshots and park, so we can check readiness under
// the original mask and install a temporary one only when we would sleep.
i64 readiness_options(const ed::event& event, const linux_thread& thread, target_copy copy,
                      deadline_wait& wait, u64& mask) {
    const bool poll = event.number == 7 || event.number == 271;
    wait.kind = poll ? delay_kind::poll : delay_kind::epoll;
    const auto* args = event.arguments;
    const u64 timeout = args[poll ? 2 : 3];
    if (event.number == 271 || event.number == 441) {
        wait.deadline = ed::deadline_infinite;
        if (timeout) {
            const auto error = monotonic_deadline(copy, timeout, false, false, wait.deadline, true);
            if (error) return error;
            if (poll && wait.deadline) wait.remainder = timeout;
        }
    } else {
        const auto error = poll_deadline(static_cast<i32>(timeout), wait.deadline);
        if (error) return error;
    }
    mask = thread.signal_mask;
    if (event.number == 7 || event.number == 232) return 0;
    const u64 address = args[poll ? 3 : 4];
    if (!address) return 0;
    if (args[poll ? 4 : 5] != sizeof(mask)) return -22;
    if (copy(address, &mask, sizeof(mask), false) != sizeof(mask)) return -14;
    mask &= ~unblockable_signals;
    wait.temporary_mask = true;
    wait.saved_mask = thread.signal_mask;
    return 0;
}
thread_result wait_for_readiness(u64 binding, const ed::event& event, linux_thread& thread, target_copy copy,
                                 deadline_wait wait, u64 mask, i64 ready) {
    thread_result result = reply(ready);
    if (!ready && wait.deadline) {
        if (!deadline_waits_available) {
            result = reply(-38);
        } else if (wait.temporary_mask && wait.deadline == ed::deadline_infinite &&
                   thread.signal_depth == signal_depth_limit) {
            // As for sigsuspend, an unbounded wait must have room for
            // the signal frame that can end it.
            result = reply(-11);
        } else if (next_signal(thread, mask).number) {
            // linux_signal_on_reply builds the handler with the new mask,
            // and saves the original one in the editable user frame.
            thread.signal_mask = mask;
            thread.delay = wait;
            result = reply(interrupted);
        } else {
            if (wait.kind == delay_kind::epoll) {
                auto* queue = io_descriptors->pin(static_cast<u32>(event.arguments[0]));
                if (!queue) return reply(-23);
                thread.epoll = {queue, event.arguments[1], static_cast<u32>(event.arguments[2])};
            }
            result = park_deadline(binding, event, thread, wait);
            if (result.action == thread_action::consumed) {
                if (wait.temporary_mask) {
                    thread.signal_mask = mask;
                    reconsider_process_signal_targets(binding, thread.native_tid, &thread);
                }
                return result;
            }
            if (wait.kind == delay_kind::epoll && !drop_epoll_wait(thread)) return fatal();
        }
    }
    // Linux preserves the poll result even if the optional update fails.
    if (wait.remainder) (void)copy_remaining(wait, copy);
    return result;
}
thread_result epoll_call(u64 binding, const ed::event& event, linux_thread& thread, target_copy copy) {
    if (!io_descriptors) return reply(-38);
    const auto* args = event.arguments;
    const auto fd = static_cast<u32>(args[0]);
    if (event.number == 213) return reply(static_cast<i32>(fd) > 0 ? io_descriptors->epoll(0) : -22);
    if (event.number == 291) return reply(io_descriptors->epoll(fd));
    if (event.number == 233) {
        const auto result = subscriptions.control(*io_descriptors, fd, static_cast<u32>(args[1]),
                                            static_cast<u32>(args[2]), args[3], copy);
        // ADD and MOD can make an already parked queue ready immediately.
        if (!result && !notify_linux_pollers(binding)) return fatal();
        return reply(result);
    }
    deadline_wait wait{};
    u64 mask;
    const auto error = readiness_options(event, thread, copy, wait, mask);
    if (error) return reply(error);
    auto* queue = io_descriptors->get(fd);
    if (!queue) return reply(-9);
    if (!queue->is_epoll()) return reply(-22);
    const auto maximum = static_cast<u32>(args[2]);
    const auto result = subscriptions.collect(*queue, args[1], maximum, copy);
    return wait_for_readiness(binding, event, thread, copy, wait, mask, result);
}
thread_result poll_call(u64 binding, const ed::event& event, linux_thread& thread, target_copy copy) {
    if (!io_descriptors) return reply(-38);
    const auto* args = event.arguments;
    deadline_wait wait{};
    u64 mask;
    const auto options = readiness_options(event, thread, copy, wait, mask);
    if (options) return reply(options);
    auto& poll = poll_for(thread);
    const auto error = poll.load(*io_descriptors, args[0], static_cast<u32>(args[1]), copy);
    // A kernel timeout returns directly to the target. Publish zero revents
    // before parking, and keep only the original interests and FD identities.
    const auto ready = error ? error : poll.publish(*io_descriptors, subscriptions, copy);
    const auto result = wait_for_readiness(binding, event, thread, copy, wait, mask, ready);
    if (result.action != thread_action::consumed) poll.clear();
    return result;
}
bool drop_io_wait(linux_thread& thread, u64 binding = 0) {
    auto* description = thread.io.description;
    const bool attachments = thread.io.attached;
    if (thread.io.vectored() && io_descriptors) message_for(thread).clear(*io_descriptors);
    thread.io = {};
    if (!description) return true;
    const bool last_endpoint = (description->is_socket() || description->is_pipe()) && description->references == 1;
    if (!io_descriptors || io_descriptors->unpin(*description) || io_descriptors->backing_failed()) return false;
    if (binding && (last_endpoint || attachments)) return notify_linux_pollers(binding, thread.native_tid);
    subscriptions.prune();
    return true;
}
thread_result transfer_io(u64 binding, linux_thread& current, const pending_io& io, target_copy copy) {
    auto& description = *io.description;
    if (description.is_socket() || description.is_pipe()) {
        // A zero-byte record changes readiness. EOF has no record to consume.
        const bool packet = description.is_seqpacket() && (io.write || description.socket_has_packet());
        i64 result;
        if (io.io_vectors()) {
            result = vectors_for(current).transfer(description, io.write, io.size, copy);
        } else if (description.is_pipe()) {
            result = description.pipe_transfer(io.write, io.data, io.size, copy);
        } else if (io.vectored()) {
            result = message_for(current).transfer(*io_descriptors, description, copy);
        } else {
            result = io.write ? description.socket_write(io.data, io.size, io.flags, copy)
                              : description.socket_read(io.data, io.size, io.flags, copy);
        }
        // A read may have discarded the last reference to a memory file.
        if (io_descriptors->backing_failed()) return fatal();
        if (result == -32 && !(io.flags & 0x4000) && signal_frames_available) {
            // No SIGPIPE for MSG_NOSIGNAL. An ordinary pending bit keeps the
            // first sender's siginfo until this writing thread consumes it.
            const u64 bit = signal_bit(signal_pipe);
            if (!(current.pending_signals & bit) &&
                ((current.signal_mask & bit) || !signal_ignored(signal_pipe, group->actions[signal_pipe - 1]))) {
                current.pending_signals |= bit;
                current.pipe_from_io = true;
            }
        }
        if ((result > 0 || (!result && packet)) && !(io.flags & 2)) {
            if (description.is_pipe()) subscriptions.pipe_changed(description, io.write);
            else subscriptions.socket_changed(description, io.write);
            if (!notify_linux_pollers(binding, current.native_tid)) return fatal();
        }
        return reply(result);
    }
    u64 value = 0;
    const auto result = io.write ? description.counter_write(io.data) : description.counter_read(value);
    if (result < 0) return reply(result);
    subscriptions.changed(description, io.write);
    // A successful read consumes the count even if the copy out fails.
    // Interrupts can coalesce. Every recipient rechecks its own condition.
    for (const auto& peer : threads) {
        if (&peer == &current || peer.io.description != &description || !peer.io.ready()) continue;
        if (request_signal_interrupt(binding, peer.native_tid)) return fatal();
    }
    if (!notify_linux_pollers(binding)) return fatal();
    if (!io.write && copy(io.data, &value, sizeof(value), true) != sizeof(value)) return reply(-14);
    return reply(result);
}
thread_result io_call(u64 binding, const ed::event& event, linux_thread& thread, target_copy copy) {
    const auto* args = event.arguments;
    const auto fd = static_cast<u32>(args[0]);
    auto* description = io_descriptors ? io_descriptors->get(fd) : nullptr;
    const bool addressed = event.number == 44 || event.number == 45;
    const bool vectored = event.number == 46 || event.number == 47;
    const bool vector_io = event.number == 19 || event.number == 20;
    if (vector_io && (!description || (!description->is_pipe() && !description->is_socket()) ||
                      description->is_seqpacket()))
        return {thread_action::unhandled, 0};
    if (addressed || vectored) {
        if (!description) return reply(-9);
        if (!description->is_socket()) return reply(-88);
        if (addressed && (args[4] || args[5])) return reply(-95);
    } else if (!description || (!description->is_eventfd() && !description->is_socket() && !description->is_pipe())) {
        return {thread_action::unhandled, 0};
    }
    const u32 flags = static_cast<u32>(vectored ? args[2] : addressed ? args[3] : 0);
    pending_io io{description, args[1], args[2], event.number, flags,
                  event.number == 1 || event.number == 20 || event.number == 44 || event.number == 46};
    if (vector_io) {
        if (description->is_pipe() && description->pipe_writer() != io.write) return reply(-9);
        const auto error = vectors_for(thread).load(args[1], args[2], copy, io.size);
        if (error) return reply(error);
    } else if (vectored) {
        const auto error = message_for(thread).load(*io_descriptors, args[1], io.write, io.flags, copy);
        if (error) {
            message_for(thread).clear(*io_descriptors);
            return reply(error);
        }
        io.size = message_for(thread).length();
        io.attached = message_for(thread).has_rights();
    } else if (description->is_seqpacket() && !io.size && event.number == 0) {
        // read(0) leaves the next record queued. recv(0) consumes it,
        // and write(0) sends an empty record just like send(0).
        return reply(0);
    }
    if (description->is_eventfd()) {
        if (args[2] < 8 || (io.write && args[2] != 8)) return reply(-22);
        if (io.write && copy(args[1], &io.data, 8, false) != 8) return reply(-14);
    }
    const auto result = transfer_io(binding, thread, io, copy);
    const bool block = result.action == thread_action::reply && result.value == -11 &&
                       !(description->flags & 0x800) && !(io.flags & 0x40);
    // A parked sender keeps its attachment references until transfer or
    // cancellation. On restart the syscall takes a new message snapshot.
    const bool signal = block && deadline_waits_available && next_signal(thread, thread.signal_mask).number;
    if (vectored && (!block || !deadline_waits_available || signal)) message_for(thread).clear(*io_descriptors);
    if (io_descriptors->backing_failed()) return fatal();
    if (!block)
        return result;
    if (!deadline_waits_available) return reply(-38);
    if (signal)
        return deliver_signal(binding, event, thread, copy, &interrupted, nullptr, 0, &io.number);
    // Checking readiness, retaining the description and submitting the park
    // are serialized by this broker. No peer can change readiness between them.
    if (!io_descriptors->pin(fd)) {
        if (vectored) message_for(thread).clear(*io_descriptors);
        return reply(-23);
    }
    thread.io = io;
    const auto parked = park_deadline(binding, event, thread, {ed::deadline_infinite, 0, 0, delay_kind::io});
    if (parked.action != thread_action::consumed && !drop_io_wait(thread, binding)) return fatal();
    return parked;
}
thread_result signal_wait_call(u64 binding, const ed::event& event, linux_thread& thread, target_copy copy) {
    if (!deadline_waits_available) return reply(-38);
    const auto* args = event.arguments;
    if (args[3] != sizeof(u64)) return reply(-22);
    deadline_wait wait{ed::deadline_infinite, 0, 0, delay_kind::signal_wait, 0, args[1]};
    if (copy(args[0], &wait.wanted, sizeof(wait.wanted), false) != sizeof(wait.wanted)) return reply(-14);
    if (wait.wanted >> 31) return reply(-95);
    wait.wanted &= ~unblockable_signals;
    if (args[2]) {
        const auto error = monotonic_deadline(copy, args[2], false, false, wait.deadline);
        if (error) return reply(error);
    }
    if (const auto result = take_waited_signal(thread, wait, copy)) return reply(result);
    if (args[2]) {
        const auto now = sdk::syscall(sys_clock_monotonic);
        if (now < 0) return reply(-5);
        if (wait.deadline <= static_cast<u64>(now)) return reply(wait.timeout_result());
    }
    if (next_signal(thread, thread.signal_mask).number) return reply(interrupted);
    return park_deadline(binding, event, thread, wait);
}
thread_result suspend_call(u64 binding, const ed::event& event, linux_thread& thread, target_copy copy) {
    if (!deadline_waits_available) return reply(-38);
    u64 requested = thread.signal_mask;
    if (event.number == 130) {
        if (event.arguments[1] != sizeof(requested)) return reply(-22);
        if (copy(event.arguments[0], &requested, sizeof(requested), false) != sizeof(requested))
            return reply(-14);
        requested &= ~unblockable_signals;
    }
    if (thread.signal_depth == signal_depth_limit) return reply(-11);
    // The single broker processes no other signal sends between replacing
    // the mask, checking pending queues and publishing the native wait.
    const deadline_wait wait{ed::deadline_infinite, 0, thread.signal_mask, delay_kind::suspend};
    thread.signal_mask = requested;
    if (next_signal(thread, requested).number) {
        thread.delay = wait;
        return reply(interrupted);
    }
    const auto result = park_deadline(binding, event, thread, wait);
    if (result.action == thread_action::consumed)
        reconsider_process_signal_targets(binding, thread.native_tid, &thread);
    else
        thread.signal_mask = wait.saved_mask;
    return result;
}
thread_result sleep_call(u64 binding, const ed::event& event, linux_thread& thread, target_copy copy) {
    if (!deadline_waits_available) return reply(-38);
    const bool clock = event.number == 230;
    const auto* args = event.arguments;
    if (clock && (args[0] > 1 || args[1] > 1)) return reply(-22);
    const bool absolute = clock && args[1];
    deadline_wait sleep{0, absolute ? 0 : args[clock ? 3 : 1]};
    const auto error = monotonic_deadline(copy, args[clock ? 2 : 0], absolute, clock && !args[0], sleep.deadline);
    if (error) return reply(error);
    if (next_signal(thread, thread.signal_mask).number) {
        const auto now = sdk::syscall(sys_clock_monotonic);
        if (now < 0) return reply(-5);
        if (sleep.deadline <= static_cast<u64>(now)) return reply(0);
        thread.delay = sleep;
        return reply(interrupted);
    }
    return park_deadline(binding, event, thread, sleep);
}
thread_result park_futex(u64 binding, const ed::event& event, linux_thread& thread, futex_wait wait) {
    ed::wait_seed seed{1, sizeof(seed), 0, wait.address, wait.deadline, wait.expected, 0, 0, -110, -14};
    auto request = ed::make_request(ed::operation::context_park, binding, event.token);
    request.buffer = reinterpret_cast<u64>(&seed);
    request.length = sizeof(seed);
    const auto result = ed::invoke(request);
    if (result) return reply(linux_error(result));
    thread.wait = wait;
    diagnostic("MWH_FUTEX_PARKED ", wait.address);
    return {thread_action::consumed, 0};
}
thread_result futex_wake_op(u64 binding, const ed::event& event, bool private_wait) {
    const auto* args = event.arguments;
    if (!word_updates_available) return reply(-38);
    if (args[4] & 3) return reply(-22);
    const linux_wake_op op(static_cast<u32>(args[5]));
    // Linux decodes the comparison after the update. An unknown comparison
    // still commits the new value, but wakes no waiters and reports ENOSYS.
    const bool valid_comparison = op.comparison <= 5;
    const u32 first = valid_comparison && !opposite_wait(args[0], private_wait) ? linux_wake_count(args[2]) : 0;
    const u32 second = valid_comparison && !opposite_wait(args[4], private_wait) ? linux_wake_count(args[3]) : 0;
    ed::update_seed seed{1, sizeof(seed), 0, args[0], args[4], 0, 0, first, 0};
    auto request = ed::make_request(ed::operation::word_update_wake, binding, event.token);
    request.buffer = reinterpret_cast<u64>(&seed);
    request.length = sizeof(seed);
    for (u32 attempt = 0; attempt < 32; ++attempt) {
        const auto old = atomic_word(binding, event.token, seed.second, ed::word_load);
        if (old < 0) return reply(linux_error(old));
        seed.expected = static_cast<u32>(old);
        if (!op.update(seed.expected, seed.desired)) return reply(-38);
        seed.second_count = op.matches(static_cast<i32>(seed.expected)) ? second : 0;
        const auto result = ed::invoke(request);
        if (result == static_cast<i64>(ed::result::again)) continue;
        if (result < 0) return reply(linux_error(result));
        return reply(valid_comparison ? result : -38);
    }
    return reply(-11);
}
thread_result futex_call(u64 binding, const ed::event& event, linux_thread& thread, target_copy copy) {
    const auto* args = event.arguments;
    if (args[0] & 3) return reply(-22);
    if (args[1] & ~u64{0x1ff}) return reply(-38);
    const u32 operation = static_cast<u32>(args[1]) & 0x7f;
    const bool private_wait = (args[1] & 0x80) != 0;
    const bool realtime = (args[1] & 0x100) != 0;
    if (operation == 5) return realtime ? reply(-38) : futex_wake_op(binding, event, private_wait);
    if (operation == 1 || operation == 10) {
        if (realtime) return reply(-38);
        // All supported waits currently have MATCH_ANY, so every nonzero
        // WAKE_BITSET mask intersects every eligible waiter.
        if (operation == 10 && !static_cast<u32>(args[5])) return reply(-22);
        return reply(linux_error(wake_futex(binding, event.token, args[0], linux_wake_count(args[2]), private_wait)));
    }
    if (operation != 0 && operation != 9) return reply(-38);
    if (operation == 0 && realtime) return reply(-38);
    if (operation == 9 && static_cast<u32>(args[5]) != 0xffffffffu)
        return reply(static_cast<u32>(args[5]) ? -95 : -22);
    if (opposite_wait(args[0], private_wait)) {
        const auto value = atomic_word(binding, event.token, args[0], ed::word_load);
        if (value < 0) return reply(linux_error(value));
        return reply(-95);
    }
    u64 deadline = ed::deadline_infinite;
    if (args[3]) {
        const auto error = monotonic_deadline(copy, args[3], operation == 9, realtime, deadline);
        if (error) return reply(error);
    }
    if (signal_frames_available && next_signal(thread, thread.signal_mask).number) {
        const auto current = atomic_word(binding, event.token, args[0], ed::word_load);
        if (current < 0) return reply(linux_error(current));
        if (static_cast<u32>(current) != static_cast<u32>(args[2])) return reply(-11);
        if (deadline != ed::deadline_infinite) {
            const auto now = sdk::syscall(sys_clock_monotonic);
            if (now < 0) return reply(-5);
            if (deadline <= static_cast<u64>(now)) return reply(-110);
        }
        return reply(interrupted);
    }
    return park_futex(binding, event, thread, {args[0], deadline, static_cast<u32>(args[2]), private_wait});
}
bool offset_address(u64 entry, i64 offset, u64& address) {
    if (offset >= 0) {
        if (static_cast<u64>(offset) > ~u64{0} - entry) return false;
        address = entry + static_cast<u64>(offset);
    } else {
        const u64 magnitude = u64{0} - static_cast<u64>(offset);
        if (entry < magnitude) return false;
        address = entry - magnitude;
    }
    return !(address & 3);
}
void robust_word(u64 binding, u64 token, u64 entry, i64 offset, u32 tid, bool pending = false) {
    u64 address = 0;
    if (!entry || !offset_address(entry, offset, address)) return;
    auto old = atomic_word(binding, token, address, ed::word_load);
    // User memory may keep changing. Match Linux's best-effort bounded exit
    // cleanup and preserve a word whose owner changed to another thread.
    for (u32 attempt = 0; old >= 0 && attempt < 32; ++attempt) {
        const u32 value = static_cast<u32>(old);
        // An exiting owner may have cleared the lock but not yet executed its
        // wake. list_op_pending identifies that interrupted unlock window.
        if (pending && !(value & 0x3fffffffu)) {
            (void)wake_futex(binding, token, address, 1, false);
            return;
        }
        if ((value & 0x3fffffffu) != tid) return;
        const u32 replacement = (value & 0x80000000u) | 0x40000000u;
        const auto exchanged = atomic_word(binding, token, address, ed::word_compare_exchange,
                                            replacement, value);
        if (exchanged == old) {
            if (value & 0x80000000u) (void)wake_futex(binding, token, address, 1, false);
            return;
        }
        old = exchanged;
    }
}
void robust_exit(u64 binding, const ed::event& event, const linux_thread& thread, target_copy copy) {
    if (!thread.robust_head) return;
    struct robust_head { u64 next; i64 offset; u64 pending; } head{};
    if (copy(thread.robust_head, &head, sizeof(head), false) != sizeof(head)) return;
    u64 entry = head.next;
    for (u32 visited = 0; visited < 2048; ++visited) {
        const u64 address = entry & ~u64{1};
        if (!address || address == thread.robust_head) break;
        u64 next = 0;
        if (copy(address, &next, sizeof(next), false) != sizeof(next)) break;
        if (!(entry & 1) && address != (head.pending & ~u64{1}))
            robust_word(binding, event.token, address, head.offset, thread.tid);
        entry = next;
    }
    // list_op_pending covers death between ownership publication and linking.
    if (!(head.pending & 1))
        robust_word(binding, event.token, head.pending, head.offset, thread.tid, true);
}
thread_result finish_context(u64 binding, const ed::event& event, linux_thread& thread, target_copy copy) {
    robust_exit(binding, event, thread, copy);
    if (thread.clear_tid) {
        // Invalid user pointers do not prevent normal thread exit on Linux.
        if (atomic_word(binding, event.token, thread.clear_tid, ed::word_exchange, 0) >= 0) {
            const auto count = wake_futex(binding, event.token, thread.clear_tid, 1, false);
            diagnostic("MWH_CLEAR_TID_ADDRESS ", thread.clear_tid);
            diagnostic("MWH_CLEAR_TID_WAKE ", count);
        }
    }
    auto request = ed::make_request(threads.index ? ed::operation::complete : ed::operation::context_finish,
                                    binding, event.token);
    if (threads.index) request.flags = ed::complete_exit;
    request.value = static_cast<u64>(static_cast<i64>(static_cast<i32>(event.arguments[0])));
    if (ed::invoke(request)) return fatal();
    const auto native_tid = thread.native_tid;
    thread = {};
    reconsider_process_signal_targets(binding, native_tid, nullptr);
    return {thread_action::consumed, 0};
}
} // namespace

void select_linux_process(u32 index, bool has_children) {
    threads.index = index;
    group = &groups[index];
    group->has_children = has_children;
}
i64 prepare_linux_process(const ed::event& event, bool spawn) {
    // Forking requires a quiescent leader and the default SIGCHLD policy.
    // No user handler may observe the temporary CHILD_SETTID publication.
    if (threads.index || threads[0].native_tid != event.target_tid || threads[0].signal_depth ||
        group->actions[16].handler || (group->actions[16].flags & 2) ||
        (!spawn && (threads[0].signal_mask & signal_bit(17)))) return -95;
    for (const auto& thread : threads)
        if (&thread != &threads[0] && thread.native_tid) return -95;
    return next_tid <= 0x3fffffff ? static_cast<i64>(next_tid) : -11;
}
void inherit_linux_process(u32 index, u64 binding, u64 clear_tid) {
    auto& child = groups[index];
    child = {};
    child.binding = binding;
    child.pid = next_tid++;
    for (u32 i = 0; i < 64; ++i) child.actions[i] = group->actions[i];
    auto& primary = thread_range{index}[0];
    primary = {};
    primary.tid = child.pid;
    primary.clear_tid = clear_tid;
    primary.thread_pointer = threads[0].thread_pointer;
    primary.signal_mask = threads[0].signal_mask;
    primary.alternate = threads[0].alternate;
}
bool linux_can_replace(const ed::event& event) {
    if (threads[0].native_tid != event.target_tid || threads[0].signal_depth) return false;
    for (const auto& peer : threads)
        if (&peer != &threads[0] && peer.native_tid) return false;
    return true;
}
void linux_image_replaced() {
    // Pending signals and the current mask stay with the same task. No
    // signal restorer, stack, robust pointer or TLS address survives exec.
    auto& primary = threads[0];
    const auto tid = primary.native_tid;
    const auto mask = primary.signal_mask;
    const auto pending = primary.pending_signals;
    primary = {};
    primary.native_tid = tid;
    primary.tid = group->pid;
    primary.signal_mask = mask;
    primary.pending_signals = pending;
    primary.alternate = disabled_stack;
    for (u32 i = 0; i < 64; ++i) {
        auto& action = group->actions[i];
        action = {action.handler == 1 ? u64{1} : u64{0}, 0, 0, 0};
        group->targets[i] = 0;
    }
    subscriptions.prune();
}
u32 linux_exit_signal() { return group->exit_signal; }

void configure_linux_word_updates(bool available) { word_updates_available = available; }
void configure_linux_descriptors(linux_descriptors* table) { io_descriptors = table; }
bool service_linux_deadlines(u64 binding, u64& next_deadline) {
    next_deadline = ed::deadline_infinite;
    if (!group->binding) return true;
    if (binding != group->binding) return false;
    i64 now = -1;
    for (auto& thread : threads) {
        auto& wait = thread.delay;
        if (!wait.broker_timeout() || wait.expiry_requested || wait.deadline == ed::deadline_infinite)
            continue;
        if (now < 0) {
            now = sdk::syscall(sys_clock_monotonic);
            if (now < 0) return false;
        }
        if (wait.deadline > static_cast<u64>(now)) {
            if (wait.deadline < next_deadline) next_deadline = wait.deadline;
            continue;
        }
        // Readiness or a signal may already own this capture. Only the
        // interrupt event decides the result and writes target memory.
        const auto result = request_signal_interrupt(binding, thread.native_tid);
        if (result && result != static_cast<i64>(ed::result::stale)) return false;
        wait.expiry_requested = true;
    }
    return true;
}
bool notify_linux_display(u64 binding, const linux_description& peer, bool input, bool output) {
    if (input) subscriptions.socket_changed(peer, true);
    if (output) subscriptions.socket_changed(peer, false);
    return notify_linux_pollers(binding);
}
bool notify_linux_pollers(u64 binding, u64 except_tid, bool shared_io) {
    if (!io_descriptors || binding != group->binding) return false;
    subscriptions.prune();
    for (const auto& peer : threads) {
        if (!peer.native_tid || peer.native_tid == except_tid) continue;
        if (peer.delay.kind == delay_kind::io) {
            if (!peer.io.description || (!shared_io && !peer.io.description->is_socket() && !peer.io.description->is_pipe()) ||
                !peer.io.ready()) continue;
        } else if (peer.delay.kind == delay_kind::poll) {
            if (!poll_for(peer).ready(*io_descriptors, subscriptions)) continue;
        } else if (peer.delay.kind == delay_kind::epoll) {
            const auto* queue = peer.epoll.queue;
            if (!queue) return false;
            if (!subscriptions.ready(*queue)) {
                // A native timeout may already have returned while the
                // application is computing. Once no FD remains, ask for a
                // capture to retire the orphan. A clock sample by itself
                // never releases a queue that an earlier capture can own.
                if (queue->references != queue->pins || peer.delay.deadline == ed::deadline_infinite)
                    continue;
                const auto now = sdk::syscall(sys_clock_monotonic);
                if (now < 0 || static_cast<u64>(now) < peer.delay.deadline) continue;
            }
        } else continue;
        const auto result = request_signal_interrupt(binding, peer.native_tid);
        if (result && !(shared_io && result == static_cast<i64>(ed::result::stale))) return false;
    }
    return true;
}
bool release_linux_io_waits() {
    bool released = true;
    for (auto& thread : threads) {
        if (thread.epoll.queue) {
            if (!drop_epoll_wait(thread)) released = false;
            thread.delay = {};
        }
        if (thread.delay.kind == delay_kind::poll) {
            poll_for(thread).clear();
            thread.delay = {};
        }
        if (!thread.io.description) continue;
        thread.delay = {};
        if (!drop_io_wait(thread)) released = false;
    }
    // Watches are keyed by the shared description identity. Closing one
    // table must leave the other processes' queues intact.
    if (!threads.index) {
        subscriptions.clear();
        io_descriptors = nullptr;
    }
    return released;
}

void configure_linux_signal_frames(bool available, bool interrupt_available, bool deadlines_available) {
    signal_frames_available = available;
    signal_interrupts_available = available && interrupt_available;
    deadline_waits_available = signal_interrupts_available && deadlines_available;
}

thread_result linux_signal_on_reply(u64 binding, const ed::event& event, target_copy copy, i64 value) {
    if (!signal_frames_available) return {thread_action::unhandled, 0};
    auto* thread = find_thread(event.target_tid);
    if (binding != group->binding || !thread || !copy) return fatal();
    return deliver_signal(binding, event, *thread, copy, &value);
}

thread_result linux_signal_on_interrupt(u64 binding, const execution_domain::event& event,
                                        execution_domain::event_kind kind, target_copy copy) {
    const bool running = kind == ed::event_kind::running;
    const bool sleeping = deadline_waits_available && kind == ed::event_kind::deadline_wait;
    if (!signal_interrupts_available || (!running && !sleeping && kind != ed::event_kind::word_wait) ||
        binding != group->binding || event.binding != binding || !event.token || !copy) return fatal();
    auto* thread = find_thread(event.target_tid);
    if (!thread || (sleeping && !thread->delay.deadline) ||
        (kind == ed::event_kind::word_wait && !thread->wait.address)) return fatal();
    // A capture is either a new run-boundary event or owns the single
    // terminal decision of the former wait. Both release the broker's key.
    const auto wait = thread->wait;
    const auto delay = thread->delay;
    thread->wait = {};
    i64 taken = 0;
    const bool polling = delay.kind == delay_kind::poll;
    if (polling) {
        if (!io_descriptors || (!running && !sleeping)) return fatal();
        // Only an interrupted park owns the caller's output array. A running
        // capture after timeout must leave both that array and RAX alone.
        if (sleeping && poll_for(*thread).ready(*io_descriptors, subscriptions))
            taken = poll_for(*thread).publish(*io_descriptors, subscriptions, copy);
    }
    const bool epolling = delay.kind == delay_kind::epoll;
    if (epolling) {
        const auto& operation = thread->epoll;
        if (!operation.queue || (!running && !sleeping)) return fatal();
        if (sleeping) taken = subscriptions.collect(*operation.queue, operation.output, operation.maximum, copy);
    }
    const bool io_wait = delay.kind == delay_kind::io;
    bool io_complete = false;
    if (io_wait) {
        // Infinite I/O waits have no independent timeout result. A captured
        // operation keeps the original description even after FD reuse.
        if (!sleeping || !thread->io.description) return fatal();
        const auto transfer = transfer_io(binding, *thread, thread->io, copy);
        if (transfer.action != thread_action::reply) return fatal();
        // Zero is a successful EOF, including when a signal arrives with it.
        io_complete = transfer.value != -11;
        if (io_complete) taken = transfer.value;
    }
    if (delay.collecting()) {
        thread->delay = {};
        // Only a claimed deadline owns this wait. A running capture means
        // timeout already won, so any late blocked signal must stay pending.
        if (sleeping) taken = take_waited_signal(*thread, delay, copy);
        if (running || taken) reconsider_process_signal_targets(binding, thread->native_tid, thread);
    }
    bool timed_out = false;
    if (delay.broker_timeout()) {
        // The kernel never directly resumes a managed deadline. Data that
        // is available at capture wins, then expiry, then a caught signal.
        if (!sleeping) return fatal();
        if (!taken && delay.deadline != ed::deadline_infinite) {
            const auto now = sdk::syscall(sys_clock_monotonic);
            if (now < 0) return fatal();
            timed_out = static_cast<u64>(now) >= delay.deadline;
        }
        if (!taken && !timed_out && !next_signal(*thread, thread->signal_mask).number) {
            // A signal was ignored or a competing waiter already consumed
            // the event. Leave the mask and output snapshot in force.
            const auto retry = park_deadline(binding, event, *thread, delay);
            if (retry.action != thread_action::reply) return retry;
            taken = retry.value;
        }
        if (delay.temporary_mask && (taken || timed_out)) {
            thread->signal_mask = delay.saved_mask;
            thread->delay = {};
            reconsider_process_signal_targets(binding, thread->native_tid, thread);
        }
        if (delay.remainder) (void)copy_remaining(delay, copy);
    }
    const bool complete_wait = io_complete || taken != 0 || timed_out;
    const i64 result = complete_wait ? taken : interrupted;
    // Keep the syscall number for SA_RESTART, never a borrowed description
    // across release. A completed or interrupted operation must release its
    // attachments before complete/context_restore can resume the target.
    const u64 io_number = thread->io.number;
    const bool socket = io_wait && thread->io.description->is_socket();
    const bool pipe = io_wait && thread->io.description->is_pipe();
    if (io_wait) {
        const auto pending = next_signal(*thread, thread->signal_mask);
        const bool retiring = pending.number && !group->actions[pending.number - 1].handler;
        if ((io_complete || pending.number) && !drop_io_wait(*thread, retiring ? 0 : binding))
            return fatal();
    }
    const auto delivery = deliver_signal(binding, event, *thread, copy, running ? nullptr : &result,
                                         nullptr, 0, io_wait ? &io_number : nullptr);
    thread->delay = {};
    if (delivery.action == thread_action::fatal) return delivery;
    if (delivery.action == thread_action::unhandled) {
        // A mask or disposition may have changed since the request was made.
        auto complete = ed::make_request(ed::operation::complete, binding, event.token);
        if (running) {
            ed::frame_state snapshot{};
            if (!signal_state(ed::operation::context_snapshot, binding, event, snapshot))
                return signal_terminate(binding, event, signal_segv, "MWH_SIGNAL_BAD_FRAME ");
            complete.value = snapshot.rax;
        } else if (complete_wait) {
            complete.value = static_cast<u64>(taken);
        } else {
            const auto retry = sleeping ? park_deadline(binding, event, *thread, delay)
                                        : park_futex(binding, event, *thread, wait);
            if (retry.action != thread_action::reply) return retry;
            if (sleeping && delay.suspended()) {
                thread->signal_mask = delay.saved_mask;
                reconsider_process_signal_targets(binding, thread->native_tid, thread);
                const auto restored = deliver_signal(binding, event, *thread, copy, &retry.value);
                if (restored.action != thread_action::unhandled) return restored;
            }
            // A failed rearm also ends the operation. Successful parks
            // returned above and still own their original snapshot.
            if (io_wait && !drop_io_wait(*thread, binding)) return fatal();
            complete.value = static_cast<u64>(retry.value);
        }
        if (ed::invoke(complete)) return fatal();
    }
    const char* marker = running ? "MWH_SIGNAL_ASYNC_RUNNING " : "MWH_SIGNAL_ASYNC_WAIT ";
    if (sleeping) marker = delay.suspended() ? "MWH_SIGNAL_ASYNC_SUSPEND " : "MWH_SIGNAL_ASYNC_SLEEP ";
    if (sleeping && delay.collecting()) marker = "MWH_SIGWAIT_INTERRUPT ";
    if (polling) {
        poll_for(*thread).clear();
        if (sleeping)
            marker = taken ? "MWH_POLL_WAKE " : "MWH_POLL_INTERRUPT ";
    }
    if (epolling) {
        if (!drop_epoll_wait(*thread)) return fatal();
        if (sleeping)
            marker = taken ? "MWH_EPOLL_WAKE " : "MWH_EPOLL_INTERRUPT ";
    }
    if (io_wait) {
        if (pipe) marker = io_complete ? "MWH_PIPE_WAKE " : "MWH_PIPE_INTERRUPT ";
        else if (socket) marker = io_complete ? "MWH_SOCKET_WAKE " : "MWH_SOCKET_INTERRUPT ";
        else marker = io_complete ? "MWH_EVENTFD_WAKE " : "MWH_EVENTFD_INTERRUPT ";
    }
    // A losing waiter can hit its deadline when the rearm runs. That
    // completes the original call without delivering a signal.
    if (sleeping && !complete_wait && delivery.action == thread_action::unhandled && (polling || epolling || io_wait))
        marker = "MWH_IO_REARM_RESULT ";
    if (timed_out) marker = "MWH_PWAIT_TIMEOUT ";
    diagnostic(marker, thread->tid);
    return {thread_action::consumed, 0, delivery.retired};
}

thread_result linux_thread_call(u64 binding, const execution_domain::event& event, target_copy copy,
                                bool spawn_helper) {
    if (!group->binding) {
        group->binding = binding;
        threads[0].native_tid = event.target_tid;
        threads[0].tid = group->pid = 1;
        threads[0].alternate = disabled_stack;
    }
    if (binding != group->binding || !event.target_tid || !copy) return fatal();
    if (threads.index && !threads[0].native_tid) threads[0].native_tid = event.target_tid;
    auto* thread = find_thread(event.target_tid);
    if (!thread || thread->io.description) return fatal();
    // A syscall event after a park means a terminal decision already removed
    // its native wait. Until a new event, retain the conservative key claim.
    thread->wait = {};
    const bool expired_wait = thread->delay.collecting();
    if (thread->delay.kind == delay_kind::poll) poll_for(*thread).clear();
    if (thread->epoll.queue && !drop_epoll_wait(*thread)) return fatal();
    thread->delay = {};
    if (expired_wait) reconsider_process_signal_targets(binding, thread->native_tid, thread);
    // Even a refused first syscall must associate the child with its
    // native TID so the common signal and return path can deliver errno.
    if (spawn_helper && !spawn_helper_call(event.number)) return reply(-95);
    const auto* args = event.arguments;
    switch (event.number) {
    case 0: case 1: case 19: case 20: case 44: case 45: case 46: case 47:
        return io_call(binding, event, *thread, copy);
    case 22: case 293:
        if (!io_descriptors) return reply(-38);
        return reply(io_descriptors->pipe(event.number == 293 ? static_cast<u32>(args[1]) : 0, args[0], copy));
    case 48: {
        auto* endpoint = io_descriptors ? io_descriptors->get(static_cast<u32>(args[0])) : nullptr;
        if (!endpoint) return reply(-9);
        const auto result = endpoint->shutdown(static_cast<u32>(args[1]));
        if (!result && !notify_linux_pollers(binding, thread->native_tid)) return fatal();
        return reply(result);
    }
    case 53: {
        if (!io_descriptors) return reply(-38);
        auto creator = instance_credentials;
        creator.pid = static_cast<i32>(group->pid);
        return reply(io_descriptors->socketpair(static_cast<u32>(args[0]), static_cast<u32>(args[1]),
                                                static_cast<u32>(args[2]), args[3], copy, creator));
    }
    case 7: case 271: return poll_call(binding, event, *thread, copy);
    case 213: case 232: case 233: case 281: case 291: case 441: return epoll_call(binding, event, *thread, copy);
    case 34: case 130: return suspend_call(binding, event, *thread, copy);
    case 35: case 230: return sleep_call(binding, event, *thread, copy);
    case 39: return reply(group->pid);
    case 110: return reply(threads.index ? 1 : 0);
    case 102: case 107: return reply(instance_credentials.uid);
    case 104: case 108: return reply(instance_credentials.gid);
    case 55: { // getsockopt(SOL_SOCKET, SO_PEERCRED)
        const auto* endpoint = io_descriptors ? io_descriptors->get(static_cast<u32>(args[0])) : nullptr;
        if (!endpoint) return reply(-9);
        if (!endpoint->is_socket()) return reply(-88);
        if (endpoint->is_display() || static_cast<u32>(args[1]) != 1 || static_cast<u32>(args[2]) != 17)
            return reply(-92);
        i32 length = 0;
        if (!args[4] || copy(args[4], &length, sizeof(length), false) != sizeof(length)) return reply(-14);
        if (length < 0) return reply(-22);
        auto peer = endpoint->socket_credentials();
        if (length > static_cast<i32>(sizeof(peer))) length = static_cast<i32>(sizeof(peer));
        if (length && (!args[3] || copy(args[3], &peer, static_cast<u32>(length), true) != length)) return reply(-14);
        return reply(copy(args[4], &length, sizeof(length), true) == sizeof(length) ? 0 : -14);
    }
    case 56:
        if (spawn_clone(event.number, args) || ((args[0] & 255) == 17 && !(args[0] & clone_vm)))
            return {thread_action::unhandled, 0};
        if (threads.index || group->has_children) return reply(-95);
        return clone_context(binding, event, *thread);
    case 60: return finish_context(binding, event, *thread, copy);
    case 62: case 200: case 234: return signal_send(binding, event, *thread);
    case 15: return signal_return(binding, event, *thread, copy);
    case 128: return signal_wait_call(binding, event, *thread, copy);
    case 131: return signal_altstack(binding, event, *thread, copy);
    case 127: {
        if (!signal_frames_available) return reply(-38);
        if (args[1] != sizeof(u64)) return reply(-22);
        u64 mask = (thread->pending_signals | group->pending) & thread->signal_mask;
        return reply(copy(args[0], &mask, sizeof(mask), true) == sizeof(mask) ? 0 : -14);
    }
    case 186: return reply(thread->tid);
    case 218:
        thread->clear_tid = args[0];
        return reply(thread->tid);
    case 158: {
        if (args[0] != 0x1002) return reply(-22);
        auto request = ed::make_request(ed::operation::thread_pointer, binding, event.token);
        request.address = args[1];
        const auto result = ed::invoke(request);
        if (result) return reply(linux_error(result));
        thread->thread_pointer = args[1];
        return reply(0);
    }
    case linux_futex: return futex_call(binding, event, *thread, copy);
    case 231: {
        auto request = ed::make_request(ed::operation::complete, binding, event.token);
        request.flags = ed::complete_exit;
        request.value = static_cast<u64>(static_cast<i64>(static_cast<i32>(args[0])));
        return ed::invoke(request) ? fatal() : thread_result{thread_action::consumed, 0};
    }
    case 273:
        if (args[1] != 24) return reply(-22);
        thread->robust_head = args[0];
        return reply(0);
    case 14: {
        if (args[3] != 8) return reply(-22);
        u64 requested = 0;
        if (args[1] && copy(args[1], &requested, sizeof(requested), false) != sizeof(requested))
            return reply(-14);
        if (args[1] && args[0] > 2) return reply(-22);
        if (args[2] && copy(args[2], &thread->signal_mask, sizeof(thread->signal_mask), true) !=
                           sizeof(thread->signal_mask)) return reply(-14);
        if (args[1]) {
            // The spawn helper blocks every signal across clone. Restoring
            // a pre-existing SIGCHLD block must still restore the other bits.
            if (group->has_children && args[0] != 1 &&
                (requested & ~thread->signal_mask & signal_bit(17))) return reply(-95);
            if (args[0] == 0) thread->signal_mask |= requested;
            else if (args[0] == 1) thread->signal_mask &= ~requested;
            else thread->signal_mask = requested;
            thread->signal_mask &= ~unblockable_signals;
            reconsider_process_signal_targets(binding, thread->native_tid, thread);
        }
        return reply(0);
    }
    case 13: {
        if (!args[0] || args[0] > 64 || args[3] != 8 ||
            (args[1] && (args[0] == 9 || args[0] == 19))) return reply(-22);
        signal_action requested{};
        if (args[1] && copy(args[1], &requested, sizeof(requested), false) != sizeof(requested))
            return reply(-14);
        if (args[1]) {
            // glibc can widen its signed sa_flags with bit 31 set.
            const auto flags = static_cast<u32>(requested.flags);
            const auto sign_extended = static_cast<u64>(static_cast<i64>(static_cast<i32>(flags)));
            if ((requested.flags != flags && requested.flags != sign_extended) || (flags & ~0xdc000007u))
                return reply(-22);
            if (group->has_children && args[0] == 17 && (requested.handler || (flags & 2))) return reply(-95);
            requested.flags = flags;
        }
        auto& previous = group->actions[args[0] - 1];
        if (args[2] && copy(args[2], &previous, sizeof(previous), true) != sizeof(previous)) return reply(-14);
        if (args[1]) {
            requested.mask &= ~unblockable_signals;
            previous = requested;
            const auto number = static_cast<u32>(args[0]);
            if (signal_ignored(number, requested)) {
                const u64 bit = signal_bit(number);
                group->pending &= ~bit;
                group->targets[number - 1] = 0;
                for (auto& peer : threads) peer.pending_signals &= ~bit;
            }
        }
        return reply(0);
    }
    case 228: {
        i64 nanoseconds = 0;
        if (args[0] == 0) nanoseconds = sdk::syscall(sys_clock_realtime);
        else if (args[0] == 1) nanoseconds = sdk::syscall(sys_clock_monotonic);
        else return reply(-22);
        if (nanoseconds < 0) return reply(-5);
        linux_timespec result{nanoseconds / 1000000000, nanoseconds % 1000000000};
        return reply(copy(args[1], &result, sizeof(result), true) == sizeof(result) ? 0 : -14);
    }
    default: return {thread_action::unhandled, 0};
    }
}
} // namespace xos::mwh
