// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Link only into the test launcher. The broker at /bin/mwh remains the stock ELF.
#include <xos/interactium_client.hpp>
#include <xos/interactium_control.hpp>

namespace {
using namespace xos;
using namespace xos::interactium;
u64 shell_pid;
u64 now() { return static_cast<u64>(sdk::syscall(sys_clock_monotonic)); }
u64 deadline() { return now() + 5000000000ull; }
const char* decimal(char (&buffer)[24], u64 value) {
    auto* end = buffer + sizeof(buffer);
    *--end = 0;
    do { *--end = char('0' + value % 10); value /= 10; } while (value);
    return end;
}
u64 number(const char* digits) {
    u64 value = 0;
    for (; *digits; ++digits) {
        if (*digits < '0' || *digits > '9' || value > (~u64{0} - 9) / 10) return 0;
        value = value * 10 + u64(*digits - '0');
    }
    return value;
}
int shell(u64 pid, u64 generation) {
    client desktop;
    u64 background = 0, object = 0;
    if (!pid || !generation || desktop.open_named(deadline(), capability_shell_windows) ||
        desktop.capabilities() != capability_shell_windows ||
        desktop.create({0, 0, 800, 600, window_role::desktop, 0, 0}, background, deadline())) return 31;
    const auto end = now() + 90000000000ull;
    for (int i = 0; i < 2; ++i) {
        for (;;) {
            if (now() > end) return 32;
            application_windows_reply list{};
            if (!desktop.application_windows(pid, generation, list, deadline()) && list.count == 1 &&
                list.windows[0].x == (i ? 100 : 72)) {
                if (!(list.windows[0].flags & window_accepts_close) ||
                    (i && object != list.windows[0].object)) return 33;
                object = list.windows[0].object;
                break;
            }
            (void)sdk::syscall(sys_sleep_until, now() + 10000000);
        }
        if (desktop.manage_window(object, pid, generation, window_action::request_close, deadline())) return 34;
    }
    return 0;
}
}
#define SPAWN "_ZN3xos3sdk18spawn_file_optionsEPKcjPKS2_RKNS0_13spawn_optionsE"
extern "C" i64 spawn_real(const char*, u32, const char* const*, const sdk::spawn_options&) asm("__real_" SPAWN);
extern "C" i64 spawn_wrap(const char*, u32, const char* const*, const sdk::spawn_options&) asm("__wrap_" SPAWN);

extern "C" i64 spawn_wrap(const char* path, u32 argc, const char* const* argv, const sdk::spawn_options& options) {
    const i64 result = spawn_real(path, argc, argv, options);
    if (result <= 0 || options.prepare_child != desktop_launch::prepare || argc != 2 ||
        !sdk::equal(argv[1], "--broker")) return result;
    auto& broker = *static_cast<desktop_launch*>(options.prepare_context);
    desktop_launch desktop{broker.controller, control_wire::client_role::desktop};
    sdk::spawn_options opts{};
    desktop.install(opts);
    char pid[24], generation[24];
    const char* args[]{"/bin/manager", "desktop", decimal(pid, broker.pid), decimal(generation, broker.generation)};
    const i64 child = spawn_real(args[0], 4, args, opts);
    desktop.finish(child);
    if (child > 0) shell_pid = desktop.pid;
    else sdk::print("MWH_SHELL_LAUNCH_FAILED\n");
    return result;
}

extern "C" int __real_xos_user_main(const startup_info*);
extern "C" int __wrap_xos_user_main(const startup_info* start) {
    const auto args = reinterpret_cast<const char* const*>(start->argv);
    if (start->argc == 4 && sdk::equal(args[1], "desktop")) return shell(number(args[2]), number(args[3]));
    const int result = __real_xos_user_main(start);
    process_status status{};
    if (!shell_pid || sdk::wait(shell_pid, status) || status.outcome != process_outcome::exited || status.code) return 35;
    if (!result) sdk::print("MWH_CLOSE_MANAGER_PASS\n");
    return result;
}
