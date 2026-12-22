// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Embedded, hash-bound child for high-arena guard and forced process teardown.
// Workers use the native mechanism-only runtime; no ordinary libc concurrency.
#include <xos/thread_core.hpp>
using namespace xos;
namespace {
u32 ready, gate;
bool guard_mode;
[[noreturn]] void fail() { sdk::print("CAPACITY_FAIL extended_child\n"); sdk::exit(93); }
u64 worker(void* argument) {
    thread_info info{};
    if (thread::info(info) || info.stack_bottom < thread_extended_arena_begin ||
        info.stack_top > thread_extended_arena_end) fail();
    __atomic_add_fetch(&ready, 1u, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&gate, __ATOMIC_ACQUIRE)) {
        const auto result = thread::wait(&gate, 0);
        if (result != 0 && result != thread_value_changed) fail();
    }
    if (guard_mode && reinterpret_cast<u64>(argument) == 0)
        *reinterpret_cast<volatile u64*>(info.stack_bottom - 8) = 1;
    for (;;) sdk::yield();
}
}
extern "C" int xos_user_main(const startup_info* startup) {
    if (!startup || startup->argc != 2 || !startup->argv) fail();
    const auto* arguments = reinterpret_cast<const char* const*>(startup->argv);
    guard_mode = sdk::equal(arguments[1], "guard");
    if (!guard_mode && !sdk::equal(arguments[1], "cancel")) fail();
    if (thread::configure_extended(128)) fail();
    u64 ids[127]{};
    for (u64 index = 0; index < 127; ++index)
        if (thread::create(ids[index], worker, reinterpret_cast<void*>(index), thread_stack_min)) fail();
    while (__atomic_load_n(&ready, __ATOMIC_ACQUIRE) != 127) sdk::yield();
    if (guard_mode) {
        __atomic_store_n(&gate, 1u, __ATOMIC_RELEASE);
        (void)thread::wake(&gate, 128);
    }
    for (;;) sdk::yield();
}
