// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Build with Qt 6 Widgets, then run with QT_QPA_PLATFORM=offscreen.
#include "../src/ports/qt6/aurora/resident_window.hpp"
#include <QtGui/QCloseEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QVBoxLayout>
#include <cstdlib>

namespace {
void check(bool condition, const char* reason) {
    if (condition) return;
    std::fprintf(stderr, "FAIL resident window: %s\n", reason);
    std::exit(1);
}

class document_window final : public QWidget {
public:
    bool dirty = true;
    int requests = 0;
protected:
    void closeEvent(QCloseEvent* event) override {
        ++requests;
        if (dirty) event->ignore();
        else event->accept();
    }
};

void send_mouse(QWidget& target, QEvent::Type type, QPoint global) {
    const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
    const auto held = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
    QMouseEvent event(type, QPointF(target.mapFromGlobal(global)), QPointF(global), button, held, Qt::NoModifier);
    QApplication::sendEvent(&target, &event);
}

void gesture(QWidget& target, QPoint travel) {
    const auto start = target.mapToGlobal(target.rect().center());
    send_mouse(target, QEvent::MouseButtonPress, start);
    send_mouse(target, QEvent::MouseMove, start + travel / 2);
    send_mouse(target, QEvent::MouseButtonRelease, start + travel);
    QApplication::processEvents();
}
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    check(aurora::resident_window::work_area(QRect(0, 0, 800, 600)) == QRect(0, 0, 800, 544),
          "800x600 Dock exclusion");

    document_window first;
    first.setWindowTitle(QStringLiteral("Notes"));
    first.setGeometry(48, 72, 320, 260);
    auto* layout = new QVBoxLayout(&first);
    layout->setContentsMargins(20, 38, 20, 20);
    auto* input = new QLineEdit(QStringLiteral("unsaved"), &first);
    layout->addWidget(input);
    auto* title = new aurora::resident_window(first, "xos.notes", "editor", QSize(256, 220));
    auto* grip = first.findChild<QWidget*>("resident_resize");
    auto* close = first.findChild<QAbstractButton*>("resident_close");
    check(grip && close && grip->window() == &first && close->window() == &first, "child controls");
    first.show();

    QWidget second;
    second.setGeometry(408, 174, 360, 320);
    new aurora::resident_window(second, "friends.qt_demo", "quick_note", QSize(320, 264));
    second.show();
    QApplication::processEvents();
    const QRect area = aurora::resident_window::work_area(first.screen()->geometry());
    const auto original = first.geometry();
    const auto other = second.geometry();
    check(original == QRect(48, 72, 320, 260) && other == QRect(408, 174, 360, 320), "initial geometry");
    check(!title->geometry().intersects(input->geometry()) && !grip->geometry().intersects(input->geometry()),
          "client is separate from title and resize grip");
    gesture(*title, QPoint(36, 21));
    check(first.geometry() == original.translated(36, 21), "drag uses the press position");
    gesture(*grip, QPoint(30, 24));
    check(first.geometry() == QRect(84, 93, 350, 284), "resize fixes the top-left corner");
    gesture(*title, QPoint(-2000, -2000));
    check(first.pos() == area.topLeft(), "top left clamp");
    gesture(*grip, QPoint(2000, 2000));
    check(first.geometry() == area, "resize leaves Dock exposed");
    gesture(*grip, QPoint(-2000, -2000));
    check(first.size() == first.minimumSize(), "minimum client size");
    gesture(*title, QPoint(2000, 2000));
    check(first.geometry().bottomRight() == area.bottomRight(), "drag leaves Dock exposed");
    check(second.geometry() == other, "other top level is unchanged");

    const auto start = title->mapToGlobal(title->rect().center());
    const auto steady = first.geometry();
    send_mouse(*title, QEvent::MouseButtonPress, start);
    QEvent lost(QEvent::UngrabMouse);
    QApplication::sendEvent(title, &lost);
    send_mouse(*title, QEvent::MouseButtonRelease, start - QPoint(60, 60));
    check(first.geometry() == steady, "lost capture cancels gesture");

    gesture(*close, QPoint());
    check(first.requests == 1 && first.isVisible() && input->text() == QStringLiteral("unsaved"),
          "close goes through the document guard");
    title->finish_close(true);
    first.dirty = false;
    gesture(*close, QPoint());
    check(first.requests == 2 && !first.isVisible() && second.isVisible(), "accepted close is per window");
    second.close();
    std::puts("PASS resident drag, resize, Dock exclusion, capture loss and cancellable close");
}
