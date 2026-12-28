// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "xew_execution.hpp"
#include "xew_command.hpp"
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>

namespace xos::xew {
namespace {
struct streams {
    pipe_handles handles[3]{};
    static void release(u32& token) {
        if (token) (void)sdk::syscall(sys_pipe_close, token);
        token = 0;
    }
    ~streams() {
        for (auto& pipe : handles) {
            release(pipe.read_token);
            release(pipe.write_token);
        }
    }
    bool prepare(sdk::spawn_options& options, bool has_input) {
        for (auto& pipe : handles)
            if (sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&pipe))) return false;
        if (!has_input) release(handles[0].write_token);
        options.stdio[0] = handles[0].read_token;
        options.stdio[1] = handles[1].write_token;
        options.stdio[2] = handles[2].write_token;
        return true;
    }
    void started() {
        release(handles[0].read_token);
        release(handles[1].write_token);
        release(handles[2].write_token);
    }
    bool feed(command& request, bool& progress) {
        auto& token = handles[0].write_token;
        if (!token) return true;
        const i64 n = sdk::syscall(sys_pipe_write, token, reinterpret_cast<u64>(request.input), request.input_bytes);
        if (n == process_error_would_block) return true;
        // The program is allowed to consume only a prefix or close fd 0.
        // Still collect its real output, wait status and Files sync.
        if (n == pipe_error_broken) { release(token); return true; }
        if (n <= 0 || static_cast<u64>(n) > request.input_bytes) return false;
        request.input += n;
        request.input_bytes -= static_cast<u32>(n);
        if (!request.input_bytes) release(token);
        progress = true;
        return true;
    }
};
u8 error_output[sizeof(response::bytes)];
u8 scratch[4096];

}

result execute(operation op, const u8* data, u32 length, response& out) {
    command request{};
    if (!request.parse(op, data, length)) return result::invalid;
    const auto& args = request.args;
    sdk::spawn_options options{};
    streams channels;
    if (!channels.prepare(options, request.input_bytes != 0)) return result::unavailable;
    const i64 child = sdk::spawn_file_options(args.path, args.count, args.values, options);
    if (child <= 0) return result::launch;
    channels.started();
    process_status status{};
    bool reaped = false, overflow = false;
    u32 written[2]{};
    const auto start = static_cast<u64>(sdk::syscall(sys_clock_monotonic));
    // Let a runnable child drain or fill a pipe before sleeping a full tick.
    // Only bytes transferred replenish the budget, never a blocked child.
    constexpr u32 retry_limit = 4;
    u32 retries = retry_limit;
    for (;;) {
        bool progress = false;
        // Advance all three bounded pipes once per round. A program may
        // fill stdout and stderr before making its first read from stdin.
        if (!reaped && !channels.feed(request, progress)) return result::io;
        // Drain both streams before waiting again, including after the child
        // exits. Keep draining after overflow so writers cannot deadlock.
        for (u32 index = 0; index < 2; ++index) {
            auto& token = channels.handles[index + 1].read_token;
            if (!token) continue;
            const i64 n = sdk::syscall(sys_pipe_read, token, reinterpret_cast<u64>(scratch), sizeof(scratch));
            if (n == process_error_would_block) continue;
            if (n < 0 || n > static_cast<i64>(sizeof(scratch))) return result::io;
            if (!n) { streams::release(token); continue; }
            progress = true;
            const auto count = static_cast<u32>(n);
            if (count > sizeof(out.bytes) - written[0] - written[1]) overflow = true;
            if (!overflow) {
                __builtin_memcpy((index ? error_output : out.bytes) + written[index], scratch, count);
                written[index] += count;
            }
        }
        if (!reaped) {
            const i64 wait = sdk::wait_flags(child, status, process_wait_nonblocking);
            if (wait != 0 && wait != process_error_would_block) return result::io;
            reaped = !wait;
        }
        if (reaped && !channels.handles[1].read_token && !channels.handles[2].read_token) break;
        const auto now = static_cast<u64>(sdk::syscall(sys_clock_monotonic));
        if (now - start >= 30'000'000'000ull) return result::timeout;
        if (progress) retries = retry_limit;
        else if (retries) { --retries; sdk::yield(); }
        else if (sdk::syscall(sys_sleep_until, now + thread_tick_ns) < 0) return result::io;
    }
    if (status.pid != static_cast<u64>(child)) return result::io;
    if (overflow) return result::overflow;
    __builtin_memcpy(out.bytes + written[0], error_output, written[1]);
    out.info = {result::ok, static_cast<u32>(status.outcome), status.code, status.pid, written[0], written[1]};
    return result::ok;
}
}
