// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "../../../aurora_desktop/session_wire.hpp"
#include <xos/process_abi.hpp>
#include <QEvent>
#include <QPainter>
#include <QToolButton>
#include <array>
#include <cstdio>
#include <functional>
#include <utility>

namespace mobius {

// Only decoded MU1 controller records reach this queue. A catalogue label,
// window title or arbitrary application-supplied string cannot post a message.
class notification_queue {
    using time_ns = session::u64;
    struct item {
        session::record source{};
        time_ns expires = 0;
    };
    std::array<item, 4> entries_{};
    unsigned size_ = 0;

    void remove(unsigned index) {
        for (unsigned i = index + 1; i < size_; ++i) entries_[i - 1] = entries_[i];
        entries_[--size_] = {};
    }

    static bool valid(const session::record& value) {
        if (value.request_id < 2 || !session::valid_text(value.app_id)) return false;
        if (value.phase == session::state::failed)
            return !value.pid && !value.generation && !value.outcome && !value.exit_code &&
                   value.detail < 0 && value.detail > session::i64(session::error::unknown_outcome);
        if (!value.pid || !value.generation || value.detail) return false;
        if (value.phase == session::state::running) return !value.outcome && !value.exit_code;
        return value.phase == session::state::exited &&
               (value.outcome == session::u32(xos::process_outcome::exited) ||
                value.outcome == session::u32(xos::process_outcome::faulted) ||
                value.outcome == session::u32(xos::process_outcome::killed));
    }

public:
    static constexpr time_ns lifetime_ns = 15'000'000'000ULL;

    static bool same_instance(const session::record& a, const session::record& b) {
        return a.request_id == b.request_id && a.pid == b.pid && a.generation == b.generation &&
               session::same_text(a.app_id, b.app_id);
    }
    static bool same_running(const session::record& a, const session::record& b) {
        return a.phase == session::state::running && b.phase == session::state::running &&
               valid(a) && valid(b) && same_instance(a, b);
    }
    unsigned size() const { return size_; }
    const session::record& current() const { return entries_[0].source; }
    time_ns deadline() const { return entries_[0].expires; }

    void clear() {
        entries_ = {};
        size_ = 0;
    }
    bool expire(time_ns now) {
        // Entries are newest first. A bad or regressing clock invalidates the strip.
        if (!now || (size_ && now < entries_[0].expires - lifetime_ns)) {
            clear();
            return false;
        }
        while (size_ && now >= entries_[size_ - 1].expires) remove(size_ - 1);
        return true;
    }
    bool post(session::record value, time_ns now) {
        if (!expire(now) || !valid(value) || now > ~time_ns{0} - lifetime_ns) return false;
        unsigned replace = size_;
        for (unsigned i = 0; i < size_; ++i) {
            const auto& old = entries_[i].source;
            if (!session::same_text(old.app_id, value.app_id)) {
                if (old.request_id == value.request_id) return false;
                continue;
            }
            if (old.request_id > value.request_id ||
                (old.request_id == value.request_id &&
                 (!same_instance(old, value) || old.phase != session::state::running ||
                  value.phase != session::state::exited))) return false;
            replace = i;
        }
        if (replace < size_) remove(replace);
        if (size_ == entries_.size()) remove(size_ - 1);
        for (unsigned i = size_++; i; --i) entries_[i] = entries_[i - 1];
        entries_[0] = {value, now + lifetime_ns};
        return true;
    }
    bool dismiss(const session::record& target) {
        for (unsigned i = 0; i < size_; ++i) {
            const auto& source = entries_[i].source;
            if (source.phase != target.phase || !same_instance(source, target)) continue;
            remove(i);
            return true;
        }
        return false;
    }
    bool permits(const session::record& clicked, const session::response& reply,
                 const session::record& local) const {
        // session::client has already verified both peers, the request and its deadline.
        return size_ && same_running(current(), clicked) && same_running(local, clicked) &&
               reply.action == session::operation::request_result && reply.result == session::error::ok &&
               reply.count == 1 && same_running(reply.records[0], clicked);
    }
};

// A non-focusing child of the resident desktop. No extra top level or drawable.
class session_notifications final : public QWidget {
    notification_queue queue_;
    session::u64 (*clock_ns_)();
    QToolButton show_app_{this}, close_card_{this};
    session::record pressed_{};

    void arrange() {
        const auto area = parentWidget()->rect().adjusted(10, 0, -10, -58);
        const int w = qBound(1, area.width(), 332), h = 40;
        setGeometry(area.right() - w + 1, qMax(0, area.bottom() - h + 1), w, h);
        close_card_.setGeometry(w - 34, 6, 28, 28);
        show_app_.setGeometry(w - 98, 6, 58, 28);
    }
    bool eventFilter(QObject* object, QEvent* event) override {
        if (object == parentWidget() && event->type() == QEvent::Resize) arrange();
        return false;
    }
    bool running() const { return queue_.current().phase == session::state::running; }
    bool failed() const {
        const auto& entry = queue_.current();
        return entry.phase == session::state::failed || (entry.phase == session::state::exited &&
               (entry.outcome != session::u32(xos::process_outcome::exited) || entry.exit_code));
    }
    QString summary() const {
        const auto& entry = queue_.current();
        if (running()) return QStringLiteral("Running");
        if (entry.phase == session::state::failed) {
            switch (session::error(entry.detail)) {
            case session::error::denied: return QStringLiteral("Launch denied");
            case session::error::resources: return QStringLiteral("Session full");
            case session::error::not_found: return QStringLiteral("Application not found");
            case session::error::timeout: return QStringLiteral("Launch timed out");
            default: return QStringLiteral("Launch failed");
            }
        }
        if (entry.outcome == session::u32(xos::process_outcome::faulted))
            return QStringLiteral("Stopped unexpectedly");
        if (entry.outcome == session::u32(xos::process_outcome::killed))
            return QStringLiteral("Terminated");
        if (entry.exit_code) return QStringLiteral("Exited with code %1").arg(qlonglong(entry.exit_code));
        return QStringLiteral("Closed");
    }
    void refresh() {
        if (pressed_.phase != queue_.current().phase || !queue_.same_instance(pressed_, queue_.current()))
            pressed_ = {};
        if (!queue_.size()) {
            hide();
            setAccessibleName({});
            return;
        }
        const auto& entry = queue_.current();
        setAccessibleName(QString::fromLatin1(entry.app_id) + " · " + summary());
        show_app_.setVisible(running());
        raise();
        show();
        update();
        const auto action = geometry().topLeft() + show_app_.geometry().center();
        const auto close = geometry().topLeft() + close_card_.geometry().center();
        std::printf("MU5_CARD id=%s request=%llu phase=%u count=%u rect=%d,%d,%d,%d "
                    "show=%d,%d close=%d,%d deadline_ns=%llu\n",
                    entry.app_id, (unsigned long long)entry.request_id, unsigned(entry.phase), queue_.size(),
                    x(), y(), width(), height(), running() ? action.x() : -1, running() ? action.y() : -1,
                    close.x(), close.y(), (unsigned long long)queue_.deadline());
    }
    void paintEvent(QPaintEvent*) override {
        if (!queue_.size()) return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QColor(89, 118, 153));
        painter.setBrush(QColor(21, 34, 55));
        painter.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 10, 10);
        painter.setPen(Qt::NoPen);
        painter.setBrush(failed() ? QColor(255, 156, 128) :
                         running() ? QColor(110, 214, 210) : QColor(178, 197, 238));
        painter.drawEllipse(QPoint(15, 20), 5, 5);
        const int right = (running() ? show_app_ : close_card_).x() - 6;
        auto font = painter.font();
        font.setPixelSize(12);
        font.setWeight(QFont::DemiBold);
        painter.setFont(font);
        painter.setPen(QColor(243, 248, 255));
        const QString more = queue_.size() > 1 ? QStringLiteral("  +%1").arg(queue_.size() - 1) : QString();
        const int space = qMax(0, right - 28);
        painter.drawText(QRect(28, 3, space, 18), Qt::AlignVCenter | Qt::AlignLeft,
                         painter.fontMetrics().elidedText(summary() + more, Qt::ElideRight, space));
        font.setPixelSize(11);
        font.setWeight(QFont::Normal);
        painter.setFont(font);
        painter.setPen(QColor(187, 210, 242));
        painter.drawText(QRect(28, 20, space, 16), Qt::AlignVCenter | Qt::AlignLeft,
                         painter.fontMetrics().elidedText(QString::fromLatin1(queue_.current().app_id),
                                                          Qt::ElideMiddle, space));
    }

public:
    session_notifications(QWidget& desktop, session::u64 (*clock_ns)(),
                          std::function<void(session::record)> check)
        : QWidget(&desktop), clock_ns_(clock_ns) {
        hide();
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_ShowWithoutActivating);
        desktop.installEventFilter(this);
        arrange();
        show_app_.setObjectName(QStringLiteral("notification_show"));
        show_app_.setText(QStringLiteral("Show"));
        close_card_.setObjectName(QStringLiteral("notification_dismiss"));
        close_card_.setAccessibleName(QStringLiteral("Dismiss notification"));
        close_card_.setText(QStringLiteral("×"));
        for (auto* button : {&show_app_, &close_card_}) {
            button->setFocusPolicy(Qt::NoFocus);
            button->setCursor(Qt::PointingHandCursor);
            button->setStyleSheet("QToolButton{color:white;background:#334966;border:none;border-radius:7px;"
                                  "font-size:13px;} QToolButton:hover{background:#44638c;}"
                                  "QToolButton:pressed{background:#2461ab;}");
            connect(button, &QToolButton::pressed, this, [this] { pressed_ = queue_.current(); });
        }
        connect(&close_card_, &QToolButton::clicked, this, [this] {
            advance();
            if (pressed_.request_id) dismiss(pressed_);
        });
        connect(&show_app_, &QToolButton::clicked, this, [this, check = std::move(check)] {
            advance();
            if (queue_.same_running(pressed_, queue_.current())) check(pressed_);
        });
    }
    void post(const session::record& entry) {
        const unsigned before = queue_.size();
        if (queue_.post(entry, clock_ns_()) || queue_.size() != before) refresh();
    }
    void advance() {
        const unsigned before = queue_.size();
        if (!before) return;
        const auto now = clock_ns_();
        queue_.expire(now);
        if (before != queue_.size()) {
            std::printf("MU5_EXPIRE removed=%u count=%u observed_ns=%llu\n",
                        before - queue_.size(), queue_.size(), (unsigned long long)now);
            refresh();
        }
    }
    void dismiss(const session::record& target) {
        if (queue_.dismiss(target)) {
            std::printf("MU5_DISMISS id=%s request=%llu count=%u\n", target.app_id,
                        (unsigned long long)target.request_id, queue_.size());
            refresh();
        }
    }
    bool permits(const session::record& clicked, const session::response& reply,
                 const session::record& local) {
        advance();
        return queue_.permits(clicked, reply, local);
    }
    void clear() {
        const auto before = queue_.size();
        queue_.clear();
        refresh();
        std::printf("MU5_CLEAR removed=%u count=0\n", before);
    }
};

} // namespace mobius
