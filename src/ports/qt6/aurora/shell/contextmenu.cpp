// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "contextmenu.h"

#include <QApplication>
#include <QFile>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QTimer>

namespace {
QPointer<ContextMenu> activeContextMenu;
}

ContextMenu::ContextMenu(QWidget *desktop, QWidget *parent)
    : QWidget(parent ? parent : desktop), m_desktop(desktop), m_animation(this)
{
    setWindowFlags(Qt::Popup | Qt::FramelessWindowHint);
    setObjectName(QStringLiteral("ContextMenu"));
    setAttribute(Qt::WA_TranslucentBackground);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    hide();
    m_animation.setDuration(220);
    m_animation.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_animation, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        m_progress = value.toReal();
        update();
    });
    connect(&m_animation, &QVariantAnimation::finished, this, [this] {
        if (m_closing) {
            m_closing = false;
            hide();
        }
    });
}

QVector<ContextMenu::Item> ContextMenu::mainItems() const
{
    if (m_kind == Kind::Desktop || m_kind == Kind::Directory) {
        return {{QStringLiteral("view"), QStringLiteral("View"), true},
                {QStringLiteral("create"), QStringLiteral("Create"), true},
                {QStringLiteral("setting"), QStringLiteral("Setting")},
                {QStringLiteral("open-terminal"), QStringLiteral("Open in Terminal")}};
    }

    QVector<Item> items{{QStringLiteral("file-open"), QStringLiteral("Open")}};
    if (m_kind == Kind::File)
        items.append({QStringLiteral("file-open-as"), QStringLiteral("Open As")});
    items.append({QStringLiteral("file-quick-look"), QStringLiteral("Quick look")});
    items.append({QStringLiteral("file-copy-address"), QStringLiteral("Copy Address")});
    items.append({QStringLiteral("file-rename"), QStringLiteral("Rename")});
    items.append({QStringLiteral("file-compress"), QStringLiteral("Compress"), true});
    items.append({QStringLiteral("file-delete"), QStringLiteral("Delete")});
    items.append({QStringLiteral("file-config"), QStringLiteral("Config")});
    return items;
}

QVector<ContextMenu::Item> ContextMenu::submenuItems() const
{
    if (m_kind == Kind::Desktop || m_kind == Kind::Directory) {
        if (m_submenuRow == 0) {
            QVector<Item> items{{QStringLiteral("view-small"), QStringLiteral("Small icons")},
                                {QStringLiteral("view-medium"), QStringLiteral("Medium icons")},
                                {QStringLiteral("view-large"), QStringLiteral("Large icons")}};
            if (m_kind == Kind::Directory)
                items.append({QStringLiteral("view-list"), QStringLiteral("List")});
            return items;
        }
        if (m_submenuRow == 1)
            return {{QStringLiteral("create-text"), QStringLiteral("Text Document")},
                    {QStringLiteral("create-folder"), QStringLiteral("Folder")}};
        return {};
    }
    if (m_submenuRow == 5 && m_kind == Kind::File)
        return {{QStringLiteral("file-compress-none"), QStringLiteral("No available software"), false, false}};
    if (m_submenuRow == 4 && m_kind == Kind::Folder)
        return {{QStringLiteral("file-compress-none"), QStringLiteral("No available software"), false, false}};
    return {};
}

int ContextMenu::submenuTriggerRow() const
{
    if (m_kind == Kind::Desktop || m_kind == Kind::Directory)
        return m_hovered == 0 || m_hovered == 1 ? m_hovered : -1;
    const int compressRow = m_kind == Kind::File ? 5 : 4;
    return m_hovered == compressRow ? compressRow : -1;
}

bool ContextMenu::hasQuickActions() const
{
    return m_kind == Kind::Folder || m_kind == Kind::File;
}

bool ContextMenu::hasPasteAction() const
{
    return m_pasteEnabled && (m_kind == Kind::Desktop || m_kind == Kind::Directory);
}

int ContextMenu::quickActionCount() const
{
    return hasQuickActions() ? 3 : (hasPasteAction() ? 1 : 0);
}

QStringList ContextMenu::mainActionIds() const
{
    QStringList ids;
    for (const auto &item : mainItems())
        ids.append(item.id);
    return ids;
}

QStringList ContextMenu::submenuActionIds() const
{
    QStringList ids;
    for (const auto &item : submenuItems())
        ids.append(item.id);
    return ids;
}

bool ContextMenu::actionEnabled(const QString &action) const
{
    if (action == QStringLiteral("file-paste"))
        return m_pasteEnabled;
    for (const auto &item : mainItems())
        if (item.id == action)
            return item.enabled;
    for (const auto &item : submenuItems())
        if (item.id == action)
            return item.enabled;
    return false;
}

QRect ContextMenu::actionRect(const QString &action) const
{
    if (action == QStringLiteral("file-copy") || action == QStringLiteral("file-share") ||
        action == QStringLiteral("file-paste")) {
        if (action == QStringLiteral("file-paste") && !hasQuickActions())
            return QRect(panelRect(false).left() + m_margin, m_margin,
                         m_width - 2 * m_margin, m_header);
        const int index = action == QStringLiteral("file-copy") ? 0 :
                          action == QStringLiteral("file-share") ? 1 : 2;
        const int cell = (m_width - 2 * m_margin) / 3;
        const int left = panelRect(false).left() + m_margin + index * cell;
        return QRect(left, m_margin, cell, m_header);
    }
    const auto main = mainItems();
    for (int i = 0; i < main.size(); ++i)
        if (main[i].id == action)
            return QRect(panelRect(false).left() + m_margin, mainListTop() + i * m_row,
                         m_width - 2 * m_margin, m_row);
    const auto sub = submenuItems();
    for (int i = 0; i < sub.size(); ++i)
        if (sub[i].id == action && m_submenuVisible)
            return QRect((m_submenuLeft ? 0 : m_width) + m_margin,
                         submenuTop() + m_margin + i * m_row, m_width - 2 * m_margin, m_row);
    return {};
}

void ContextMenu::openAt(const QPoint &global, Kind kind, bool pasteEnabled)
{
    if (activeContextMenu && activeContextMenu != this)
        activeContextMenu->closeImmediately();
    activeContextMenu = this;
    m_animation.stop();
    m_closing = false;
    m_kind = kind;
    m_anchor = global;
    m_progress = 0;
    m_pasteEnabled = pasteEnabled;
    m_scale = qMax(1, qRound(m_desktop->height() / 768.0 * 1000));
    m_width = qRound(220.0 * m_scale / 1000.0);
    m_radius = qRound(18.0 * m_scale / 1000.0);
    m_margin = qRound(8.0 * m_scale / 1000.0);
    m_row = qRound(40.0 * m_scale / 1000.0);
    m_header = qRound(70.0 * m_scale / 1000.0);
    m_hovered = m_subHovered = m_headerHovered = m_submenuRow = -1;
    m_submenuVisible = m_submenuLeft = false;

    const QPoint local = m_desktop->mapFromGlobal(global);
    const int x = qBound(0, local.x(), qMax(0, m_desktop->width() - m_width));
    const int y = qBound(0, local.y(), qMax(0, m_desktop->height() - mainPanelHeight()));
    m_initialPosition = QPoint(x, y);
    setGeometry(m_desktop->mapToGlobal(QPoint(x, y)).x(), m_desktop->mapToGlobal(QPoint(x, y)).y(),
                m_width, mainPanelHeight());
    qApp->installEventFilter(this);
    show();
    raise();
    setFocus(Qt::PopupFocusReason);
    m_animation.setStartValue(0.0);
    m_animation.setEndValue(1.0);
    m_animation.setDuration(220);
    m_animation.start();
}

void ContextMenu::dismiss()
{
    if (!isVisible() || m_closing)
        return;
    qApp->removeEventFilter(this);
    m_closing = true;
    m_submenuVisible = false;
    m_animation.stop();
    m_animation.setStartValue(m_progress);
    m_animation.setEndValue(0.0);
    m_animation.setDuration(170);
    m_animation.setEasingCurve(QEasingCurve::InCubic);
    m_animation.start();
}

void ContextMenu::closeImmediately()
{
    qApp->removeEventFilter(this);
    m_animation.stop();
    m_closing = false;
    m_submenuVisible = false;
    m_submenuRow = -1;
    if (activeContextMenu == this)
        activeContextMenu = nullptr;
    hide();
}

void ContextMenu::setPasteEnabled(bool enabled)
{
    if (m_pasteEnabled == enabled)
        return;
    m_pasteEnabled = enabled;
    if (!enabled && m_headerHovered == 2)
        m_headerHovered = -1;
    update();
}

int ContextMenu::mainListTop() const
{
    return m_margin + (quickActionCount() ? m_header + 8 : 0);
}

int ContextMenu::mainPanelHeight() const
{
    return mainListTop() + mainItems().size() * m_row + m_margin;
}

int ContextMenu::submenuPanelHeight() const
{
    return 2 * m_margin + submenuItems().size() * m_row;
}

int ContextMenu::submenuTop() const
{
    return mainListTop() + m_submenuRow * m_row - m_margin;
}

QRect ContextMenu::panelRect(bool submenu) const
{
    if (submenu)
        return QRect(m_submenuLeft ? 0 : m_width, submenuTop(), m_width, submenuPanelHeight());
    return QRect(m_submenuVisible && m_submenuLeft ? m_width : 0, 0, m_width, mainPanelHeight());
}

int ContextMenu::rowAt(const QPoint &point, bool submenu) const
{
    const QRect panel = panelRect(submenu);
    if (!panel.contains(point))
        return -1;
    if (submenu) {
        const int top = panel.top() + m_margin;
        const int row = (point.y() - top) / m_row;
        return point.y() >= top && row >= 0 && row < submenuItems().size() ? row : -1;
    }
    if (hasQuickActions() && point.y() >= m_margin && point.y() < m_margin + m_header)
        return -1;
    const int top = mainListTop();
    const int row = (point.y() - top) / m_row;
    return point.y() >= top && row >= 0 && row < mainItems().size() ? row : -1;
}

int ContextMenu::quickActionAt(const QPoint &point) const
{
    if (!quickActionCount() || point.y() < m_margin || point.y() >= m_margin + m_header)
        return -1;
    if (!hasQuickActions())
        return point.x() >= panelRect(false).left() + m_margin &&
               point.x() < panelRect(false).right() - m_margin ? 2 : -1;
    const int cell = (m_width - 2 * m_margin) / 3;
    const int localX = point.x() - panelRect(false).left() - m_margin;
    const int row = localX / qMax(1, cell);
    return localX >= 0 && row >= 0 && row < 3 ? row : -1;
}

void ContextMenu::updateSubmenuGeometry()
{
    if (m_submenuRow < 0 || submenuItems().isEmpty())
        return;
    const int fullWidth = 2 * m_width;
    const int expandedHeight = qMax(mainPanelHeight(), submenuTop() + submenuPanelHeight());
    m_submenuLeft = m_initialPosition.x() + fullWidth > m_desktop->width();
    int x = m_submenuLeft ? m_initialPosition.x() - m_width : m_initialPosition.x();
    x = qBound(0, x, qMax(0, m_desktop->width() - fullWidth));
    const int y = qBound(0, m_initialPosition.y(), qMax(0, m_desktop->height() - expandedHeight));
    m_submenuVisible = true;
    const QPoint globalOrigin = m_desktop->mapToGlobal(QPoint(x, y));
    setGeometry(globalOrigin.x(), globalOrigin.y(), fullWidth, expandedHeight);
}

void ContextMenu::collapseSubmenu()
{
    if (!m_submenuVisible)
        return;
    m_submenuVisible = false;
    m_submenuLeft = false;
    m_submenuRow = -1;
    const QPoint globalOrigin = m_desktop->mapToGlobal(m_initialPosition);
    setGeometry(globalOrigin.x(), globalOrigin.y(), m_width, mainPanelHeight());
}

void ContextMenu::hover(int row, bool submenu)
{
    m_headerHovered = -1;
    if (submenu) {
        m_subHovered = row;
        m_hovered = -1;
        update();
        return;
    }

    m_hovered = row;
    m_subHovered = -1;
    const auto items = mainItems();
    const bool expands = row >= 0 && row < items.size() && items[row].submenu;
    if (expands) {
        m_submenuRow = row;
        updateSubmenuGeometry();
    } else {
        collapseSubmenu();
    }
    update();
}

void ContextMenu::hoverQuickAction(int row)
{
    m_hovered = -1;
    m_subHovered = -1;
    m_headerHovered = row == 2 && !m_pasteEnabled ? -1 : row;
    collapseSubmenu();
    update();
}

void ContextMenu::drawPanel(QPainter &painter, const QRect &rect) const
{
    painter.setPen(QPen(QColor(0, 0, 0, 24), 1));
    painter.setBrush(QColor("#F6F6F6"));
    painter.drawRoundedRect(QRectF(rect).adjusted(.5, .5, -.5, -.5), m_radius, m_radius);
}

void ContextMenu::drawRow(QPainter &painter, const QRect &rect, const QString &label,
                          bool selected, bool arrow, bool enabled) const
{
    painter.save();
    if (!enabled)
        painter.setOpacity(painter.opacity() * .38);
    painter.setPen(Qt::NoPen);
    painter.setBrush(selected && enabled ? QColor("#168BFF") : Qt::transparent);
    painter.drawRoundedRect(rect, m_radius - m_margin, m_radius - m_margin);
    const bool quick = label == QStringLiteral("Copy") || label == QStringLiteral("Share") ||
                       label == QStringLiteral("Paste");
    if (quick)
        drawQuickIcon(painter, rect, label);
    painter.setPen(selected && enabled ? Qt::white : (enabled ? QColor("#202020") : QColor("#888888")));
    QFont f = font();
    f.setPixelSize(qMax(1, qRound(15 * m_scale / 1000.0)));
    painter.setFont(f);
    if (quick)
        painter.drawText(rect.adjusted(0, qRound(34 * m_scale / 1000.0), 0,
                                       -qRound(4 * m_scale / 1000.0)),
                         Qt::AlignHCenter | Qt::AlignVCenter, label);
    else
        painter.drawText(rect.adjusted(qRound(12 * m_scale / 1000.0), 0,
                                       -qRound(12 * m_scale / 1000.0), 0),
                         Qt::AlignVCenter | Qt::AlignLeft, label);
    if (arrow) {
        painter.setPen(QPen(QColor("#999"), qMax(1, qRound(1.8 * m_scale / 1000.0)),
                            Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QPoint center(rect.right() - qRound(12 * m_scale / 1000.0), rect.center().y());
        painter.drawLine(center + QPoint(-2, -4), center);
        painter.drawLine(center, center + QPoint(-2, 4));
    }
    painter.restore();
}

void ContextMenu::drawQuickIcon(QPainter &painter, const QRect &rect, const QString &label) const
{
    const QString key = label.toLower();
    if (!m_iconImages.contains(key)) {
        QFile file(QStringLiteral(":/aurora/icon/context/%1.svg").arg(key));
        if (file.open(QIODevice::ReadOnly)) {
            const QByteArray bytes = file.readAll();
            if (bytes.size() == 192 * 192 * 4)
                m_iconImages.insert(key, QImage(reinterpret_cast<const uchar *>(bytes.constData()),
                                                192, 192, 768, QImage::Format_ARGB32_Premultiplied).copy());
        }
    }
    const auto image = m_iconImages.value(key);
    if (image.isNull())
        return;
    const int size = qRound(22 * m_scale / 1000.0);
    painter.drawImage(QRect(rect.center().x() - size / 2, rect.top() + qRound(7 * m_scale / 1000.0),
                            size, size), image);
}

void ContextMenu::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    // Erase the old submenu and antialiased edges instead of retaining its pixels.
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(rect(), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setOpacity(m_progress);
    drawPanel(painter, panelRect(false));

    const int mainLeft = panelRect(false).left();
    if (hasQuickActions()) {
        const QStringList labels{QStringLiteral("Copy"), QStringLiteral("Share"), QStringLiteral("Paste")};
        const int cell = (m_width - 2 * m_margin) / 3;
        for (int i = 0; i < labels.size(); ++i) {
            const QRect rect(mainLeft + m_margin + i * cell, m_margin, cell, m_header);
            drawRow(painter, rect, labels[i], m_headerHovered == i, false, i != 2 || m_pasteEnabled);
        }
    } else if (hasPasteAction()) {
        const QRect rect(mainLeft + m_margin, m_margin, m_width - 2 * m_margin, m_header);
        drawRow(painter, rect, QStringLiteral("Paste"), m_headerHovered == 2, false, true);
    }

    const auto items = mainItems();
    for (int i = 0; i < items.size(); ++i) {
        const QRect rect(mainLeft + m_margin, mainListTop() + i * m_row,
                         m_width - 2 * m_margin, m_row);
        drawRow(painter, rect, items[i].label, m_hovered == i, items[i].submenu, items[i].enabled);
    }

    if (m_submenuVisible) {
        drawPanel(painter, panelRect(true));
        const auto subitems = submenuItems();
        const int left = m_submenuLeft ? 0 : m_width;
        for (int i = 0; i < subitems.size(); ++i) {
            const QRect rect(left + m_margin, submenuTop() + m_margin + i * m_row,
                             m_width - 2 * m_margin, m_row);
            drawRow(painter, rect, subitems[i].label, m_subHovered == i, subitems[i].submenu,
                    subitems[i].enabled);
        }
    }
}

void ContextMenu::mouseMoveEvent(QMouseEvent *event)
{
    const QPoint point = event->position().toPoint();
    if (m_submenuVisible && panelRect(true).contains(point)) {
        hover(rowAt(point, true), true);
    } else if (panelRect(false).contains(point)) {
        if (quickActionCount() && point.y() >= m_margin && point.y() < m_margin + m_header)
            hoverQuickAction(quickActionAt(point));
        else
            hover(rowAt(point, false), false);
    } else {
        m_hovered = m_subHovered = m_headerHovered = -1;
        collapseSubmenu();
        update();
    }
    event->accept();
}

void ContextMenu::mousePressEvent(QMouseEvent *event)
{
    const QPoint point = event->position().toPoint();
    const bool inMain = panelRect(false).contains(point);
    const bool inSubmenu = m_submenuVisible && panelRect(true).contains(point);
    if (!inMain && !inSubmenu) {
        closeImmediately();
        event->accept();
        return;
    }
    if (event->button() != Qt::LeftButton) {
        event->accept();
        return;
    }

    QString action;
    bool enabled = false;
    if (m_submenuVisible && panelRect(true).contains(point)) {
        const int row = rowAt(point, true);
        const auto items = submenuItems();
        if (row >= 0 && row < items.size()) {
            if (!items[row].submenu) {
                action = items[row].id;
                enabled = items[row].enabled;
            }
        }
    } else if (panelRect(false).contains(point)) {
        if (quickActionCount() && point.y() >= m_margin && point.y() < m_margin + m_header) {
            const int row = quickActionAt(point);
            if (row >= 0) {
                const QStringList ids{QStringLiteral("file-copy"), QStringLiteral("file-share"),
                                      QStringLiteral("file-paste")};
                action = ids[row];
                enabled = row != 2 || m_pasteEnabled;
            }
        } else {
            const int row = rowAt(point, false);
            const auto items = mainItems();
            if (row >= 0 && row < items.size()) {
                if (items[row].submenu)
                    hover(row, false);
                else {
                    action = items[row].id;
                    enabled = items[row].enabled;
                }
            }
        }
    }

    if (enabled && !action.isEmpty()) {
        closeImmediately();
        QTimer::singleShot(0, this, [this, action] { emit actionTriggered(action); });
    }
    event->accept();
}

void ContextMenu::leaveEvent(QEvent *)
{
    m_hovered = m_subHovered = m_headerHovered = -1;
    collapseSubmenu();
    update();
}

bool ContextMenu::eventFilter(QObject *object, QEvent *event)
{
    if (!isVisible())
        return false;
    if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
        dismiss();
        return true;
    }
    if (event->type() == QEvent::MouseButtonPress) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        const QPoint point = mapFromGlobal(mouse->globalPosition().toPoint());
        if (!panelRect(false).contains(point) &&
            !(m_submenuVisible && panelRect(true).contains(point))) {
            closeImmediately();
            return false;
        }
    }
    return false;
}
