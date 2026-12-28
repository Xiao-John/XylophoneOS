// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include "picker_files.hpp"
#include "../aurora/aurora.hpp"
#include <QtCore/QTimer>
#include <QtGui/QKeyEvent>
#include <QtWidgets/QBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <functional>

namespace xos_editor::picker {

// Inline on the existing window surface, including on Widgets builds without
// QFileDialog. No nested event loop or second top-level window is required.
class file_picker final : public aurora::panel {
    listing listing_;
    QLabel *heading_, *location_, *feedback_;
    QLineEdit* name_;
    QListWidget* rows_;
    QPushButton *up_, *accept_, *cancel_;
    bool saving_ = false;
    bool clear_error_on_edit_ = false;
    std::function<void(selection)> chosen_;

    static QIcon icon(bool directory) {
        QPixmap image(22, 22);
        image.fill(Qt::transparent);
        QPainter pen(&image);
        pen.setRenderHint(QPainter::Antialiasing);
        pen.setPen(Qt::NoPen);
        if (directory) {
            pen.setBrush(QColor("#6785d7"));
            pen.drawRoundedRect(1, 4, 10, 7, 2, 2);
            pen.drawRoundedRect(1, 6, 20, 12, 2, 2);
            pen.setBrush(QColor("#90b7ff"));
            pen.drawRoundedRect(1, 8, 20, 11, 2, 2);
        } else {
            pen.setBrush(QColor("#b5deda"));
            pen.drawRoundedRect(4, 2, 14, 18, 2, 2);
            pen.setPen(QPen(QColor("#426685"), 1.3));
            for (int y : {7, 10, 13}) pen.drawLine(7, y, y == 13 ? 12 : 15, y);
        }
        pen.end();
        return QIcon(image);
    }

    void position_labels() {
        const auto& path = listing_.current.path;
        location_->setText(location_->fontMetrics().elidedText(path, Qt::ElideLeft, location_->width()));
    }

    void report() {
        if (!isVisible()) return;
        position_labels();
        auto point = [](const char* key, QWidget* widget) {
            const auto xy = widget->mapToGlobal(widget->rect().center());
            std::printf("EDITOR_POINT picker_%s=%d,%d\n", key, xy.x(), xy.y());
        };
        point("cancel", cancel_);
        point("accept", accept_);
        point("up", up_);
        if (saving_) point("name", name_);
        for (int i = 0; i < rows_->count() && i < 8; ++i) {
            const auto cell = rows_->visualItemRect(rows_->item(i));
            if (!rows_->viewport()->rect().contains(cell.center())) continue;
            const auto xy = rows_->viewport()->mapToGlobal(cell.center());
            std::printf("EDITOR_POINT picker_row_%d=%d,%d\n", i, xy.x(), xy.y());
        }
        std::printf("EDITOR_PICKER_READY mode=%s count=%d folder=%u\n",
                    saving_ ? "save" : "open", rows_->count(), listing_.current.inode);
    }

    void update_action() {
        const int row = rows_->currentRow();
        const bool folder_selected = row >= 0 && listing_.items.at(row).directory;
        accept_->setText(folder_selected ? QStringLiteral("Open folder") :
                         saving_ ? QStringLiteral("Save") : QStringLiteral("Open"));
        accept_->setEnabled(listing_.current.inode && (folder_selected ||
                            (saving_ ? !name_->text().isEmpty() : row >= 0)));
    }

    void show_hint() {
        clear_error_on_edit_ = false;
        feedback_->setStyleSheet("font-size: 12px; color: #98b5ce;");
        feedback_->setText(saving_ ? QStringLiteral("Use a new name. Existing files are kept.") :
            rows_->count() ? QStringLiteral("Choose a UTF-8 note up to 1 MiB.") :
                             QStringLiteral("This folder is empty."));
    }

    void navigate(const folder& target) {
        listing next;
        const auto error = scan(target, next);
        rows_->clear();
        if (error.isEmpty()) listing_ = std::move(next);
        else listing_ = {folder{target.path}, {}};
        const auto folder_icon = icon(true), text_icon = icon(false);
        for (const auto& entry : listing_.items) {
            auto* row = new QListWidgetItem(entry.directory ? folder_icon : text_icon, entry.name, rows_);
            row->setSizeHint(QSize(1, 32));
        }
        up_->setEnabled(target.path != home);
        if (!error.isEmpty()) show_error(error);
        else show_hint();
        if (saving_) {
            rows_->setCurrentRow(-1);
            name_->setFocus();
            name_->selectAll();
        } else {
            if (rows_->count()) rows_->setCurrentRow(0);
            rows_->setFocus();
        }
        update_action();
        QTimer::singleShot(0, this, [this] { report(); });
    }

    void choose() {
        if (!accept_->isEnabled()) return;
        const int row = rows_->currentRow();
        if (row >= 0) {
            const auto& entry = listing_.items.at(row);
            if (entry.directory) {
                navigate({listing_.current.path + '/' + entry.name, entry.inode});
                return;
            }
            if (!saving_) {
                chosen_({listing_.current, entry.name, entry.inode});
                return;
            }
        }
        if (saving_) chosen_({listing_.current, name_->text()});
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == rows_ && event->type() == QEvent::KeyPress) {
            const auto* key = static_cast<QKeyEvent*>(event);
            if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) &&
                !(key->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
                if (!key->isAutoRepeat()) choose();
                return true;
            }
        }
        return aurora::panel::eventFilter(watched, event);
    }

    void resizeEvent(QResizeEvent* event) override {
        aurora::panel::resizeEvent(event);
        QTimer::singleShot(0, this, [this] { position_labels(); });
    }

public:
    file_picker(aurora::canvas* parent, std::function<void(selection)> chosen,
                std::function<void()> cancel)
        : aurora::panel(parent, 22, true), chosen_(std::move(chosen)) {
        setObjectName("file_picker");
        auto* body = new QVBoxLayout(this);
        body->setContentsMargins(18, 14, 18, 14);
        body->setSpacing(8);
        auto* top = new QHBoxLayout;
        heading_ = new QLabel;
        heading_->setStyleSheet("font-size: 17px; font-weight: 600; color: #e2ebff;");
        up_ = new aurora::button("Up");
        auto* refresh = new aurora::button("Refresh");
        up_->setObjectName("picker_up");
        refresh->setObjectName("picker_refresh");
        up_->setFixedWidth(52);
        refresh->setFixedWidth(82);
        top->addWidget(heading_, 1);
        top->addWidget(up_);
        top->addWidget(refresh);
        body->addLayout(top);
        location_ = new QLabel;
        location_->setTextFormat(Qt::PlainText);
        location_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        location_->setStyleSheet("font-size: 12px; color: #a2bddb;");
        body->addWidget(location_);
        rows_ = new QListWidget;
        rows_->setObjectName("picker_rows");
        rows_->installEventFilter(this);
        rows_->setContextMenuPolicy(Qt::NoContextMenu);
        rows_->setIconSize(QSize(22, 22));
        rows_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        rows_->setTextElideMode(Qt::ElideMiddle);
        rows_->setStyleSheet(
            "QListWidget { background:#121c31; color:#e1eafa; font-size:14px; padding:4px; "
            "border:1px solid #334366; border-radius:12px; outline:0; }"
            "QListWidget:focus { border-color:#7a9acd; }"
            "QListWidget::item { padding:0 6px; border-radius:6px; }"
            "QListWidget::item:hover { background:#233456; }"
            "QListWidget::item:selected { background:#394f7f; color:white; }");
        body->addWidget(rows_, 1);
        name_ = new QLineEdit;
        name_->setObjectName("picker_name");
        name_->setPlaceholderText("New filename");
        name_->setMaxLength(xos::file::max_name);
        name_->setContextMenuPolicy(Qt::NoContextMenu);
        body->addWidget(name_);
        feedback_ = new QLabel;
        feedback_->setObjectName("picker_feedback");
        feedback_->setTextFormat(Qt::PlainText);
        feedback_->setWordWrap(true);
        body->addWidget(feedback_);
        auto* actions = new QHBoxLayout;
        cancel_ = new aurora::button("Cancel");
        cancel_->setObjectName("picker_cancel");
        accept_ = new aurora::button("Open", true);
        accept_->setObjectName("picker_accept");
        accept_->setFixedWidth(122);
        cancel_->setFixedWidth(98);
        actions->addStretch();
        actions->addWidget(cancel_);
        actions->addWidget(accept_);
        body->addLayout(actions);
        connect(cancel_, &QPushButton::clicked, this, std::move(cancel));
        connect(accept_, &QPushButton::clicked, this, [this] { choose(); });
        connect(up_, &QPushButton::clicked, this, [this] {
            navigate({listing_.current.path.section('/', 0, -2)});
        });
        connect(refresh, &QPushButton::clicked, this, [this] { navigate({listing_.current.path}); });
        connect(rows_, &QListWidget::itemClicked, this, [this] { rows_->setFocus(); });
        connect(rows_, &QListWidget::itemActivated, this, [this] { choose(); });
        connect(rows_, &QListWidget::currentRowChanged, this, [this](int row) {
            if (saving_ && row >= 0 && !listing_.items.at(row).directory)
                name_->setText(listing_.items.at(row).name);
            update_action();
        });
        connect(name_, &QLineEdit::textChanged, this, [this] {
            if (clear_error_on_edit_) show_hint();
        });
        connect(name_, &QLineEdit::textEdited, this, [this] {
            rows_->setCurrentRow(-1);
            update_action();
        });
        connect(name_, &QLineEdit::returnPressed, this, [this] { choose(); });
        hide();
    }

    void begin(bool save_as, const QString& suggested) {
        saving_ = save_as;
        heading_->setText(saving_ ? QStringLiteral("Save a copy") : QStringLiteral("Open a note"));
        name_->setVisible(saving_);
        name_->setText(suggested.isEmpty() ? QStringLiteral("Untitled.txt") : suggested);
        show();
        navigate({listing_.current.path});
    }

    bool saving() const { return saving_; }

    void show_error(const QString& error) {
        // A different name starts a new save attempt. Folder errors persist
        // until a successful refresh or navigation restores the listing.
        clear_error_on_edit_ = saving_ && listing_.current.inode;
        feedback_->setStyleSheet("font-size: 12px; color: #ffc195;");
        feedback_->setText(error);
        std::printf("EDITOR_PICKER_ERROR %s\n", error.toUtf8().constData());
        if (saving_) {
            name_->setFocus();
            name_->selectAll();
        }
    }
};

} // namespace xos_editor::picker
