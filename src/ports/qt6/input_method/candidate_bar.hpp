// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include <QtCore/QTimer>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtWidgets/QWidget>
#include <functional>

namespace mobius::input {

// A non-native child in the editor's own backing store. The caret remains
// focused and Interactium never needs another top-level window for candidates.
class candidate_bar final : public QWidget {
    QTimer timeout_;
    QString label_;
    QString counter_;
    QStringList words_;
    QList<QRect> cells_;
    int selected_ = -1;
    int pressed_ = -1;
    std::function<void(int)> choose_;

    int hit(QPoint point) const {
        for (int i = 0; i < cells_.size(); ++i)
            if (cells_[i].contains(point)) return i;
        return -1;
    }
    void mousePressEvent(QMouseEvent *event) override {
        pressed_ = event->button() == Qt::LeftButton ? hit(event->position().toPoint()) : -1;
        event->accept();
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        const int item = pressed_;
        pressed_ = -1;
        event->accept();
        if (event->button() == Qt::LeftButton && item >= 0 && item == hit(event->position().toPoint())) {
            // Committing can destroy the edited widget and its children.
            const auto select = choose_;
            select(item);
        }
    }
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QColor(155, 173, 198));
        painter.setBrush(QColor(248, 250, 255));
        painter.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 7, 7);
        const QFontMetrics metrics(painter.font());
        const int hint_width = counter_.isEmpty() ? 0 : metrics.horizontalAdvance(counter_) + 12;
        painter.setPen(QColor(55, 67, 95));
        QRect title(9, 2, qMax(0, width() - hint_width - 18), 24);
        painter.drawText(title, Qt::AlignVCenter | Qt::AlignLeft,
                         metrics.elidedText(label_, Qt::ElideMiddle, title.width()));
        if (!counter_.isEmpty()) {
            painter.setPen(QColor(76, 94, 122));
            painter.drawText(QRect(width() - hint_width - 9, 2, hint_width, 24),
                             Qt::AlignVCenter | Qt::AlignRight, counter_);
        }
        for (int i = 0; i < cells_.size(); ++i) {
            const auto box = cells_[i].adjusted(1, 0, -1, 0);
            if (selected_ == i) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(34, 89, 184));
                painter.drawRoundedRect(box, 5, 5);
                painter.setPen(Qt::white);
            } else {
                painter.setPen(QColor(27, 39, 64));
            }
            const auto label = QString::number(i + 1) + QLatin1Char(' ') + words_[i];
            painter.drawText(box, Qt::AlignCenter,
                             metrics.elidedText(label, Qt::ElideRight, qMax(0, box.width() - 4)));
        }
    }

public:
    candidate_bar(QWidget *owner, std::function<void(int)> callback)
        : QWidget(owner), choose_(std::move(callback)) {
        setObjectName(QStringLiteral("mobius_pinyin_candidates"));
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_NoMousePropagation);
        QFont body(QStringLiteral("Mobius Han"));
        body.setPixelSize(15);
        setFont(body);
        timeout_.setSingleShot(true);
        connect(&timeout_, &QTimer::timeout, this, &QWidget::hide);
    }

    void position_at(QRect caret) {
        const auto area = parentWidget()->rect();
        const bool has_row = !words_.isEmpty();
        const int w = qMin(area.width(), has_row ? 430 : qMax(72, fontMetrics().horizontalAdvance(label_) + 20));
        const int h = qMin(area.height(), has_row ? 59 : 28);
        int y = caret.bottom() + 4;
        if (y + h > area.height()) y = caret.top() - h - 4;
        setGeometry(qBound(0, caret.left(), area.width() - w),
                    qBound(0, y, area.height() - h), w, h);
        cells_.clear();
        if (has_row) {
            // Long phrases get extra space. Narrow windows divide the remaining
            // pixels between the other cells and elide only at paint time.
            const int usable = qMax(0, w - 8);
            const int count = int(words_.size());
            const int first = count == 1 ? usable :
                qBound(usable / count, fontMetrics().horizontalAdvance(words_[0]) + 32, usable / 2);
            int x = 4;
            for (int i = 0; i < count; ++i) {
                const int end = i == 0 ? 4 + first : 4 + first + i * (usable - first) / (count - 1);
                cells_.append(QRect(x, 26, end - x, 28));
                x = end;
            }
        }
        update();
    }

    void present(QRect caret, const QString &label, const QStringList &words = {},
                 int selected = -1, const QString &counter = {}, bool transient = false) {
        timeout_.stop();
        label_ = label;
        words_ = words;
        selected_ = selected;
        pressed_ = -1;
        counter_ = counter;
        position_at(caret);
        raise();
        show();
        if (transient) timeout_.start(950);
    }
};

} // namespace mobius::input
