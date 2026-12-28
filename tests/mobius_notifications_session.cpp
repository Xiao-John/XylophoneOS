// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Production Qt desktop, MU1 client and controller model. The host supplies
// a deterministic clock, channel transport, launch backend and MU2 windows.
#include "../src/ports/aurora_desktop/session_client.hpp"
#include "../src/ports/aurora_desktop/session_model.hpp"
#include <xos/interactium_abi.hpp>
#include "../src/ports/qt6/aurora/shell/background.h"
#include "../src/ports/qt6/aurora/shell/resident_session.h"
#include <QApplication>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <cstdio>
#include <cstdlib>

namespace {
using namespace mobius::session;
namespace wm = xos::interactium;

void check(bool ok, const char* message) {
    if (ok) return;
    std::fprintf(stderr, "FAIL resident notifications: %s\n", message);
    std::exit(1);
}

struct harness {
    u64 generation = 19;
    model controller{generation, 3};
    unsigned attempts = 0, queries = 0, managed = 0;
    bool pending = false, delayed = false;
    response_frame incoming{};

    error launch(const char* id, u64& pid, u64& image) {
        ++attempts;
        if (same_text(id, "friends.denied")) return error::denied;
        pid = 99 + attempts;
        image = attempts;
        return error::ok;
    }
    void deliver(const response& result) {
        check(!pending, "one reply at a time");
        incoming = encode(result);
        pending = true;
    }
    void complete(u64 pid) {
        record changed{};
        check(controller.complete(pid, u32(xos::process_outcome::exited), 0, changed), "finish app");
        response event{operation::application_event, changed.request_id, request_ns, generation,
                       3, error::ok, 1, {changed}};
        deliver(event);
    }
} peer;

template<class condition> void until(condition predicate, const char* reason) {
    check(QTest::qWaitFor(predicate, 5000), reason);
}
}

xos::i64 xos::sdk::syscall(u64 number, u64 first, u64 second, u64 third) {
    if (number == sys_clock_monotonic) return 1000;
    if (number == sys_observe) {
        const auto& query = *reinterpret_cast<const observe_native::request*>(first);
        auto& result = *reinterpret_cast<observe_native::snapshot*>(second);
        const bool service = query.kind == observe_native::query::service;
        result.pid = service ? 8 : 9;
        result.parent_pid = 8;
        result.image_generation = service ? peer.generation : 3;
        return 0;
    }
    if (number == sys_channel) {
        if (first == u64(channel_action::close) || first == u64(channel_action::wait)) return 0;
        if (first == u64(channel_action::enumerate)) {
            if (second >= 2) return thread_error_not_found;
            *reinterpret_cast<channel_info*>(third) = {channel_version, sizeof(channel_info), u32(second + 10),
                                                        second ? channel_send : channel_receive, 8, 8};
            return 0;
        }
    }
    if (number == 4) {
        command request{};
        check(first == 11 && third == sizeof(request_frame) &&
              decode(*reinterpret_cast<const request_frame*>(second), request), "request wire");
        if (request.action == operation::query_request) ++peer.queries;
        peer.deliver(peer.controller.handle(request, 1000, peer));
        return 0;
    }
    if (number == 5) {
        if (!peer.pending || peer.delayed) return ipc_error_empty;
        check(first == 10 && third == sizeof(response_frame), "response wire");
        *reinterpret_cast<response_frame*>(second) = peer.incoming;
        peer.pending = false;
        return sizeof(response_frame);
    }
    std::abort();
}

namespace mobius {
xos::i64 application_windows(QWindow*, xos::u64 pid, xos::u64 generation, wm::application_windows_reply& reply) {
    check(pid == 101 && generation == 2, "only the confirmed app may be enumerated");
    reply.count = 1;
    reply.windows[0] = {34, 10, 10, 320, 240, wm::window_minimized, 0};
    return 0;
}
xos::i64 manage_window(QWindow*, xos::u64 object, xos::u64 pid, xos::u64 generation, wm::window_action action) {
    check(object == 34 && pid == 101 && generation == 2 && action == wm::window_action::restore,
          "restore the exact confirmed window");
    ++peer.managed;
    return 0;
}
}

int main(int argc, char** argv) {
    client runtime;
    check(!runtime.open(), "channel handshake");
    QApplication app(argc, argv);
    Background desktop;
    desktop.show();
    mobius::attach_session(desktop, runtime);
    auto button = [&](const char* name) {
        auto* control = desktop.findChild<QToolButton*>(QString::fromLatin1(name));
        check(control != nullptr, "missing control");
        return control;
    };
    auto* show = button("notification_show");
    auto* dismiss = button("notification_dismiss");
    auto* card = show->parentWidget();
    auto wait_for = [&](const char* text) {
        until([&] { return card->isVisible() && card->accessibleName().contains(text); }, text);
    };

    button("Aurora Notes")->click();
    wait_for("xos.notes");
    peer.delayed = true;
    show->click();
    until([] { return peer.pending && peer.queries == 1; }, "delayed action not submitted");
    dismiss->click();
    peer.delayed = false;
    until([&] { return !runtime.busy() && !peer.pending; }, "late response was not consumed");
    QTest::qWait(300);
    check(!card->isVisible() && !peer.managed, "dismissed action was applied or replayed");

    button("Qt Demo")->click();
    wait_for("friends.qt_demo");
    show->click();
    until([] { return peer.managed == 1; }, "restore did not run");
    check(!card->isVisible() && peer.attempts == 2 && peer.queries == 2, "unexpected launch or duplicate query");
    peer.complete(101);
    wait_for("Closed");
    check(!show->isVisible() && card->accessibleName().contains("friends.qt_demo"), "exit lost origin");

    desktop.package_requested("friends.denied", "Log out", {});
    wait_for("Launch denied");
    check(card->accessibleName().contains("friends.denied") && !card->accessibleName().contains("Log out") &&
          !show->isVisible(), "package label used as identity");
    dismiss->click();
    wait_for("friends.qt_demo");

    // Change the kernel-authenticated identity between polls. Real desktop
    // shutdown must discard its state even when a notification is visible.
    ++peer.generation;
    QTimer::singleShot(5000, &app, [&] { app.exit(2); });
    check(app.exec() == 1 && !runtime.connected() && !card->isVisible() && card->accessibleName().isEmpty(),
          "controller change did not close and clear the desktop");
    check(peer.attempts == 3 && peer.queries == 2 && peer.managed == 1, "unexpected action count");
    std::puts("PASS resident session: delayed dismissal, verified restore, denied origin and disconnect cleanup");
}
