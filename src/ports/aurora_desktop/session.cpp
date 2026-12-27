// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "session_channel.hpp"
#include "session_model.hpp"
#include "session_legacy.hpp"
#ifdef XOS_INSTALLED_CATALOG
#include "session_catalog.hpp"
#endif
#include <stdio.h>

// The installed controller selects its own build profile. Older SDK builds
// keep the legacy entry and reject --mu1 until supplied trusted image inputs.
#if __has_include(<mobius_session_pins.hpp>)
#include <mobius_session_pins.hpp>
#else
namespace mobius::pins {
constexpr xos::execution::image_receipt desktop{}, notes{}, clarke{}, studio{}, demo{};
}
#endif

namespace {
using namespace mobius::session;
struct app_entry {
    const char* id;
    const char* path;
    const xos::execution::image_receipt& receipt;
    const char* option = nullptr;
};
constexpr app_entry approved_apps[] = {
    {"xos.notes", "/usr/bin/notes.elf", mobius::pins::notes, "--windowed"},
    {"xos.clarke", "/usr/bin/clarke.elf", mobius::pins::clarke},
    {"xos.studio", "/bin/studio.elf", mobius::pins::studio},
    {"friends.qt_demo", "/usr/bin/qt_demo.elf", mobius::pins::demo},
};
// Pumpkin supplies no console routes to its verified launcher. Preserve each
// closed route when the loader builds a child, including after desktop login.
bool inherit_stdio(xos::sdk::spawn_options& options) {
    for (u32 fd = 0; fd < 3; ++fd) {
        const auto route = xos::sdk::syscall(xos::sys_process_stdio, 0, fd);
        if (route == xos::process_error_denied)
            options.stdio[fd] = -2;
        else if (route != 0 && route != 1) // 0 is a pipe, 1 is a console.
            return false;
    }
    return true;
}
struct backend {
    xos::interactium::desktop_controller& controller;
    const connection& desktop;
    u64 deadline = 0;
    struct preparation {
        xos::interactium::desktop_launch* admission;
        const connection& desktop;
        u64 until;
    };
    static i64 prepare(u64 child, void* context) {
        auto& p = *static_cast<preparation*>(context);
        const u64 now = clock_ns();
        if (!now || now >= p.until)
            return xos::thread_error_timeout;
        if (!p.desktop.live()) return xos::process_error_denied;
        const i64 result = xos::interactium::desktop_launch::prepare(child, p.admission);
        if (result)
            return result;
        const u64 after = clock_ns();
        if (!after || after >= p.until) return xos::thread_error_timeout;
        return p.desktop.live() ? 0 : xos::process_error_denied;
    }
    error launch(const char* app_id, u64& pid, u64& generation) {
        const app_entry* selected = nullptr;
        for (const auto& app : approved_apps)
            if (same_text(app.id, app_id))
                selected = &app;
        const char* args[8]{};
        u32 argc = 0;
        xos::execution::image_receipt receipt{};
        if (selected) {
            receipt = selected->receipt;
            args[argc++] = selected->path;
            if (selected->option) args[argc++] = selected->option;
        }
#ifdef XOS_INSTALLED_CATALOG
        char executable[257];
        if (!selected) {
            const auto* app = mobius::catalog::resolve(app_id, receipt.digest);
            if (!app) {
                ::printf("MU3_LAUNCH_REJECTED id=%s\n", app_id);
                return error::denied;
            }
            const auto n = ::snprintf(executable, sizeof(executable), "/%s", app->executable);
            if (n <= 0 || u32(n) >= sizeof(executable) || app->argc > 7) return error::denied;
            receipt.size = app->elf_bytes;
            args[argc++] = executable;
            for (u32 i = 0; i < app->argc; ++i) args[argc++] = app->arguments[i];
            ::printf("MU3_APPROVED id=%s revision=%u argc=%u\n", app_id, app->revision, argc);
        }
#endif
        if (!receipt.size) return error::not_found;
        xos::sdk::spawn_options options{};
        if (!inherit_stdio(options))
            return error::failed;
        xos::interactium::desktop_launch admission{controller};
        // Recheck deadline after file mapping, immediately before admission/start.
        options.extended_control_channels = true;
        preparation prep{&admission, desktop, deadline};
        options.prepare_child = prepare;
        options.prepare_context = &prep;
        const auto child = xos::execution::spawn_verified_file(args[0], argc, args, options, receipt);
        admission.finish(child);
        if (child < 0) {
            ::printf("MU1_LAUNCH_FAILED id=%s error=%lld\n", app_id, static_cast<long long>(child));
            if (child == xos::thread_error_timeout)
                return error::timeout;
            if (child == xos::process_error_denied)
                return error::denied;
            return error::failed;
        }
        pid = u64(child);
        generation = admission.generation;
        ::printf("MU1_APP_STARTED id=%s pid=%llu generation=%llu\n", app_id,
                 static_cast<unsigned long long>(pid), static_cast<unsigned long long>(generation));
        return error::ok;
    }
};
struct outbox {
    response frames[8]{};
    u32 begin = 0, count = 0;
    u64 stalled_since = 0;
    bool add(const response& r) {
        if (count == 8)
            return false;
        frames[(begin + count) % 8] = r;
        ++count;
        return true;
    }
    i64 flush(connection& channel) {
        if (!count)
            return 0;
        const auto frame = encode(frames[begin]);
        const auto rc = xos::sdk::ipc_send(channel.outgoing(), &frame, sizeof(frame));
        if (!rc) {
            begin = (begin + 1) % 8;
            --count;
            stalled_since = 0;
        }
        if (rc != xos::sdk::ipc_error_full)
            return rc;
        const auto now = clock_ns();
        if (!now)
            return xos::process_error_state;
        if (!stalled_since)
            stalled_since = now;
        return now - stalled_since >= request_ns ? xos::thread_error_timeout : 0;
    }
};
bool shutdown(xos::interactium::desktop_controller& controller, connection& channel, model& processes,
              u64 desktop_pid) {
    channel.close();
    u64 pids[app_capacity + 1]{};
    u32 count = 0;
    if (desktop_pid)
        pids[count++] = desktop_pid;
    for (u32 i = 0; i < app_capacity; ++i)
        if (const auto* item = processes.active(i))
            pids[count++] = item->pid;
    for (u32 i = 0; i < count; ++i)
        (void)xos::sdk::syscall(xos::sys_process_cancel, pids[i]);
    controller.close();
    const u64 until = clock_ns() + request_ns;
    for (;;) {
        bool pending = false;
        for (u32 i = 0; i < count; ++i) {
            if (!pids[i])
                continue;
            xos::process_status status{};
            const auto rc = xos::sdk::wait_flags(pids[i], status, xos::process_wait_nonblocking);
            if (!rc)
                pids[i] = 0;
            else if (rc == xos::process_error_would_block)
                pending = true;
            else {
                ::printf("MU1_REAP_FAILED error=%lld\n", static_cast<long long>(rc));
                return false;
            }
        }
        if (!pending) {
            ::printf("MU1_SESSION_REAPED children=%u\n", count);
            return true;
        }
        if (clock_ns() >= until) {
            ::printf("MU1_REAP_TIMEOUT\n");
            return false;
        }
        (void)xos::sdk::syscall(xos::sys_sleep_until, clock_ns() + 10000000ULL);
    }
}
// Destructing the desktop's client can close both endpoints before its
// exit record is available. Dispatch stops immediately on disconnect.
int finish_disconnected_desktop(u64& pid, bool ready) {
    const u64 until = clock_ns() + 500000000ULL;
    for (;;) {
        xos::process_status status{};
        const auto result = xos::sdk::wait_flags(pid, status, xos::process_wait_nonblocking);
        if (!result) {
            pid = 0;
            return ready && status.outcome == xos::process_outcome::exited && status.code == 0 ? 0 : 1;
        }
        const u64 now = clock_ns();
        if (result != xos::process_error_would_block || !now || now >= until) return 2;
        (void)xos::sdk::syscall(xos::sys_sleep_until, now + 10000000ULL);
    }
}
int run() {
    if (!mobius::pins::desktop.size) {
        ::printf("MU1_DESKTOP_RECEIPT_REQUIRED\n");
        return 5;
    }
    xos::interactium::desktop_controller controller;
    if (controller.adopt_launcher() != 0) {
        ::printf("SESSION_ADMISSION_DENIED\n");
        return 5;
    }
    connection channel;
    xos::sdk::spawn_options options{};
    if (!inherit_stdio(options))
        return 1;
    options.prepare_child = connection::prepare;
    options.prepare_context = &channel;
    xos::interactium::desktop_launch admission{controller,
                                               xos::interactium::control_wire::client_role::desktop};
    admission.install(options);
    const char* args[] = {"/usr/bin/mobius.elf", "16", "", "--mu1"};
    const auto child = xos::execution::spawn_verified_file(args[0], 4, args, options, mobius::pins::desktop);
    admission.finish(child);
    if (child < 0) {
        ::printf("MU1_DESKTOP_FAILED error=%lld\n", static_cast<long long>(child));
        channel.close();
        return 1;
    }
    u64 desktop_pid = u64(child);
    model processes(channel.self_generation(), channel.peer_generation());
    backend launcher{controller, channel};
    outbox outgoing;
    const u64 hello_until = clock_ns() + request_ns;
    bool ready = false;
    int result = 0;
    ::printf("MU1_SESSION_STARTED desktop=%llu app_capacity=%u history_capacity=%u\n",
             static_cast<unsigned long long>(desktop_pid), app_capacity, history_capacity);
    for (;;) {
        xos::process_status status{};
        const auto desktop_wait = xos::sdk::wait_flags(desktop_pid, status, xos::process_wait_nonblocking);
        if (!desktop_wait) {
            desktop_pid = 0;
            result = ready && status.outcome == xos::process_outcome::exited && status.code == 0 ? 0 : 1;
            break;
        }
        if (desktop_wait != xos::process_error_would_block || !controller.live()) {
            ::printf("MU1_SESSION_LOST\n");
            result = 2;
            break;
        }
        if (!channel.live() || outgoing.flush(channel)) {
            result = finish_disconnected_desktop(desktop_pid, ready);
            break;
        }
        // Reserve room for one request result and all three completion events.
        if (outgoing.count <= 4) {
            request_frame frame{};
            const auto received = xos::sdk::ipc_recv(channel.incoming(), &frame, sizeof(frame));
            if (received != xos::sdk::ipc_error_empty) {
                if (received < 0) {
                    result = finish_disconnected_desktop(desktop_pid, ready);
                    break;
                }
                command request{};
                if (received != sizeof(frame) || !decode(frame, request) ||
                    request.controller_generation != channel.self_generation() ||
                    request.desktop_generation != channel.peer_generation()) {
                    ::printf("MU1_INVALID_FRAME\n");
                    result = 2;
                    break;
                }
                launcher.deadline = request.deadline_ns;
                const auto reply = processes.handle(request, clock_ns(), launcher);
                if (request.action == operation::hello && reply.result == error::ok)
                    ready = true;
                if (!outgoing.add(reply)) {
                    result = 2;
                    break;
                }
            }
            for (u32 i = 0; i < app_capacity; ++i) {
                const auto* item = processes.active(i);
                if (!item)
                    continue;
                const u64 pid = item->pid;
                const auto waited = xos::sdk::wait_flags(pid, status, xos::process_wait_nonblocking);
                if (!waited) {
                    record changed{};
                    if (processes.complete(pid, u32(status.outcome), status.code, changed)) {
                        (void)controller.revoke(pid, changed.generation);
                        response event{operation::application_event,
                                       changed.request_id,
                                       clock_ns() + request_ns,
                                       channel.self_generation(),
                                       channel.peer_generation(),
                                       error::ok,
                                       1,
                                       {}};
                        event.records[0] = changed;
                        (void)outgoing.add(event);
                        ::printf("MU1_APP_ENDED pid=%llu outcome=%u code=%lld\n",
                                 static_cast<unsigned long long>(pid), u32(status.outcome),
                                 static_cast<long long>(status.code));
                    }
                } else if (waited != xos::process_error_would_block) {
                    result = 2;
                    break;
                }
            }
            if (result)
                break;
        }
        if (!ready && clock_ns() >= hello_until) {
            ::printf("MU1_HELLO_TIMEOUT\n");
            result = 2;
            break;
        }
        (void)xos::sdk::syscall(xos::sys_sleep_until, clock_ns() + 10000000ULL);
    }
    if (!shutdown(controller, channel, processes, desktop_pid))
        return 3;
    return result;
}
} // namespace
int main(int argc, char** argv) {
    if (argc == 2 && xos::sdk::equal(argv[1], "--mu1"))
        return run();
#ifdef XOS_RESIDENT_SHELL
    if (argc == 1) return run();
    ::printf("Usage: mobius-session.elf [--mu1]\n");
#else
    if (argc == 1 || (argc == 2 && xos::sdk::equal(argv[1], "--legacy")))
        return mobius::legacy::run();
    ::printf("Usage: mobius-session.elf [--mu1|--legacy]\n");
#endif
    return 2;
}
