// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "view.hpp"

#include <QtCore/QtPlugin>
#include <QtGui/QPainterPath>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLineEdit>
#include <cstdio>
#include <xos/thread.h>

Q_IMPORT_PLUGIN(QXosIntegrationPlugin)

namespace clarke {

namespace {
const QColor ink(17, 47, 52);
const QColor paper(248, 247, 242);
const QColor mint(157, 225, 195);
const QColor rail(226, 235, 229);

QFont face(int size, bool bold = false)
{
    QFont font(QStringLiteral("DejaVu Sans"));
    font.setPixelSize(size);
    font.setBold(bold);
    return font;
}

class tool final : public QAbstractButton {
public:
    tool(QWidget* parent, QRect box, const QString& label, bool dark = true)
        : QAbstractButton(parent)
        , dark_(dark)
    {
        setGeometry(box);
        setText(label);
        setAccessibleName(label);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        setFont(face(12, true));
    }

private:
    bool dark_;
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRect bounds = rect().adjusted(1, 1, -1, -1);
        QColor base = dark_ ? QColor(43, 75, 78) : paper;
        if (isDown() || isChecked())
            base = mint;
        else if (underMouse())
            base = dark_ ? QColor(56, 94, 95) : QColor(255, 255, 255);
        painter.setBrush(base);
        painter.setPen(hasFocus() ? QPen(QColor(220, 132, 78), 2.0) : QPen(Qt::NoPen));
        painter.drawRoundedRect(bounds, 8, 8);
        painter.setPen(dark_ && !isDown() && !isChecked() ? paper : ink);
        painter.drawText(rect(), Qt::AlignCenter, text());
    }
};

class reader final : public QWidget {
    view content_ { this };
    QLineEdit location_ { this };
    tool navigate_ { this, { 490, 15, 84, 36 }, tr("Help") };
    tool width_ { this, { 582, 15, 104, 36 }, tr("Compact") };
    tool close_ { this, { 694, 15, 74, 36 }, tr("Close") };
    tool up_ { this, { 544, 552, 90, 34 }, tr("Page up"), false };
    tool down_ { this, { 642, 552, 106, 34 }, tr("Page down"), false };
    int progress_ = 0;
    destination current_ = destination::atlas;
    QString status_ = tr("Local page");

    void navigation_changed(navigation state, destination target)
    {
        const bool busy = state == navigation::loading;
        if (state == navigation::committed) {
            current_ = target;
            location_.setText(target == destination::atlas
                ? QStringLiteral("file:///VIEW.HTM") : QStringLiteral("about:reader"));
        }
        status_ = busy ? tr("Loading…") : state == navigation::failed ? tr("Load failed")
            : state == navigation::cancelled ? tr("Cancelled") : tr("Local page");
        navigate_.setText(busy ? tr("Cancel") : current_ == destination::atlas ? tr("Help") : tr("Atlas"));
        navigate_.setAccessibleName(navigate_.text());
        width_.setEnabled(!busy);
        up_.setEnabled(!busy);
        down_.setEnabled(!busy);
        if (!busy)
            content_.setFocus();
        update();
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.fillRect(rect(), rail);
        painter.fillRect(0, 0, width(), 66, ink);

        // Folded pages, drawn in the Qt chrome independently of WebCore.
        painter.setPen(Qt::NoPen);
        painter.setBrush(mint);
        painter.drawRoundedRect(QRect(32, 19, 23, 25), 5, 5);
        painter.setBrush(paper);
        painter.drawRoundedRect(QRect(40, 24, 22, 23), 5, 5);
        painter.setPen(QPen(ink, 2.0, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(46, 32, 56, 32);
        painter.drawLine(46, 38, 53, 38);
        painter.setPen(paper);
        painter.setFont(face(19, true));
        painter.drawText(QRect(74, 0, 96, 66), Qt::AlignVCenter, tr("ClarkE"));

        painter.setPen(location_.hasFocus() ? QPen(mint, 2) : QPen(Qt::NoPen));
        painter.setBrush(QColor(7, 33, 37));
        painter.drawRoundedRect(QRect(175, 15, 307, 36), 9, 9);
        painter.setPen(Qt::NoPen);
        painter.setBrush(mint);
        painter.drawEllipse(QPoint(193, 33), 4, 4);

        painter.setPen(ink);
        painter.setFont(face(12, true));
        painter.drawText(QRect(52, 550, 120, 38), Qt::AlignVCenter, status_);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(190, 209, 201));
        painter.drawRoundedRect(QRect(160, 566, 274, 6), 3, 3);
        painter.setBrush(QColor(7, 93, 87));
        if (progress_)
            painter.drawRoundedRect(QRect(160, 566, 274 * progress_ / 100, 6), 3, 3);
        painter.setPen(ink);
        painter.drawText(QRect(444, 550, 52, 38), Qt::AlignCenter, QString::number(progress_) + '%');
    }

    void closeEvent(QCloseEvent* event) override
    {
        // Stop posting frames before Qt detaches the native window or
        // starts destroying the reader's children and the event dispatcher.
        content_.stop();
        QWidget::closeEvent(event);
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if (event->key() == Qt::Key_Escape) {
            if (content_.cancel())
                return;
            if (location_.hasFocus())
                content_.setFocus();
            else
                close();
        } else if (event->key() == Qt::Key_F5) {
            if (!event->isAutoRepeat())
                content_.navigate(current_);
        } else if (event->key() == Qt::Key_L && event->modifiers() == Qt::ControlModifier) {
            location_.setFocus();
            location_.selectAll();
        } else
            QWidget::keyPressEvent(event);
    }

public:
    reader()
    {
        setWindowTitle(tr("ClarkE"));
        setGeometry(0, 0, 800, 600);
        content_.setGeometry(52, 66, 696, 472);
        location_.setGeometry(206, 18, 262, 30);
        location_.setFont(face(13));
        location_.setFrame(false);
        location_.setReadOnly(true);
        location_.setAccessibleName(tr("Page address"));
        location_.setText(QStringLiteral("file:///VIEW.HTM"));
        auto colors = location_.palette();
        colors.setColor(QPalette::Base, QColor(7, 33, 37));
        colors.setColor(QPalette::Text, paper);
        location_.setPalette(colors);
        navigate_.setEnabled(false);
        connect(&navigate_, &tool::clicked, this, [this] {
            if (!content_.cancel())
                content_.navigate(current_ == destination::atlas ? destination::help : destination::atlas);
        });
        width_.setCheckable(true);
        connect(&width_, &tool::toggled, this, [this](bool narrow) {
            width_.setText(narrow ? tr("Expand") : tr("Compact"));
            width_.setAccessibleName(width_.text());
            content_.setGeometry(narrow ? 112 : 52, 66, narrow ? 576 : 696, 472);
            content_.setFocus();
        });
        connect(&close_, &tool::clicked, this, &QWidget::close);
        connect(&up_, &tool::clicked, this, [this] { content_.scroll(32 - content_.height()); });
        connect(&down_, &tool::clicked, this, [this] { content_.scroll(content_.height() - 32); });
        connect(qApp, &QApplication::focusChanged, this, [this] { update(175, 14, 392, 38); });
        content_.setFocus();
        content_.start([this](int offset, int limit) {
            navigate_.setEnabled(true);
            progress_ = limit > 0 ? qBound(0, offset * 100 / limit, 100) : 100;
            update(0, 538, width(), 62);
        }, [this](navigation state, destination target) {
            navigation_changed(state, target);
        });
    }
};

} // namespace

int run(int argc, char** argv)
{
    if (argc != 1)
        return 2;
    // The four-thread legacy profile leaves only one slot after Qt input
    // and the page owner. WebCore can start additional workers on timers.
    constexpr unsigned thread_budget = 16;
    if (const auto error = xos_thread_configure(thread_budget)) {
        std::fprintf(stderr, "ClarkE thread configuration failed (%ld)\n", error);
        return 23;
    }
    std::printf("CLARKE_THREADS budget=%u\n", thread_budget);
    std::fflush(stdout);
    QApplication app(argc, argv);
    reader window;
    window.show();
    return app.exec();
}

} // namespace clarke

int main(int argc, char** argv)
{
    return clarke::run(argc, argv);
}
