// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include "page.hpp"

#include <QtCore/QCoreApplication>
#include <QtCore/QMutex>
#include <QtCore/QWaitCondition>
#include <QtGui/QKeyEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtWidgets/QWidget>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <pthread.h>
#include <utility>

namespace clarke {

// A single page belongs to its worker, including destruction. Qt consumes
// only completed images. The newest pending frame replaces any older one,
// while input (including press/release pairs) is always processed in order.
class view final : public QWidget {
    struct frame {
        QImage image;
        int offset = 0;
        int limit = 0;
        bool focused = false;
    };

    QMutex mutex_;
    QWaitCondition changed_;
    QWaitCondition cancelled_;
    std::array<request, 64> queue_ { };
    size_t count_ = 0;
    bool stopped_ = false;
    frame pending_;
    pthread_t owner_ { };
    QSize initial_extent_;
    bool started_ = false;
    QImage visible_;
    std::function<void(int, int)> position_;

    void send(request event)
    {
        QMutexLocker lock(&mutex_);
        if (stopped_)
            return;
        if (count_ == queue_.size()) {
            stopped_ = true;
            cancelled_.wakeOne();
            changed_.wakeOne();
            lock.unlock();
            std::fputs("ClarkE input queue full\n", stderr);
            QCoreApplication::exit(20);
            return;
        }
        queue_[count_++] = event;
        changed_.wakeOne();
    }

    void accept_frame()
    {
        frame next;
        {
            QMutexLocker lock(&mutex_);
            if (stopped_)
                return;
            std::swap(next, pending_);
        }
        if (next.image.size() != size())
            return;
        visible_ = std::move(next.image);
        position_(next.offset, next.limit);
        update();
        std::printf("CLARKE_VIEW width=%d height=%d y=%d limit=%d focus=%d\n",
            width(), height(), next.offset, next.limit, next.focused);
        std::fflush(stdout);
    }

    bool publish(page& document, QSize size)
    {
        frame next { QImage(size, QImage::Format_ARGB32_Premultiplied),
            document.offset(), document.limit(), document.focused() };
        if (next.image.isNull() || next.image.bytesPerLine() != size.width() * 4
            || !document.paint(size.width(), size.height(),
                reinterpret_cast<uint32_t*>(next.image.bits()), next.image.sizeInBytes() / 4))
            return false;
        QMutexLocker lock(&mutex_);
        if (stopped_)
            return true;
        bool notify = pending_.image.isNull();
        pending_ = std::move(next);
        return !notify || QMetaObject::invokeMethod(this, &view::accept_frame, Qt::QueuedConnection);
    }

    bool stopped()
    {
        QMutexLocker lock(&mutex_);
        return stopped_;
    }

    void report_failure()
    {
        // The GUI may have closed while a failure was queued by the owner.
        if (stopped())
            return;
        std::fputs("ClarkE page preparation or rendering failed\n", stderr);
        QCoreApplication::exit(21);
    }

    bool produce(QSize extent)
    {
        if (stopped())
            return true;
        page document;
        if (!document.load("/VIEW.HTM", extent.width(), extent.height()))
            return false;
        // Let WebCore finish embedded images on its owner thread. Input
        // stays queued and cannot consume the bounded refresh attempts.
        for (int attempt = 0; !document.ready(); ++attempt) {
            if (attempt == 200)
                return false;
            {
                QMutexLocker lock(&mutex_);
                if (!stopped_)
                    cancelled_.wait(&mutex_, 5);
                if (stopped_)
                    return true;
            }
            if (!document.refresh())
                return false;
        }
        bool redraw = true;
        while (!stopped()) {
            if (redraw && !publish(document, extent))
                return false;
            std::array<request, 64> batch;
            size_t count;
            {
                QMutexLocker lock(&mutex_);
                if (!count_ && !stopped_)
                    changed_.wait(&mutex_, 50);
                if (stopped_)
                    return true;
                count = count_;
                count_ = 0;
                std::copy_n(queue_.begin(), count, batch.begin());
            }
            if (!count) {
                if (!document.cycle(redraw))
                    return false;
                continue;
            }
            redraw = true;
            for (size_t i = 0; i < count; ++i) {
                if (stopped())
                    return true;
                if (!document.handle(batch[i]))
                    return false;
                if (batch[i].type == action::resize)
                    extent = QSize(batch[i].first, batch[i].second);
            }
        }
        return true;
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        if (visible_.size() == size())
            painter.drawImage(0, 0, visible_);
        else {
            painter.fillRect(rect(), QColor(248, 247, 242));
            painter.setPen(QColor(66, 98, 99));
            painter.drawText(rect(), Qt::AlignCenter, tr("Preparing page…"));
        }
    }

    void resizeEvent(QResizeEvent*) override
    {
        send({ action::resize, width(), height() });
    }

    void focusInEvent(QFocusEvent*) override { send({ action::focus, true }); }
    void focusOutEvent(QFocusEvent*) override { send({ action::focus, false }); }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton)
            send({ action::press, event->pos().x(), event->pos().y() });
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton)
            send({ action::release, event->pos().x(), event->pos().y() });
    }

    bool letter(QKeyEvent* event, action type)
    {
        if (event->key() < Qt::Key_A || event->key() > Qt::Key_Z
            || (event->modifiers() & ~Qt::ShiftModifier))
            return false;
        int first = event->modifiers().testFlag(Qt::ShiftModifier) ? 'A' : 'a';
        auto text = event->text();
        if (text.size() == 1 && text[0].isLetter() && text[0].unicode() < 128)
            first = text[0].isUpper() ? 'A' : 'a';
        send({ type, first + event->key() - Qt::Key_A, event->isAutoRepeat() });
        return true;
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if (letter(event, action::key_down))
            return;
        switch (event->key()) {
        case Qt::Key_Down: scroll(40); break;
        case Qt::Key_Up: scroll(-40); break;
        case Qt::Key_PageDown: scroll(height() - 32); break;
        case Qt::Key_PageUp: scroll(32 - height()); break;
        case Qt::Key_Home: scroll(-2048); break;
        case Qt::Key_End: scroll(2048); break;
        default: QWidget::keyPressEvent(event); break;
        }
    }

    void keyReleaseEvent(QKeyEvent* event) override
    {
        if (!letter(event, action::key_up))
            QWidget::keyReleaseEvent(event);
    }

public:
    explicit view(QWidget* parent)
        : QWidget(parent)
    {
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_OpaquePaintEvent);
    }

    void start(std::function<void(int, int)> position)
    {
        if (started_ || stopped())
            return;
        position_ = std::move(position);
        initial_extent_ = size();
        // The XOS Widgets kit lacks QThread's optional stack-size hook.
        // Use the same guarded owner stack as the standalone WebCore page.
        pthread_attr_t attributes;
        int error = pthread_attr_init(&attributes);
        if (!error) {
            error = pthread_attr_setstacksize(&attributes, 1024 * 1024);
            if (!error)
                error = pthread_attr_setguardsize(&attributes, 4096);
            if (!error)
                error = pthread_create(&owner_, &attributes, [](void* context) -> void* {
                    auto& self = *static_cast<view*>(context);
                    if (!self.produce(self.initial_extent_))
                        QMetaObject::invokeMethod(&self, &view::report_failure, Qt::QueuedConnection);
                    return context;
                }, this);
            pthread_attr_destroy(&attributes);
        }
        started_ = !error;
        if (error) {
            std::fprintf(stderr, "ClarkE page owner startup failed (%d)\n", error);
            QMetaObject::invokeMethod(this, &view::report_failure, Qt::QueuedConnection);
        }
    }

    void scroll(int delta)
    {
        setFocus();
        send({ action::scroll, delta });
    }

    void stop()
    {
        {
            QMutexLocker lock(&mutex_);
            stopped_ = true;
            cancelled_.wakeOne();
            count_ = 0;
            changed_.wakeOne();
        }
        if (started_) {
            void* result = nullptr;
            if (pthread_join(owner_, &result) || result != this)
                std::_Exit(22);
            started_ = false;
        }
        pending_ = { };
    }

    ~view() override { stop(); }
};

} // namespace clarke
