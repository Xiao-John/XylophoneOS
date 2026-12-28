// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// A private launcher admits two independent native children. The shell knows
// the application's exact process identity, and learns object IDs only via op25.
#include <xos/interactium_client.hpp>
#include <xos/interactium_control.hpp>

namespace {
using namespace xos;
using namespace xos::interactium;
constexpr const char* path = "/bin/mu2.elf";
u64 now() { return static_cast<u64>(sdk::syscall(sys_clock_monotonic)); }
u64 deadline() { return now() + 5000000000ull; }
void pause() { (void)sdk::syscall(sys_sleep_until, now() + 10000000); }
int failure(const char* where) {
    sdk::print("MU2_FAIL "); sdk::print(where); sdk::print("\n");
    return 1;
}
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

bool paint(client& app, u64 id, u32 color) {
    const frame_payload frame{1, 20, 20, 80, pixel_format::argb8888_premultiplied, 1600};
    const tile_payload tile{1, 0, 0, 20, 20, 0, 1600, 0};
    u32 pixels[400];
    for (auto& pixel : pixels) pixel = color;
    return !app.begin(id, frame, deadline()) && !app.tile(id, tile, pixels, sizeof(pixels), deadline()) &&
           !app.commit(id, 1, deadline());
}

int application() {
    client app;
    const auto caps = capability_close_event | capability_input_state;
    if (app.open_named(deadline(), capability_shell_windows | caps) ||
        app.capabilities() != caps) return failure("application_caps");
    u64 ids[2]{};
    if (app.create({30, 30, 20, 20, window_role::normal, 0, 0}, ids[0], deadline()) ||
        !paint(app, ids[0], 0xff228844) ||
        app.create({80, 30, 20, 20, window_role::normal, 0, 0}, ids[1], deadline()) ||
        !paint(app, ids[1], 0xff3344cc)) return failure("create");
    const manage_window_payload raw{sdk::pid(), 1, window_action::minimize, 0};
    if (app.status(message_type::manage_window, ids[0], &raw, sizeof(raw), deadline()) != -2)
        return failure("application_control");
    bool alt_down = false, alt_up = false, x_down = false, x_up = false, switched = false, cancelled = false;
    const u64 end = now() + 45000000000ull;
    while (now() < end) {
        for (u32 i = 0; i < 2; ++i) {
            if (!ids[i]) continue;
            input_state_reply poll{};
            if (app.input_state(ids[i], poll, deadline())) return failure("poll");
            if (!(poll.flags & input_present)) continue;
            const auto& event = poll.event;
            if (event.kind == input_kind::close) {
                if (!switched) return failure("early_close");
                if (!i && !cancelled) {
                    cancelled = true;
                    if (app.configure(ids[0], {2, 50, 30, 20, 20, flag_visible, 0}, deadline()))
                        return failure("cancel_close");
                } else {
                    if (i && ids[0]) return failure("close_target");
                    if (app.status(message_type::destroy_window, ids[i], nullptr, 0, deadline()))
                        return failure("destroy");
                    ids[i] = 0;
                    if (i) return 0;
                }
                continue;
            }
            const bool press = event.kind == input_kind::key_press;
            if (!press && event.kind != input_kind::key_release) continue;
            if (event.code == 15) return failure("tab_leaked");
            if (event.code == 56) {
                if (!i) return failure("alt_redirected");
                if (press) alt_down = true;
                else alt_up = true;
            }
            if (press && (event.code == 21 || event.code == 44)) {
                const bool minimized = event.code == 21;
                if (minimized != (i == 1)) return failure("focus_after_management");
                if (app.configure(ids[1], {3, minimized ? 90 : 100, 30, 20, 20, flag_visible, 0}, deadline()))
                    return failure("acknowledge_input");
            }
            if (event.code == 45) {
                if (i) return failure("x_redirected");
                if (press) x_down = true;
                else x_up = true;
            }
        }
        if (!switched && alt_down && alt_up && x_down && x_up) {
            if (app.configure(ids[0], {1, 40, 30, 20, 20, flag_visible, 0}, deadline()))
                return failure("switch_confirmation");
            switched = true;
        }
        pause();
    }
    return failure("application_timeout");
}

int shell(u64 pid, u64 generation) {
    client desktop;
    if (desktop.open_named(deadline(), capability_shell_windows) ||
        desktop.capabilities() != capability_shell_windows) return failure("desktop_caps");
    u64 background = 0;
    if (desktop.create({0, 0, 800, 600, window_role::desktop, 0, 0}, background, deadline()))
        return failure("desktop_create");
    application_windows_reply windows{};
    auto query = [&]() { return desktop.application_windows(pid, generation, windows, deadline()); };
    auto manage = [&](u64 id, window_action action) {
        return desktop.manage_window(id, pid, generation, action, deadline());
    };
    const u64 end = now() + 35000000000ull;
    while (now() < end && (query() != 0 || windows.count < 2)) pause();
    if (windows.count != 2 || windows.windows[0].x != 30 || windows.windows[1].x != 80 ||
        !(windows.windows[0].flags & window_accepts_close)) return failure("list");
    const u64 one = windows.windows[0].object, two = windows.windows[1].object;
    if (desktop.application_windows(pid, generation + 1, windows, deadline()) != -2 ||
        desktop.manage_window(one, pid, generation + 1, window_action::minimize, deadline()) != -2 ||
        manage(background, window_action::minimize) != -2 ||
        desktop.status(message_type::focus, one, nullptr, 0, deadline()) != -2)
        return failure("identity");
    if (manage(two, window_action::activate) || query() || !(windows.windows[1].flags & window_active))
        return failure("activate");
    sdk::print("MU2_READY alt_tab\n");
    while (now() < end && !query() && windows.count == 2 && windows.windows[0].x == 30) pause();
    if (windows.count != 2 || windows.windows[0].x != 40 || !(windows.windows[0].flags & window_active))
        return failure("alt_tab");
    if (manage(one, window_action::minimize) || query() ||
        windows.windows[0].flags != (window_minimized | window_accepts_close) ||
        manage(one, window_action::activate) != -2) return failure("minimize");
    sdk::print("MU2_MINIMIZED\n");
    // The runner checks scanout, then sends a key to the other app. Wait for
    // the native peer to acknowledge that input through its own geometry.
    while (now() < end && !query() && windows.count == 2 && windows.windows[1].x == 80) pause();
    if (windows.count != 2 || windows.windows[1].x != 90) return failure("minimized_input");
    if (manage(one, window_action::restore) || query() ||
        windows.windows[0].flags != (window_active | window_visible | window_accepts_close))
        return failure("restore");
    if (manage(one, window_action::request_close)) return failure("close_request");
    while (now() < end && !query() && windows.count == 2 && windows.windows[0].x == 40) pause();
    if (windows.count != 2 || windows.windows[0].x != 50) return failure("close_cancel");
    sdk::print("MU2_RESTORED close_cancelled\n");
    while (now() < end && !query() && windows.count == 2 && windows.windows[1].x == 90) pause();
    if (windows.count != 2 || windows.windows[1].x != 100) return failure("restored_input");
    if (manage(one, window_action::request_close)) return failure("second_close");
    while (now() < end && !query() && windows.count == 2) pause();
    if (windows.count != 1 || windows.windows[0].object != two ||
        manage(one, window_action::activate) != -2 || manage(two, window_action::request_close))
        return failure("stale_target");
    sdk::print("MU2_SHELL_PASS\n");
    return 0;
}

int launcher() {
    desktop_controller controller;
    if (controller.adopt_launcher()) return failure("adopt");
    sdk::spawn_options options{};
    desktop_launch child{controller};
    child.install(options);
    const char* args[]{path, "app"};
    const auto app = sdk::spawn_file_options(path, 2, args, options);
    child.finish(app);
    if (app <= 0) return failure("spawn_app");
    desktop_launch desktop{controller, control_wire::client_role::desktop};
    sdk::spawn_options desktop_options{};
    desktop.install(desktop_options);
    char pid[24], generation[24];
    const char* desktop_args[]{path, "desktop", decimal(pid, child.pid), decimal(generation, child.generation)};
    const auto shell_pid = sdk::spawn_file_options(path, 4, desktop_args, desktop_options);
    desktop.finish(shell_pid);
    process_status status{};
    const bool shell_ok = shell_pid > 0 && !sdk::wait(desktop.pid, status) &&
        status.outcome == process_outcome::exited && !status.code;
    if (!shell_ok) (void)sdk::syscall(10, child.pid);
    const bool app_ok = !sdk::wait(child.pid, status) && status.outcome == process_outcome::exited && !status.code;
    if (desktop.pid) (void)controller.revoke(desktop.pid, desktop.generation);
    (void)controller.revoke(child.pid, child.generation);
    if (!shell_ok || !app_ok) return failure("children");
    sdk::print("MU2_NATIVE_PASS\n");
    return 0;
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    const auto args = reinterpret_cast<const char* const*>(startup->argv);
    if (startup->argc == 1) return launcher();
    if (startup->argc == 2 && xos::sdk::equal(args[1], "app")) return application();
    if (startup->argc == 4 && xos::sdk::equal(args[1], "desktop")) return shell(number(args[2]), number(args[3]));
    return failure("arguments");
}
