// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include <qpa/qplatforminputcontext.h>
#include <memory>

namespace mobius::input {

class pinyin_context final : public QPlatformInputContext {
    class session;
    std::unique_ptr<session> state_;

public:
    pinyin_context();
    ~pinyin_context() override;
    bool isValid() const override;
    void setFocusObject(QObject *object) override;
    void update(Qt::InputMethodQueries queries) override;
    void reset() override;
    void commit() override;

protected:
    bool eventFilter(QObject *object, QEvent *event) override;
};

} // namespace mobius::input
