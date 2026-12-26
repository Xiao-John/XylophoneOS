// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/thread_core.hpp>

namespace {
using namespace xos;
struct context { u32 token; u32 allowed; };
[[noreturn]] void fail(const char* check, i64 code = 0) {
    sdk::print("F23_PIPE_WAIT_FAIL "); sdk::print(check); sdk::print(" result=");
    sdk::signed_decimal(code); sdk::print("\n"); sdk::exit(1);
}
void need(bool ok, const char* check, i64 code = 0) { if (!ok) fail(check, code); }
u64 waiter(void* argument) {
    auto& state = *static_cast<context*>(argument);
    const i64 waited = sdk::syscall(sys_pipe_wait, state.token);
    need(waited == 0, "wake", waited);
    while (!__atomic_load_n(&state.allowed, __ATOMIC_ACQUIRE)) sdk::yield();
    char byte = 0;
    need(sdk::syscall(sys_pipe_read, state.token, reinterpret_cast<u64>(&byte), 1) == process_error_denied,
         "old_token_read_denied");
    need(sdk::syscall(sys_pipe_wait, state.token) == process_error_denied, "old_token_wait_denied");
    return 77;
}
void wait_until_blocked() {
    const u64 deadline = thread::clock() + 5'000'000'000ull;
    for (;;) {
        thread_stats value{};
        need(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&value)) == 0, "stats");
        if (value.waiting == 1) return;
        need(thread::clock() < deadline, "waiter_never_blocked");
        sdk::yield();
    }
}
}
extern "C" int xos_user_main(const xos::startup_info*) {
    need(thread::enable() == 0, "profile");
    for (unsigned round = 0; round < 3; ++round) {
        pipe_handles original{};
        need(sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&original)) == 0, "create_original");
        context state{original.read_token, 0};
        u64 tid = 0;
        need(thread::create(tid, waiter, &state, thread_stack_min) == 0, "thread_create");
        wait_until_blocked();
        need(sdk::syscall(sys_pipe_close, original.read_token) == 0 &&
             sdk::syscall(sys_pipe_close, original.write_token) == 0, "last_close");
        pipe_handles replacement{};
        need(sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&replacement)) == 0 &&
             replacement.read_token != original.read_token, "replacement");
        __atomic_store_n(&state.allowed, 1, __ATOMIC_RELEASE);
        u64 value = 0;
        need(thread::join(tid, value) == 0 && value == 77, "join");
        char input = 'R', output = 0;
        need(sdk::syscall(sys_pipe_write, replacement.write_token, reinterpret_cast<u64>(&input), 1) == 1 &&
             sdk::syscall(sys_pipe_read, replacement.read_token, reinterpret_cast<u64>(&output), 1) == 1 &&
             output == input, "replacement_unaffected");
        need(sdk::syscall(sys_pipe_close, replacement.read_token) == 0 &&
             sdk::syscall(sys_pipe_close, replacement.write_token) == 0, "replacement_close");
    }
    sdk::print("F23_PIPE_WAIT_REUSE_PASS\n");
    return 0;
}
