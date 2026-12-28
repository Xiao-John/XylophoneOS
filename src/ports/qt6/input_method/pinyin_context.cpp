// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "pinyin_context.hpp"
#include "candidate_bar.hpp"
#include <matrixsearch.h>

#include <QtCore/QCryptographicHash>
#include <QtCore/QFile>
#include <QtCore/QPointer>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtGui/QInputMethodEvent>
#include <QtGui/QKeyEvent>
#include <QtGui/QTextCharFormat>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QTextEdit>
#include <cstdio>

namespace mobius::input {
namespace {

constexpr int limit = 32;
constexpr int page_size = 5;
constexpr int max_choices = 100;
constexpr auto lexicon = ":/xos/dict_pinyin.dat";

bool editable(QWidget *widget) {
    if (!widget || !widget->isVisible() || !widget->isEnabled() ||
        !widget->testAttribute(Qt::WA_InputMethodEnabled)) return false;
    const auto restricted = Qt::ImhHiddenText | Qt::ImhSensitiveData |
                            Qt::ImhNoPredictiveText | Qt::ImhExclusiveInputMask;
    if (widget->inputMethodHints() & restricted) return false;
    if (const auto *line = qobject_cast<QLineEdit *>(widget))
        return !line->isReadOnly() && line->echoMode() == QLineEdit::Normal;
    if (const auto *plain = qobject_cast<QPlainTextEdit *>(widget)) return !plain->isReadOnly();
    if (const auto *rich = qobject_cast<QTextEdit *>(widget)) return !rich->isReadOnly();
    return false;
}

bool toggles(const QKeyEvent &event) {
    return event.key() == Qt::Key_Space && event.modifiers() == Qt::ControlModifier;
}

bool spelling(const QKeyEvent &event) {
    if (event.modifiers() != Qt::NoModifier || event.text().size() != 1) return false;
    const QChar ch = event.text().at(0);
    return ch >= QLatin1Char('a') && ch <= QLatin1Char('z');
}

bool composing_key(int key) {
    if (key >= Qt::Key_0 && key <= Qt::Key_9) return true;
    switch (key) {
    case Qt::Key_Space: case Qt::Key_Escape: case Qt::Key_Backspace:
    case Qt::Key_Return: case Qt::Key_Enter: case Qt::Key_Apostrophe:
    case Qt::Key_PageUp: case Qt::Key_PageDown: case Qt::Key_Minus: case Qt::Key_Equal:
    case Qt::Key_Left: case Qt::Key_Right: case Qt::Key_Up: case Qt::Key_Down:
        return true;
    default:
        return false;
    }
}

} // namespace

class pinyin_context::session {
    std::unique_ptr<ime_pinyin::MatrixSearch> decoder_;
    QPointer<candidate_bar> bar_;
    QSet<int> held_;
    QByteArray raw_;
    QString prefix_;
    QStringList words_;
    int consumed_ = 0;
    int selected_ = 0;
    bool enabled_ = false;
    bool inline_ = false;
    bool sending_ = false;

    bool ready() const {
        return focus && QApplication::focusWidget() == focus &&
               QGuiApplication::focusWindow() == focus->window()->windowHandle() && editable(focus);
    }

    bool load() {
        if (decoder_) return true;
        QFile dictionary(QString::fromLatin1(lexicon));
        if (!dictionary.open(QIODevice::ReadOnly) || dictionary.size() != 1068442 ||
            QCryptographicHash::hash(dictionary.readAll(), QCryptographicHash::Sha256).toHex() !=
                "6bf0bbde4e3134cce38d08524a9f4dc1af40435243c8e36b38eb68d1e14462b2") return false;
        auto instance = std::make_unique<ime_pinyin::MatrixSearch>();
        if (!instance->init(lexicon) || instance->is_user_dictionary_enabled()) return false;
        decoder_ = std::move(instance);
        return true;
    }

    candidate_bar *panel() {
        QWidget *owner = focus->window();
        if (bar_ && bar_->parentWidget() != owner) delete bar_.data();
        if (!bar_) bar_ = new candidate_bar(owner, [this](int i) { select(i); });
        return bar_;
    }

    QRect caret() const {
        const QRect r = QGuiApplication::inputMethod()->cursorRectangle().toAlignedRect();
        if (r.height() > 0) return r;
        const auto local = focus->inputMethodQuery(Qt::ImCursorRectangle).toRect();
        return local.translated(focus->mapTo(focus->window(), QPoint()));
    }

    QString preedit() const {
        return prefix_ + QString::fromLatin1(raw_.constData() + consumed_, raw_.size() - consumed_);
    }

    void finish(const QString &text, const char *why) {
        if (bar_) bar_->hide();
        if (raw_.isEmpty()) return;
        const bool deliver = inline_ || !text.isEmpty();
        raw_.clear();
        prefix_.clear();
        words_.clear();
        consumed_ = selected_ = 0;
        inline_ = false;
        decoder_->reset_search();
        if (focus && deliver) {
            QScopedValueRollback guard(sending_, true);
            QInputMethodEvent event;
            if (!text.isEmpty()) event.setCommitString(text);
            QCoreApplication::sendEvent(focus, &event);
        }
        std::printf("[qpa-pinyin] %s characters=%d\n", why, int(text.size()));
    }

    void show_page(bool full = false) {
        const int page = selected_ / page_size;
        const int pages = (int(words_.size()) + page_size - 1) / page_size;
        const auto label = (full ? QStringLiteral("32/32  ") : QStringLiteral("拼音  ")) + preedit();
        const auto counter = pages ? QStringLiteral("%1/%2").arg(page + 1).arg(pages) : QString();
        const auto anchor = caret();
        panel()->present(anchor, label, words_.mid(page * page_size, page_size),
                         selected_ % page_size, counter);
        const auto bounds = bar_->geometry();
        std::printf("[qpa-pinyin] preedit bytes=%d choices=%d page=%d selected=%d "
                    "panel=%d,%d,%d,%d caret=%d,%d,%d,%d\n", int(raw_.size()),
                    int(words_.size()), page + 1, selected_ % page_size + 1,
                    bounds.x(), bounds.y(), bounds.width(), bounds.height(),
                    anchor.x(), anchor.y(), anchor.width(), anchor.height());
    }

    void refresh() {
        selected_ = 0;
        words_.clear();
        decoder_->reset_search();
        const size_t left = size_t(raw_.size() - consumed_);
        // Do not silently discard an undecodable suffix on selection.
        if (decoder_->search(raw_.constData() + consumed_, left) == left) {
            const auto count = qMin<size_t>(decoder_->get_candidate_num(), max_choices);
            for (size_t i = 0; i < count; ++i) {
                ime_pinyin::char16 buffer[ime_pinyin::kMaxSearchSteps + 1] = {};
                if (!decoder_->get_candidate(i, buffer, std::size(buffer))) break;
                QString word;
                for (auto value : buffer) {
                    if (!value) break;
                    word += QChar(value);
                }
                if (word.isEmpty() || !word.isValidUtf16()) break;
                words_.append(word);
            }
        }
        // Qt text controls remove an active selection upon the first preedit
        // event. Keep it intact until commit by composing in the bar in that case.
        if (inline_) {
            const QString pending = preedit();
            QTextCharFormat format;
            format.setFontUnderline(true);
            QInputMethodEvent event(pending, {
                {QInputMethodEvent::TextFormat, 0, int(pending.size()), QTextFormat(format)},
                {QInputMethodEvent::Cursor, int(pending.size()), 1, QVariant()}
            });
            QScopedValueRollback guard(sending_, true);
            QCoreApplication::sendEvent(focus, &event);
        }
        if (ready() && !raw_.isEmpty()) show_page();
        else cancel("focus");
    }

    void select(int in_page) {
        if (!ready()) { cancel("focus"); return; }
        const int index = selected_ / page_size * page_size + in_page;
        if (index < 0 || index >= words_.size()) return;
        const QString word = words_.at(index);
        const ime_pinyin::uint16 *boundaries = nullptr;
        const size_t syllables = decoder_->get_spl_start(boundaries);
        // Other candidates may cover just the first syllable(s). Keep the
        // remaining spelling active rather than truncating the user's input.
        if (boundaries && size_t(word.size()) < syllables) {
            const int n = boundaries[word.size()];
            if (n <= 0 || n >= raw_.size() - consumed_) return;
            consumed_ += n;
            prefix_ += word;
            refresh();
        } else {
            finish(prefix_ + word, "commit");
        }
    }

    void press(const QKeyEvent &event) {
        const int key = event.key();
        if (toggles(event)) {
            if (held_.contains(key)) return;
            cancel("toggle");
            if (!enabled_ && !load()) {
                qWarning("XOS PinyinIME dictionary unavailable");
                panel()->present(caret(), QStringLiteral("Pinyin unavailable"), {}, -1, {}, true);
                return;
            }
            enabled_ = !enabled_;
            panel()->present(caret(), enabled_ ? QStringLiteral("拼音") : QStringLiteral("ABC"),
                             {}, -1, {}, true);
            std::printf("[qpa-pinyin] enabled=%d\n", int(enabled_));
        } else if (spelling(event) || key == Qt::Key_Apostrophe) {
            if (raw_.size() >= limit) { show_page(true); return; }
            if (raw_.isEmpty())
                inline_ = focus->inputMethodQuery(Qt::ImCurrentSelection).toString().isEmpty();
            if (key == Qt::Key_Apostrophe && raw_.endsWith('\'')) return;
            raw_.append(key == Qt::Key_Apostrophe ? '\'' : event.text().at(0).toLatin1());
            refresh();
        } else if (key == Qt::Key_Escape) {
            cancel("escape");
        } else if (key == Qt::Key_Backspace) {
            if (raw_.size() == 1) { cancel("erase"); return; }
            raw_.chop(1);
            if (consumed_ >= raw_.size()) {
                consumed_ = 0;
                prefix_.clear();
            }
            refresh();
        } else if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            finish(preedit(), "literal");
        } else if (key == Qt::Key_Space) {
            if (words_.isEmpty()) finish(preedit(), "literal");
            else select(selected_ % page_size);
        } else if (key >= Qt::Key_0 && key <= Qt::Key_9) {
            if (key >= Qt::Key_1 && key <= Qt::Key_5) select(key - Qt::Key_1);
        } else if (!words_.isEmpty()) {
            const int end = int(words_.size()) - 1;
            const int base = selected_ / page_size * page_size;
            switch (key) {
            case Qt::Key_Minus: case Qt::Key_PageUp: case Qt::Key_Left:
                selected_ = qMax(0, base - page_size);
                break;
            case Qt::Key_Equal: case Qt::Key_PageDown: case Qt::Key_Right:
                if (base + page_size <= end) selected_ = base + page_size;
                break;
            case Qt::Key_Up: selected_ = qMax(0, selected_ - 1); break;
            case Qt::Key_Down: selected_ = qMin(end, selected_ + 1); break;
            }
            show_page();
        }
    }

public:
    QPointer<QWidget> focus;
    bool filtering = false;
    ~session() { delete bar_.data(); }

    void cancel(const char *why) {
        finish({}, why);
    }

    void reset(const char *why) {
        held_.clear();
        if (!sending_) cancel(why);
    }

    void commit() {
        if (sending_ || raw_.isEmpty()) return;
        if (!ready()) cancel("focus");
        else finish(words_.isEmpty() ? preedit() : prefix_ + words_.first(), "commit");
    }

    void update() {
        if (sending_ || raw_.isEmpty()) return;
        if (!ready()) cancel("focus");
        else if (bar_) bar_->position_at(caret());
    }

    bool filter(QObject *object, QEvent *event) {
        if (!focus || sending_) return false;
        const auto type = event->type();
        if (type == QEvent::FocusOut || type == QEvent::WindowDeactivate || type == QEvent::Hide) {
            if (object == focus || object == focus->window()) reset("focus");
            return false;
        }
        if (type == QEvent::MouseButtonPress && object->isWidgetType() && object != bar_) {
            cancel("pointer");
            return false;
        }
        if (type == QEvent::Resize || type == QEvent::Move) {
            if (object == focus || object == focus->window()) update();
            return false;
        }
        if (object != focus || (type != QEvent::KeyPress && type != QEvent::KeyRelease &&
                                type != QEvent::ShortcutOverride)) return false;
        auto *key = static_cast<QKeyEvent *>(event);
        if (type == QEvent::KeyRelease) {
            if (!held_.remove(key->key())) return false;
            key->accept();
            return true;
        }
        if (!ready()) { reset("focus"); return false; }
        const bool handled = toggles(*key) || (enabled_ &&
            (spelling(*key) || (!raw_.isEmpty() && key->modifiers() == Qt::NoModifier &&
                               composing_key(key->key()))));
        if (!handled) {
            if (raw_.isEmpty() || key->key() == Qt::Key_Shift || key->key() == Qt::Key_Control ||
                key->key() == Qt::Key_Alt || key->key() == Qt::Key_Meta) return false;
            if (key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
                cancel("shortcut");
            else if (type == QEvent::KeyPress) {
                if (!key->text().isEmpty() && key->text().at(0).isPrint()) commit();
                else cancel("navigation");
            }
            return false;
        }
        key->accept();
        if (type == QEvent::KeyPress) {
            press(*key);
            held_.insert(key->key());
        }
        return true;
    }
};

pinyin_context::pinyin_context() : state_(std::make_unique<session>()) {}
pinyin_context::~pinyin_context() = default;

bool pinyin_context::isValid() const { return true; }

void pinyin_context::setFocusObject(QObject *object) {
    if (!state_->filtering && QCoreApplication::instance()) {
        QCoreApplication::instance()->installEventFilter(this);
        state_->filtering = true;
    }
    if (object != state_->focus) {
        state_->reset("focus");
        state_->focus = qobject_cast<QWidget *>(object);
    }
}

void pinyin_context::reset() { state_->reset("reset"); }
void pinyin_context::commit() { state_->commit(); }
void pinyin_context::update(Qt::InputMethodQueries) { state_->update(); }

bool pinyin_context::eventFilter(QObject *object, QEvent *event) {
    return state_->filter(object, event);
}

} // namespace mobius::input
