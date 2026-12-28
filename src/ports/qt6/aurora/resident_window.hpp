// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include <QtCore/QTimer>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QScreen>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QWidget>
#include <cstdio>

namespace aurora {

// These are child widgets on the application's existing surface. Qt grabs the
// pressed widget until release. Interactium keeps the originating top level
// selected for the same gesture even if the pointer crosses another window.
class resident_window final : public QWidget {
    class close_button final : public QAbstractButton {
    public:
        explicit close_button(QWidget* parent) : QAbstractButton(parent) {
            setObjectName(QStringLiteral("resident_close"));
            setAccessibleName(QStringLiteral("Close window"));
            setCursor(Qt::ArrowCursor);
            setFocusPolicy(Qt::NoFocus);
        }
    protected:
        void paintEvent(QPaintEvent*) override {
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(isDown() ? QColor(169, 68, 82) : underMouse() ?
                             QColor(213, 91, 104) : QColor(255, 255, 255, 28));
            painter.drawEllipse(rect().center(), 10, 10);
            painter.translate(rect().center());
            painter.setPen(QPen(QColor(245, 248, 255), 1.6, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(-4, -4, 4, 4);
            painter.drawLine(-4, 4, 4, -4);
        }
    };

    class resize_handle final : public QWidget {
    public:
        explicit resize_handle(QWidget* parent) : QWidget(parent) {
            setObjectName(QStringLiteral("resident_resize"));
            setCursor(Qt::SizeFDiagCursor);
        }
    protected:
        void paintEvent(QPaintEvent*) override {
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QPen(QColor(204, 227, 249, 210), 1.5, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(4, 14, 14, 4);
            painter.drawLine(10, 14, 14, 10);
        }
    };

    QWidget& owner_;
    const char* app_;
    const char* name_;
    close_button* close_;
    resize_handle* grip_;
    QWidget* pressed_ = nullptr;
    QPoint origin_;
    QRect initial_;
    bool closing_ = false;

    void arrange() {
        setGeometry(0, 0, owner_.width(), 30);
        close_->setGeometry(width() - 34, 0, 30, height());
        grip_->setGeometry(owner_.width() - 19, owner_.height() - 19, 19, 19);
    }

    void change(const QPoint& global) {
        const QPoint delta = global - origin_;
        const QRect area = work_area(owner_.screen()->geometry());
        if (pressed_ == this) {
            owner_.move(qBound(area.left(), initial_.x() + delta.x(), area.right() + 1 - initial_.width()),
                        qBound(area.top(), initial_.y() + delta.y(), area.bottom() + 1 - initial_.height()));
        } else {
            const QSize limit(area.right() + 1 - initial_.x(), area.bottom() + 1 - initial_.y());
            const QSize requested = initial_.size() + QSize(delta.x(), delta.y());
            owner_.resize(requested.expandedTo(owner_.minimumSizeHint())
                              .expandedTo(owner_.minimumSize()).boundedTo(limit));
        }
    }

    bool eventFilter(QObject* object, QEvent* event) override {
        const auto type = event->type();
        if (object == &owner_) {
            if (type == QEvent::Resize) arrange();
            if (type == QEvent::Close) {
                closing_ = true;
                report("close_requested");
            }
            if (type == QEvent::Hide && closing_) finish_close();
            if (type == QEvent::Hide || type == QEvent::WindowDeactivate) pressed_ = nullptr;
            return false;
        }
        if (object != this && object != grip_) return false;
        if (type == QEvent::UngrabMouse) pressed_ = nullptr;
        if (type != QEvent::MouseButtonPress && type != QEvent::MouseMove &&
            type != QEvent::MouseButtonRelease) return false;
        const auto* mouse = static_cast<QMouseEvent*>(event);
        const QPoint global = mouse->globalPosition().toPoint();
        if (type == QEvent::MouseButtonPress && mouse->button() == Qt::LeftButton) {
            pressed_ = object == this ? this : static_cast<QWidget*>(grip_);
            initial_ = owner_.geometry();
            origin_ = global;
            return true;
        }
        if (object != pressed_) return false;
        if (type == QEvent::MouseMove && mouse->buttons().testFlag(Qt::LeftButton)) {
            change(global);
            return true;
        }
        if (type == QEvent::MouseButtonRelease && mouse->button() == Qt::LeftButton) {
            change(global);
            pressed_ = nullptr;
            report(object == this ? "moved" : "resized");
            return true;
        }
        return false;
    }

    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(18, 31, 53, 228));
        painter.fillRect(0, height() - 1, width(), 1, QColor(159, 200, 238, 68));
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(110, 214, 210));
        painter.drawEllipse(QPoint(15, 15), 3, 3);
        auto font = painter.font();
        font.setPixelSize(13);
        font.setWeight(QFont::DemiBold);
        painter.setFont(font);
        painter.setPen(QColor(231, 240, 254));
        const auto label = rect().adjusted(27, 0, -40, 0);
        painter.drawText(label, Qt::AlignVCenter | Qt::AlignLeft,
                         painter.fontMetrics().elidedText(owner_.windowTitle(), Qt::ElideRight, label.width()));
    }

public:
    static QRect work_area(const QRect& screen) {
        return screen.adjusted(0, 0, 0, -56);
    }

    resident_window(QWidget& owner, const char* app, const char* name, const QSize& minimum)
        : QWidget(&owner), owner_(owner), app_(app), name_(name),
          close_(new close_button(this)), grip_(new resize_handle(&owner)) {
        setObjectName(QStringLiteral("resident_title"));
        setCursor(Qt::SizeAllCursor);
        const auto area = work_area(owner.screen()->geometry());
        const auto original = owner.geometry();
        owner.setWindowFlag(Qt::FramelessWindowHint);
        owner.setMinimumSize(minimum.expandedTo(owner.minimumSizeHint()).boundedTo(area.size()));
        owner.setMaximumSize(area.size());
        const auto size = original.size().expandedTo(owner.minimumSize()).boundedTo(area.size());
        const int x = qBound(area.left(), original.x(), area.right() + 1 - size.width());
        const int y = qBound(area.top(), original.y(), area.bottom() + 1 - size.height());
        owner.setGeometry(QRect(QPoint(x, y), size));
        arrange();
        owner.installEventFilter(this);
        installEventFilter(this);
        grip_->installEventFilter(this);
        connect(close_, &QAbstractButton::clicked, &owner, &QWidget::close);
        connect(&owner, &QWidget::windowTitleChanged, this, [this] { update(); });
        QTimer::singleShot(0, this, [this] { if (owner_.isVisible()) report("ready"); });
    }

    void finish_close(bool cancelled = false) {
        if (!closing_) return;
        closing_ = false;
        report(cancelled ? "close_cancelled" : "closed");
    }

    void report(const char* event) const {
        const auto geometry = owner_.geometry();
        const auto title = mapToGlobal(rect().center());
        const auto resize = grip_->mapToGlobal(grip_->rect().center());
        const auto close = close_->mapToGlobal(close_->rect().center());
        std::printf("MU2_WINDOW app=%s window=%s event=%s x=%d y=%d w=%d h=%d "
                    "drag_x=%d drag_y=%d resize_x=%d resize_y=%d close_x=%d close_y=%d\n",
                    app_, name_, event, geometry.x(), geometry.y(), geometry.width(), geometry.height(),
                    title.x(), title.y(), resize.x(), resize.y(), close.x(), close.y());
    }
};

} // namespace aurora
