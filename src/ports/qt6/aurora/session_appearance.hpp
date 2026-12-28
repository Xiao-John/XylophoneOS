// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "theme.hpp"
#include <QApplication>
#include <QDynamicPropertyChangeEvent>
#include <QFont>
#include <QVariant>
#include <functional>
#include <utility>

namespace aurora {
// QPA posts a single, process-wide property on the GUI thread. Keep ownership
// with the widget that consumes the change, including during normal teardown.
class session_appearance final : public QObject {
    std::function<void(bool)> apply_;
    void refresh() {
        const auto value = qApp->property("xosAppearanceScheme");
        if (value.metaType().id() != QMetaType::Int || (value.toInt() != 0 && value.toInt() != 1)) return;
        auto current = preferences();
        const bool daybreak = value.toInt() == 1;
        const auto next = daybreak ? Scheme::daybreak : Scheme::midnight;
        if (current.scheme == next) return;
        current.scheme = next;
        const QFont font = qApp->font();
        set_preferences(current);
        if (qApp->font() != font) qApp->setFont(font);
        apply_(daybreak);
    }
    bool eventFilter(QObject *target, QEvent *event) override {
        if (target == qApp && event->type() == QEvent::DynamicPropertyChange &&
            static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName() == "xosAppearanceScheme")
            refresh();
        return false;
    }
public:
    session_appearance(QObject *owner, std::function<void(bool)> apply)
        : QObject(owner), apply_(std::move(apply)) {
        qApp->installEventFilter(this);
        refresh();
    }
};
} // namespace aurora
