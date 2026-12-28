// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "view.hpp"
#include <QtCore/QSemaphore>
#include <QtCore/QTimer>
#include <QtWidgets/QApplication>
#include <atomic>
#include <cassert>
#include <cstring>

// Use the production Qt view and owner thread. Replace only the WebCore
// adapter so we can hold a load or force a failure before GUI dispatch.
static QSemaphore progress;
static std::atomic<int> loads, refreshes, paints, destroyed;
static bool fails, stalled;

namespace clarke {
page::page() : engine_(nullptr) { }
page::~page() { ++destroyed; }
bool page::load(const char*, int, int) { ++loads; return true; }
bool page::ready() const { return !fails && !stalled && refreshes >= 2; }
bool page::refresh()
{
    ++refreshes;
    progress.release();
    return !fails;
}
bool page::handle(request) { return true; }
bool page::cycle(bool& redraw) { redraw = false; progress.release(); return true; }
bool page::paint(int, int, uint32_t* pixels, size_t count)
{
    std::fill_n(pixels, count, 0xff008888u);
    ++paints;
    return true;
}
int page::offset() const { return 4; }
int page::limit() const { return 10; }
bool page::focused() const { return true; }
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    assert(argc == 2);
    auto mode = [&](const char* name) { return !std::strcmp(argv[1], name); };
    stalled = mode("cancel");
    fails = mode("fail") || mode("late_failure");
    clarke::view content(nullptr);
    int frames = 0;
    content.start([&](int offset, int limit) {
        assert(offset == 4 && limit == 10);
        ++frames;
        QCoreApplication::quit();
    });
    content.start([](int, int) { std::abort(); });
    const bool cancelled = mode("cancel") || mode("late_failure") || mode("late_frame");
    if (cancelled) {
        assert(progress.tryAcquire(mode("late_frame") ? 3 : 1, 3000));
        content.stop();
        content.start([](int, int) { std::abort(); });
        QTimer::singleShot(30, &app, [] { QCoreApplication::exit(0); });
    }
    QTimer::singleShot(4000, &app, [] { std::abort(); });
    int code = app.exec();
    content.stop();
    assert(code == (mode("fail") ? 21 : 0));
    assert(frames == (mode("normal") ? 1 : 0));
    assert(loads == 1 && destroyed == 1);
    assert(paints == (mode("normal") || mode("late_frame") ? 1 : 0));
    if (stalled)
        assert(refreshes > 0 && refreshes < 200);
    else
        assert(refreshes == (fails ? 1 : 2));
}
