// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <QListWidget>
#include <QPainter>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QVariantAnimation>

// Both shell applications use the same row metrics, icons and moving selection.
namespace ShellNavigation {
inline constexpr int LocationRole = Qt::UserRole + 1;
/** Explicit sidebar geometry avoids platform-style padding and minimum row heights. */
class Sidebar final : public QListWidget
{
public:
    explicit Sidebar(QWidget *parent) : QListWidget(parent), animation(this)
    {
        animation.setDuration(260);
        animation.setEasingCurve(QEasingCurve::OutCubic);
        connect(&animation, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            highlight = v.toRectF(); viewport()->update();
        });
        connect(this, &QListWidget::currentItemChanged, this, [this] { moveHighlight(true); });
        connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { moveHighlight(false); });
    }
    void setScale(qreal value)
    {
        if (qFuzzyCompare(scale,value) && layoutWidth==viewport()->width()) return;
        scale = value; layoutWidth=viewport()->width();
        for (int row=0; row<count(); ++row)
            item(row)->setSizeHint(QSize(1,qRound((item(row)->data(LocationRole).isValid() ? 40 : 28)*scale)));
        doItemsLayout();
        moveHighlight(false);
    }
    void syncHighlight() { moveHighlight(false); }
    bool externalHighlight = false;
    QRectF highlight;
    qreal scale = 1;
private:
    void moveHighlight(bool animate)
    {
        if (externalHighlight) return;
        animation.stop();
        if (!currentItem() || !(currentItem()->flags() & Qt::ItemIsEnabled)) {
            highlight = {}; viewport()->update(); return;
        }
        const QRectF target = QRectF(visualItemRect(currentItem())).adjusted(0,1*scale,0,-1*scale);
        if (!animate || !isVisible() || !highlight.isValid()) {
            highlight = target; viewport()->update(); return;
        }
        animation.setStartValue(highlight);
        animation.setEndValue(target);
        animation.start();
    }
    QVariantAnimation animation;
    int layoutWidth = -1;
};

/** Paint a shared moving highlight behind row content, including between destinations. */
class SidebarDelegate final : public QStyledItemDelegate
{
public:
    explicit SidebarDelegate(Sidebar *sidebar) : QStyledItemDelegate(sidebar), sidebar(sidebar) {}
    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        p->save();
        p->setClipRect(option.rect);
        p->setRenderHint(QPainter::Antialiasing);
        const qreal s=sidebar->scale;
        p->setPen(Qt::NoPen); p->setBrush(QColor("#EAE8E8"));
        p->drawRoundedRect(sidebar->highlight,8*s,8*s);
        const bool location=index.data(LocationRole).isValid();
        const bool enabled=index.flags() & Qt::ItemIsEnabled;
        QFont f=option.font; f.setPixelSize(qMax(1,qRound(16*s))); p->setFont(f);
        p->setPen(enabled || !location ? QColor("#606060") : QColor("#D0D0D0"));
        const QRectF r=option.rect;
        if(location) {
            const auto icon=qvariant_cast<QIcon>(index.data(Qt::DecorationRole));
            icon.paint(p,QRectF(r.left()+10*s,r.center().y()-10*s,20*s,20*s).toRect(),Qt::AlignCenter,
                       enabled ? QIcon::Normal : QIcon::Disabled);
        }
        const qreal left=(location?40:8)*s;
        p->drawText(r.adjusted(left,0,-6*s,0),Qt::AlignLeft|Qt::AlignVCenter,
                    QFontMetrics(f).elidedText(index.data().toString(),Qt::ElideRight,qMax(1,int(r.width()-left-6*s))));
        p->restore();
    }
private:
    Sidebar *sidebar;
};
} // namespace ShellNavigation
