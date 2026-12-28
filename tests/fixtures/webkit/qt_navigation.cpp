// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Run the production chrome and widget on the host Qt platform. Only the
// guest entry point, QPA import and WebCore adapter are replaced here.
#include <QtCore/QtPlugin>
#undef Q_IMPORT_PLUGIN
#define Q_IMPORT_PLUGIN(name)
#define main guest_entry
#include "main.cpp"
#undef main
#include <QtCore/QElapsedTimer>
#include <QtCore/QThread>
#include <atomic>
#include <cassert>
#include <cstring>

namespace clarke {

enum class behavior { success, slow, invalid, paint_error, hold_paint };
static std::atomic<behavior> next;
static std::atomic<int> loads, destroyed, refreshes, painted;
static std::atomic<bool> waiting_paint, release_paint;

struct page::state {
    behavior how;
    bool help;
    bool focused = true;
    int scroll = 0;
};

page::page() : engine_(new state) { }
page::~page()
{
    delete engine_;
    ++destroyed;
}
bool page::load(const char* file, int, int)
{
    engine_->help = !std::strcmp(file, "about:reader");
    assert(engine_->help || !std::strcmp(file, "/VIEW.HTM"));
    engine_->how = next.load();
    ++loads;
    return engine_->how != behavior::invalid;
}
bool page::ready() const { return engine_->how != behavior::slow; }
bool page::refresh() { ++refreshes; return true; }
bool page::cycle(bool& redraw) { redraw = false; return true; }
bool page::handle(request event)
{
    if (event.type == action::focus)
        engine_->focused = event.first;
    if (event.type == action::scroll)
        engine_->scroll += event.first;
    return true;
}
bool page::paint(int, int, uint32_t* pixels, size_t count)
{
    if (engine_->how == behavior::paint_error)
        return false;
    std::fill_n(pixels, count, engine_->help ? 0xff882244u : 0xff008888u + engine_->scroll);
    ++painted;
    if (engine_->how == behavior::hold_paint) {
        waiting_paint = true;
        while (!release_paint)
            QThread::msleep(1);
    }
    return true;
}
int page::offset() const { return engine_->scroll; }
int page::limit() const { return 2048; }
bool page::focused() const { return engine_->focused; }

}

template<typename Predicate> void until(Predicate done)
{
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
        QCoreApplication::processEvents();
        QThread::msleep(1);
        assert(timer.elapsed() < 5000);
    }
}

int main(int argc, char** argv)
{
    using namespace clarke;
    QApplication app(argc, argv);
    reader window;
    window.show();
    auto* button = static_cast<QAbstractButton*>(window.childAt(514, 30));
    auto* content = static_cast<view*>(window.childAt(100, 200));
    auto* location = window.findChild<QLineEdit*>();
    auto pixel = [&] { return content->grab().toImage().pixel(1, 1); };
    auto atlas = [&] {
        assert(button->text() == "Help" && location->text() == "file:///VIEW.HTM");
        assert(pixel() == 0xff0088a0u);
    };
    until([&] { return button->isEnabled(); });
    content->scroll(24);
    until([&] { return pixel() == 0xff0088a0u; });
    atlas();

    next = behavior::slow;
    button->click();
    until([] { return refreshes > 0; });
    assert(button->text() == "Cancel");
    button->click();
    until([] { return destroyed == 1; });
    atlas();

    for (auto test : { behavior::invalid, behavior::paint_error, behavior::slow }) {
        next = test;
        button->click();
        until([&] { return button->text() != "Cancel" && loads == destroyed + 1; });
        atlas();
    }

    // Replace a request while the worker is still painting. The old frame
    // must not reach the GUI, even if rendering succeeded.
    next = behavior::hold_paint;
    button->click();
    until([] { return waiting_paint.load(); });
    next = behavior::invalid;
    assert(content->navigate(destination::help));
    release_paint = true;
    until([&] { return button->text() != "Cancel" && loads == destroyed + 1; });
    atlas();

    next = behavior::success;
    button->click();
    until([&] { return location->text() == "about:reader"; });
    assert(button->text() == "Atlas" && pixel() == 0xff882244u);
    button->click();
    until([&] { return location->text() == "file:///VIEW.HTM"; });
    assert(button->text() == "Help" && pixel() == 0xff008888u);

    // A reload can be cancelled via Esc independently of the toolbar.
    next = behavior::slow;
    int ticks = refreshes;
    QKeyEvent reload(QEvent::KeyPress, Qt::Key_F5, Qt::NoModifier);
    QApplication::sendEvent(&window, &reload);
    until([&] { return refreshes > ticks; });
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(&window, &escape);
    until([&] { return loads == destroyed + 1; });
    assert(window.isVisible() && pixel() == 0xff008888u);
    ticks = refreshes;
    button->click();
    until([&] { return refreshes > ticks; });
    window.close();
    assert(loads == destroyed);
    std::printf("PASS reader navigation, %d pages reclaimed\n", destroyed.load());
}
