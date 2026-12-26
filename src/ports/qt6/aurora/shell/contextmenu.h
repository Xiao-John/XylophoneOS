// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include <QColor>
#include <QHash>
#include <QImage>
#include <QStringList>
#include <QVariantAnimation>
#include <QVector>
#include <QWidget>

class ContextMenu final : public QWidget {
    Q_OBJECT
public:
    enum class Kind { Desktop, Directory, Folder, File, FileActions = File };
    Q_ENUM(Kind)

    explicit ContextMenu(QWidget *desktop, QWidget *parent = nullptr);
    void openAt(const QPoint &globalPosition, Kind kind, bool pasteEnabled = false);
    void dismiss();
    void setPasteEnabled(bool enabled);
    bool submenuVisible() const { return m_submenuVisible; }
    Kind kind() const { return m_kind; }
    QStringList mainActionIds() const;
    QStringList submenuActionIds() const;
    bool actionEnabled(const QString &action) const;
    QRect actionRect(const QString &action) const;
    void setRowIcon(const QString &action, const QString &icon) { m_icons[action] = icon; update(); }

signals:
    void actionTriggered(const QString &action);

protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void leaveEvent(QEvent *) override;
    bool eventFilter(QObject *, QEvent *) override;

private:
    struct Item {
        QString id;
        QString label;
        bool submenu = false;
        bool enabled = true;
    };

    QVector<Item> mainItems() const;
    QVector<Item> submenuItems() const;
    int submenuTriggerRow() const;
    bool hasQuickActions() const;
    bool hasPasteAction() const;
    int quickActionCount() const;
    QRect panelRect(bool submenu) const;
    int mainPanelHeight() const;
    int submenuPanelHeight() const;
    int mainListTop() const;
    int submenuTop() const;
    int rowAt(const QPoint &p, bool submenu) const;
    int quickActionAt(const QPoint &p) const;
    void updateSubmenuGeometry();
    void collapseSubmenu();
    void closeImmediately();
    void hover(int row, bool submenu);
    void hoverQuickAction(int row);
    void drawPanel(QPainter &, const QRect &) const;
    void drawRow(QPainter &, const QRect &, const QString &, bool, bool, bool) const;
    void drawQuickIcon(QPainter &, const QRect &, const QString &) const;

    QWidget *m_desktop;
    QPoint m_anchor;
    QPoint m_initialPosition;
    Kind m_kind = Kind::Desktop;
    QVariantAnimation m_animation;
    QHash<QString, QString> m_icons;
    mutable QHash<QString, QImage> m_iconImages;
    qreal m_progress = 0;
    int m_scale = 1000, m_width = 220, m_radius = 18, m_margin = 8, m_row = 40, m_header = 70;
    int m_hovered = -1, m_subHovered = -1, m_headerHovered = -1, m_submenuRow = -1;
    bool m_pasteEnabled = false;
    bool m_submenuVisible = false, m_submenuLeft = false, m_closing = false;
};
