// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "window.hpp"

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace xos;
    if (!startup->argc) return 1;
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    const bool notes = sdk::equal(argv[0], "/usr/bin/notes.elf");
    if (notes ? (startup->argc != 2 || !sdk::equal(argv[1], "--windowed")) : startup->argc != 1) return 1;
    channel_info channel{};
    if (sdk::channel_get(0, channel) != thread_error_not_found) return 2;
    interactium::client client;
    u64 window = 0;
    if (mu1_fixture::open_window(client, window)) { sdk::print("MU1_FIXTURE_APP_WINDOW_FAILED\n"); return 3; }
    sdk::print("MU1_FIXTURE_APP_WINDOW "); sdk::print(argv[0]); sdk::print("\n");
    ipc_channel probe{};
    if (sdk::ipc_name_connect("mu1.fixture.gate", probe)) return 4;
    const auto receive = [&]() {
        u8 token = 0;
        return sdk::ipc_wait_until(probe.receive, ipc_wait_mode::receive, mu1_fixture::now() + 5000000000ULL) == 0 &&
               sdk::ipc_recv(probe.receive, &token, sizeof(token)) == sizeof(token) && token == 1;
    };
    if (!receive()) return 5;
    // A successful configure round trip after the fourth launch is refused
    // shows the existing clients are still able to use their own windows.
    if (client.configure(window, {0, 48, 48, 64, 64, interactium::flag_visible, 0},
                         mu1_fixture::now() + 5000000000ULL)) return 6;
    const u8 ack = 1;
    if (sdk::ipc_send(probe.send, &ack, sizeof(ack))) return 8;
    if (notes) {
        if (!receive()) return 9;
#ifdef XOS_MU1_FIXTURE_FAULT
        __builtin_trap();
#else
        return 7;
#endif
    }
    // A second round trip proves this application still services its window
    // after the sibling's terminal event has reached the desktop.
    if (!receive() ||
        client.configure(window, {0, 56, 56, 64, 64, interactium::flag_visible, 0},
                         mu1_fixture::now() + 5000000000ULL) ||
        sdk::ipc_send(probe.send, &ack, sizeof(ack))) return 10;
    (void)sdk::syscall(sys_sleep_until, mu1_fixture::now() + 60000000000ULL);
    return 6;
}
