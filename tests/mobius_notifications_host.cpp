// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../src/ports/aurora_desktop/session_model.hpp"
#include "../src/ports/qt6/aurora/shell/session_notifications.h"
#include <QApplication>
#include <QLineEdit>
#include <QTest>
#include <cstdlib>
#include <cstring>

namespace {
using namespace mobius::session;
using mobius::notification_queue;

unsigned checks = 0;
void check(bool value, const char* reason) {
    ++checks;
    if (value) return;
    std::fprintf(stderr, "FAIL notifications: %s\n", reason);
    std::exit(1);
}

constexpr record notes{2, 56, 4, state::running, 0, 0, 0, "xos.notes"};
constexpr record demo{3, 57, 5, state::running, 0, 0, 0, "friends.qt_demo"};
constexpr auto lifetime = notification_queue::lifetime_ns;

record stopped(record source, xos::process_outcome outcome = xos::process_outcome::exited) {
    source.phase = state::exited;
    source.outcome = u32(outcome);
    return source;
}

void capacity_and_expiry() {
    notification_queue queue;
    check(queue.post(notes, 1) && !queue.post(notes, 2), "one record per source, no replay");
    check(queue.post(demo, 3), "second source");
    check(queue.post(stopped(notes), 4) && queue.size() == 2 && queue.current().request_id == 2,
          "exit replaces running and moves to front");
    check(!queue.dismiss(notes) && !queue.post(notes, 5), "obsolete running action");
    for (u64 request = 4; request <= 6; ++request) {
        record value{request, 0, 0, state::failed, 0, i64(error::resources), 0, "friends.0"};
        value.app_id[8] = char('0' + request);
        check(queue.post(value, 6 + request), "queue additional failures");
    }
    check(queue.size() == 4 && queue.current().request_id == 6 && !queue.dismiss(demo),
          "bounded queue evicts the oldest source");
    queue.expire(lifetime + 3);
    check(queue.size() == 4, "replacement received its own lifetime");
    queue.expire(lifetime + 4);
    check(queue.size() == 3 && !queue.dismiss(stopped(notes)), "equality is expired");
    check(queue.dismiss(queue.current()) && queue.size() == 2 && queue.current().request_id == 5,
          "close reveals the next source");
    queue.expire(lifetime + 11);
    check(!queue.size(), "pending notices expire too");
    check(queue.post(notes, 20) && !queue.post(demo, 19) && !queue.size(), "clock regression cancels");
    check(!queue.post(notes, 0) && !queue.post(notes, ~u64{0} - lifetime + 1), "bad deadline");
    check(queue.post(notes, 100) && queue.post(demo, 101), "before session end");
    queue.clear();
    check(!queue.size() && !queue.current().request_id && !queue.current().app_id[0], "cleared session");
}

void invalid_sources() {
    notification_queue queue;
    auto invalid = notes;
    invalid.request_id = 1;
    check(!queue.post(invalid, 1), "handshake is not a launch");
    invalid = notes;
    invalid.pid = 0;
    check(!queue.post(invalid, 1), "missing PID");
    invalid = notes;
    invalid.generation = 0;
    check(!queue.post(invalid, 1), "missing image generation");
    invalid = notes;
    invalid.app_id[0] = '/';
    check(!queue.post(invalid, 1), "invalid origin");
    std::memset(invalid.app_id, 'm', sizeof(invalid.app_id));
    check(!queue.post(invalid, 1), "unterminated origin");
    invalid = notes;
    invalid.outcome = 1;
    check(!queue.post(invalid, 1), "running with an exit outcome");
    invalid = stopped(notes);
    invalid.outcome = 0;
    check(!queue.post(invalid, 1), "inferred absence is not an exit");
    invalid = {4, 0, 0, state::failed, 0, i64(error::unknown_outcome), 0, "xos.notes"};
    check(!queue.post(invalid, 1) && !queue.size(), "unknown launch is not a failure");
    check(queue.post(notes, 1) && queue.post(demo, 2), "add two");
    invalid = notes;
    invalid.request_id = demo.request_id;
    check(!queue.post(invalid, 3) && queue.size() == 2, "one origin per request");
    invalid = stopped(notes);
    ++invalid.generation;
    check(!queue.post(invalid, 4), "mismatched exit generation");
    invalid = notes;
    ++invalid.generation;
    invalid.request_id = 4;
    check(queue.post(invalid, 5) && !queue.post(stopped(notes), 6) && !queue.dismiss(notes),
          "relaunch survives stale actions");
}

struct backend {
    int launches = 0;
    error launch(const char*, u64& pid, u64& generation) {
        ++launches;
        pid = notes.pid;
        generation = notes.generation;
        return error::ok;
    }
};

void controller_check() {
    model controller(11, 12);
    backend app;
    auto send = [&](operation op, u64 id, u64 parent) {
        command cmd{op, id, request_ns, 11, 12, parent, {}};
        if (op == operation::launch) std::memcpy(cmd.app_id, notes.app_id, sizeof(cmd.app_id));
        response reply{};
        check(decode(encode(controller.handle(cmd, 1, app)), reply), "controller record roundtrip");
        return reply;
    };
    check(send(operation::hello, 1, 0).result == error::ok, "controller handshake");
    notification_queue queue;
    check(queue.post(send(operation::launch, 2, 0).records[0], 2), "real model launch record");
    const auto proof = send(operation::query_request, 3, 2);
    check(queue.permits(notes, proof, notes), "controller confirms exact instance");
    for (int field = 0; field < 5; ++field) {
        auto changed = proof;
        auto& receipt = changed.records[0];
        if (field == 0) ++receipt.pid;
        if (field == 1) ++receipt.generation;
        if (field == 2) ++receipt.request_id;
        if (field == 3) receipt.app_id[0] = 'z';
        if (field == 4) receipt = stopped(notes);
        check(!queue.permits(notes, changed, notes) && !queue.permits(notes, proof, receipt),
              "changed local or observed application");
    }
    auto wrong = proof;
    wrong.action = operation::running_snapshot;
    check(!queue.permits(notes, wrong, notes), "query is required");
    wrong = proof;
    wrong.result = error::denied;
    check(!queue.permits(notes, wrong, notes), "rejected query");
    check(queue.dismiss(notes) && !queue.permits(notes, proof, notes), "dismissal cancels late reply");
    check(queue.post(notes, 3), "prepare expired action");
    queue.expire(lifetime + 3);
    check(!queue.permits(notes, proof, notes), "expiry cancels late reply");
    record ended{};
    check(queue.post(notes, 4) && controller.complete(notes.pid, 1, 0, ended), "process ended");
    check(!queue.permits(notes, send(operation::query_request, 4, 2), notes), "exit before query");
    check(queue.post(ended, 5) && !queue.permits(notes, proof, notes), "exit after query");
    check(app.launches == 1, "no retry or new launch");
}

u64 test_clock = 10;
u64 now() { return test_clock; }

void widgets() {
    QWidget desktop;
    desktop.setGeometry(0, 0, 800, 600);
    QLineEdit editor(&desktop);
    desktop.show();
    editor.setFocus();
    QApplication::processEvents();
    unsigned selections = 0;
    record clicked{};
    mobius::session_notifications strip(desktop, now, [&](record item) {
        ++selections;
        clicked = item;
    });
    auto* show = strip.findChild<QToolButton*>("notification_show");
    auto* dismiss = strip.findChild<QToolButton*>("notification_dismiss");
    check(show && dismiss && !strip.isVisible(), "initially empty");
    for (const QSize size : {QSize(320, 240), QSize(640, 480), QSize(800, 600)}) {
        desktop.resize(size);
        strip.post(notes);
        QApplication::processEvents();
        check(strip.isVisible() && show->isVisible() && strip.window() == &desktop,
              "desktop child without extra window");
        check(desktop.rect().adjusted(0, 0, 0, -56).contains(strip.geometry()) &&
              strip.rect().contains(show->geometry()) && strip.rect().contains(dismiss->geometry()) &&
              !show->geometry().intersects(dismiss->geometry()), "controls clear of Dock");
        check(editor.hasFocus() && strip.accessibleName().contains("xos.notes"), "source without focus theft");
    }
    const auto marker = QPoint(15, 20);
    check(strip.grab().toImage().pixelColor(marker) == QColor(110, 214, 210), "running marker");
    QTest::mouseClick(show, Qt::LeftButton);
    check(selections == 1 && notification_queue::same_running(clicked, notes), "show targets exact launch");
    QTest::mousePress(show, Qt::LeftButton);
    strip.post(demo);
    QTest::mouseRelease(show, Qt::LeftButton);
    check(selections == 1, "replacement between press and release");
    QTest::mousePress(dismiss, Qt::LeftButton);
    strip.post(stopped(demo, xos::process_outcome::faulted));
    QTest::mouseRelease(dismiss, Qt::LeftButton);
    check(!show->isVisible() && strip.accessibleName().contains("Stopped unexpectedly") &&
          strip.grab().toImage().pixelColor(marker) == QColor(255, 156, 128), "fault cannot trigger show");
    QTest::mouseClick(dismiss, Qt::LeftButton);
    check(strip.accessibleName().contains("xos.notes") && editor.hasFocus(), "next item, focus retained");
    test_clock += lifetime;
    QTest::mouseClick(show, Qt::LeftButton);
    check(selections == 1 && !strip.isVisible(), "late click before next timer poll");
    strip.post({6, 0, 0, state::failed, 0, i64(error::denied), 0, "friends.palette"});
    check(strip.accessibleName().contains("Launch denied") && !show->isVisible(), "denied launch");
    QTest::mouseClick(dismiss, Qt::LeftButton);
    check(!strip.isVisible(), "manual close");
    strip.post(notes);
    strip.clear();
    check(!strip.isVisible() && strip.accessibleName().isEmpty(), "logout");
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    capacity_and_expiry();
    invalid_sources();
    controller_check();
    widgets();
    std::printf("PASS Mobius notifications: %u checks with Qt %s\n", checks, qVersion());
}
