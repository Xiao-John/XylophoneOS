// SPDX-License-Identifier: Apache-2.0
// Freestanding bridge to the existing authenticated terminal application client.
#include "sysdeps/xos/xos_terminal_runtime.h"
#include <xos/channel_io.hpp>
#include <xos/terminal_client.hpp>
#include <xos/thread_abi.hpp>
#include <errno.h>
#include <fcntl.h>

namespace {
xos::terminal::client terminal_session{}; // Constant initialization, before init_array.
xos_u32 terminal_lock;
// Epoch is published before an attempted send. A wait starting afterwards
// must not treat that query's eventual negative reply as a fresh observation.
// Keep the monotonic counter outside the client, whose close/fork resets state.
xos_u64 readiness_epoch, pending_epoch, cached_epoch;
long cached_readiness;
struct terminal_marker { xos_u64 magic; xos_u32 version, size; };
__attribute__((used, section(".xos.tty")))
const terminal_marker marker{xos::terminal_image_abi_magic, 1, sizeof(terminal_marker)};
static_assert(sizeof(marker) == 16);
static_assert(sizeof(xos_file_startup) == sizeof(xos::startup_info));
static_assert(sizeof(xos_file_startup_extension) == sizeof(xos::startup_extension));
static_assert(sizeof(xos_file_startup_descriptor) == sizeof(xos::startup_descriptor));
static_assert(sizeof(xos_terminal_mode) == sizeof(xos::terminal::mode));

long lock_terminal(xos_u64 deadline = xos::thread_deadline_infinite) {
    while (__atomic_exchange_n(&terminal_lock, 1, __ATOMIC_ACQUIRE) != 0) {
        const auto result = __xos_wait_word(&terminal_lock, 1, deadline);
        if (result == xos::thread_error_timeout) return -ETIMEDOUT;
        if (result != 0 && result != xos::thread_value_changed) return -EIO;
    }
    return 0;
}
void unlock_terminal() {
    __atomic_store_n(&terminal_lock, 0, __ATOMIC_RELEASE);
    (void)__xos_wake_word(&terminal_lock, 1);
}
long result_errno(xos::i64 result) {
    if (result >= 0) return static_cast<long>(result);
    switch (result) {
    case -1: return -EACCES;
    case -2: return -EINVAL;
    case -3: case -4: case -14: return -EAGAIN;
    case -5: case -17: return -ENOMEM;
    case -7: return -EPIPE;
    case -10: return -EPERM;
    case -11: case -12: return -EBUSY;
    case -13: return -ETIMEDOUT;
    case -16: return -EDEADLK;
    case -18: return -ENOTSUP;
    case xos::terminal::interrupted: return -EINTR;
    default: return -EIO;
    }
}
long settle_readiness(xos_u64 deadline) {
    cached_epoch = 0; // Ordinary operations can change input or terminal mode.
    const long result = result_errno(xos::terminal::settle_readiness(terminal_session, deadline));
    if (!terminal_session.readiness_sequence) pending_epoch = 0;
    return result;
}
template<class function> long exchange(function invoke, xos_u64 deadline = xos::thread_deadline_infinite) {
    const long locked = lock_terminal(deadline);
    if (locked < 0) return locked;
    const long settled = settle_readiness(deadline);
    const long result = settled ? settled : result_errno(invoke());
    unlock_terminal();
    return result;
}
}

extern "C" long __xos_terminal_restore(const xos_file_startup* startup) {
    return exchange([&] { return xos::terminal::connect_startup(terminal_session,
        reinterpret_cast<const xos::startup_info*>(startup)); });
}
extern "C" long __xos_terminal_close() {
    const long locked = lock_terminal();
    if (locked < 0) return locked;
    xos::terminal::close(terminal_session);
    pending_epoch = cached_epoch = 0;
    unlock_terminal();
    return 0;
}
extern "C" long __xos_terminal_fork_prepare(xos_u64 child_pid, xos_u64 deadline) {
    return exchange([&] {
        xos::channel_fork_pair pair{xos::channel_version, sizeof(pair), child_pid,
            terminal_session.send_handle, terminal_session.receive_handle, 0, 0};
        const auto derived = xos::sdk::channel_fork(pair);
        return derived == 0 ? xos::terminal::register_fork_until(terminal_session, pair, deadline) : derived;
    }, deadline);
}
extern "C" void __xos_terminal_fork_child() {
    const auto controller = terminal_session.controller_pid;
    const auto service = terminal_session.service_pid;
    terminal_session = {};
    pending_epoch = cached_epoch = 0;
    // Tokens belong to the parent. Reconnect to the child's registered pair.
    // A service loss after commit leaves later terminal I/O unavailable.
    (void)xos::terminal::connect(terminal_session, controller, service);
}
extern "C" long __xos_terminal_exec_begin(xos_u32 channels[2], xos_u64* sequence, xos_u64 deadline) {
    const long locked = lock_terminal(deadline);
    if (locked < 0) return locked;
    const long settled = settle_readiness(deadline);
    if (settled) { unlock_terminal(); return settled; }
    if (!terminal_session.send_handle || !terminal_session.receive_handle || !terminal_session.next_sequence) {
        unlock_terminal();
        return -EIO;
    }
    channels[0] = terminal_session.send_handle;
    channels[1] = terminal_session.receive_handle;
    *sequence = terminal_session.next_sequence;
    return 0;
}
extern "C" void __xos_terminal_exec_end() { unlock_terminal(); }
extern "C" long __xos_terminal_read(void* buffer, size_t length, unsigned int flags) {
    if ((flags & O_NONBLOCK) != 0) return -ENOTSUP;
    if (buffer == nullptr && length != 0) return -EFAULT;
    const auto amount = length > xos::terminal::data_bytes ? xos::terminal::data_bytes
        : static_cast<xos::u32>(length);
    return exchange([&] { return xos::terminal::read_mode(terminal_session, buffer, amount); });
}
extern "C" long __xos_terminal_write(const void* buffer, size_t length, unsigned int flags) {
    if ((flags & O_NONBLOCK) != 0) return -ENOTSUP;
    if (buffer == nullptr && length != 0) return -EFAULT;
    const auto amount = length > xos::terminal::data_bytes ? xos::terminal::data_bytes
        : static_cast<xos::u32>(length);
    return exchange([&] { return xos::terminal::write_until(terminal_session, buffer, amount,
        xos::thread_deadline_infinite); });
}
extern "C" long __xos_terminal_get_mode(xos_terminal_mode* output) {
    if (output == nullptr) return -EFAULT;
    xos::terminal::mode value{};
    const long result = exchange([&] { return xos::terminal::get_mode(terminal_session, value); });
    if (result == 0) *output = {value.iflag, value.oflag, value.cflag, value.lflag,
        value.ispeed, value.ospeed, value.vmin, value.vtime};
    return result;
}
extern "C" long __xos_terminal_set_mode(const xos_terminal_mode* input, unsigned int action) {
    if (input == nullptr) return -EFAULT;
    const xos::terminal::mode value{input->iflag, input->oflag, input->cflag, input->lflag,
        input->ispeed, input->ospeed, input->vmin, input->vtime};
    return exchange([&] { return xos::terminal::set_mode(terminal_session, value,
        static_cast<xos::terminal::mode_action>(action)); });
}
extern "C" long __xos_terminal_wait_readable(xos_u64 deadline) {
    // The session has one response channel. An existing exchange can be an
    // unbounded read, so it cannot hold up a readiness probe or yield a false
    // timeout. A busy session returns an error without sending a request.
    if (__atomic_exchange_n(&terminal_lock, 1, __ATOMIC_ACQUIRE) != 0) return -EBUSY;
    cached_epoch = 0;
    const long result = result_errno(xos::terminal::wait_readable(terminal_session, deadline));
    if (!terminal_session.readiness_sequence) pending_epoch = 0;
    unlock_terminal();
    return result;
}
extern "C" xos_u64 __xos_terminal_readiness_epoch() {
    return __atomic_load_n(&readiness_epoch, __ATOMIC_ACQUIRE);
}
extern "C" long __xos_terminal_poll_readable(xos_u64 floor, xos_u64* seen) {
    if (!seen) return -EFAULT;
    if (__atomic_exchange_n(&terminal_lock, 1, __ATOMIC_ACQUIRE) != 0) return -EAGAIN;
    long result = -EAGAIN;
    if (cached_epoch > floor && cached_epoch != *seen) {
        *seen = cached_epoch; result = cached_readiness;
    } else for (unsigned attempt = 0; attempt != 2; ++attempt) {
        if (!terminal_session.readiness_sequence) {
            const xos_u64 epoch = __xos_terminal_readiness_epoch();
            if (epoch == ~xos_u64{0}) { result = -EOVERFLOW; break; }
            pending_epoch = epoch + 1;
            __atomic_store_n(&readiness_epoch, pending_epoch, __ATOMIC_RELEASE);
        }
        xos::i64 ready = 0;
        const auto progress = xos::terminal::probe_readable(terminal_session, ready);
        if (progress) {
            result = result_errno(progress);
            if (!terminal_session.readiness_sequence) pending_epoch = 0;
            if (progress != xos::process_error_would_block) cached_epoch = 0;
            break;
        }
        cached_epoch = pending_epoch; pending_epoch = 0;
        cached_readiness = ready == xos::thread_error_timeout ? 0 : result_errno(ready);
        if (cached_epoch > floor && cached_epoch != *seen) {
            *seen = cached_epoch; result = cached_readiness; break;
        }
        // Drain an older wait's reply, then try one new query. This bounded
        // pass never waits for a channel and never issues two pending queries.
    }
    unlock_terminal();
    return result;
}
extern "C" long __xos_terminal_drain() {
    return exchange([] { return xos::terminal::drain(terminal_session); });
}
extern "C" long __xos_terminal_flush_input() {
    return exchange([] { return xos::terminal::flush_input(terminal_session); });
}
