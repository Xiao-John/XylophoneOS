// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "applicationbrowser.h"
#ifdef XOS_INSTALLED_CATALOG
#include "../../../aurora_desktop/session_catalog.hpp"
#include <memory>
#include <new>
#include <cstdio>
#endif

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsBlurEffect>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include "design_icon.h"
#include "system_context.h"
#include <QToolButton>
#include <algorithm>

namespace {
constexpr int OpenDuration = 455;
constexpr int CloseDuration = 266;

// Draw the capsule from the actual widget bounds, without repolishing a style
// sheet on every animation frame (fractional CSS radii caused square frames).
class SearchField final : public QLineEdit
{
public:
    explicit SearchField(QWidget *parent) : QLineEdit(parent)
    {
        setFrame(false);
        setFocusPolicy(Qt::ClickFocus);
        setStyleSheet(QStringLiteral("QLineEdit { border: none; background: transparent; padding: 0; }"));
    }

    void setAppearance(qreal progress, qreal scale)
    {
        m_progress = progress;
        QPalette colors = palette();
        colors.setColor(QPalette::Text, QColor(30, 30, 35, qRound(255 * progress)));
        colors.setColor(QPalette::PlaceholderText, QColor(75, 75, 80, qRound(220 * progress)));
        setPalette(colors);
        QFont scaledFont = font();
        scaledFont.setPixelSize(qMax(1, qRound(14 * scale)));
        setFont(scaledFont);
        const int margin = qMax(1, qRound(12 * scale));
        setTextMargins(margin, 0, margin, 0);
        update();
    }

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        setFocus(Qt::MouseFocusReason);
        QLineEdit::mousePressEvent(event);
    }

    void paintEvent(QPaintEvent *event) override
    {
        {
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(222, 222, 226, qRound(205 * m_progress)));
            const QRectF capsule = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
            painter.drawRoundedRect(capsule, capsule.height() / 2.0, capsule.height() / 2.0);
        }
        QLineEdit::paintEvent(event);
    }

private:
    qreal m_progress = 0.0;
};

// The icon and its caption share a stable hit rectangle throughout the animation.
class ApplicationTile final : public QToolButton
{
public:
    ApplicationTile(const QString &name, const QString &path, QWidget *parent)
        : QToolButton(parent), m_name(name), m_svg(path)
    {
        setObjectName(QStringLiteral("app_%1").arg(name));
        setAccessibleName(name);
        setCursor(Qt::PointingHandCursor);
        setAutoFillBackground(false);
        setAttribute(Qt::WA_NoSystemBackground);
    }

    void prepareIcon(int side) { m_svg.prepare(side); }
    void setProgress(qreal progress) { m_progress = progress; update(); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setOpacity(m_progress);
        const qreal side = width();
        const qreal scaledSide = side;
        const QRectF imageRect(0, 0, scaledSide, scaledSide);
        if (m_svg.isValid()) {
            painter.save();
            QPainterPath clip;
            clip.addRoundedRect(imageRect, scaledSide * 0.15, scaledSide * 0.15);
            painter.setClipPath(clip);
            // No button background: transparent SVG margins must stay transparent.
            m_svg.render(&painter, imageRect);
            painter.restore();
        }
        painter.setPen(QColor(245, 245, 248));
        painter.setFont(font());
        const QString caption = QFontMetrics(font()).elidedText(m_name, Qt::ElideRight, width());
        const QRectF captionRect(0, side + side * 0.07, width(), height() - side * 1.07);
        painter.drawText(captionRect,
                         Qt::AlignHCenter | Qt::AlignTop, caption);
    }

private:
    QString m_name;
    DesignIcon m_svg;
    qreal m_progress = 0.0;
};
}

ApplicationBrowser::ApplicationBrowser(QWidget *background, const QString &configPath)
    : QWidget(background), m_configPath(configPath), m_transition(this)
{
    setObjectName(QStringLiteral("ApplicationBrowser"));
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_NoSystemBackground);

    m_search = new SearchField(this);
    m_search->setObjectName(QStringLiteral("ApplicationSearch"));
    m_search->setPlaceholderText(tr("Search"));
    m_search->setAlignment(Qt::AlignCenter);
    m_search->setClearButtonEnabled(true);
    m_search->installEventFilter(this);

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setObjectName(QStringLiteral("ApplicationGroups"));
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scrollArea->setWidgetResizable(false);
    m_scrollArea->setStyleSheet(QStringLiteral(
        "QScrollArea { background: transparent; border: none; }"
        "QScrollBar:vertical { background: transparent; width: 6px; }"
        "QScrollBar::handle:vertical { background: rgba(255,255,255,90); min-height: 24px; border-radius: 3px; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"
        "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }"));
    m_scrollArea->viewport()->setAutoFillBackground(false);
    m_scrollArea->viewport()->installEventFilter(this);
    m_content = new QWidget;
    m_content->setObjectName(QStringLiteral("ApplicationGroupContainer"));
    m_content->setAutoFillBackground(false);
    m_content->installEventFilter(this);
    m_scrollArea->setWidget(m_content);
    m_content->setAutoFillBackground(false);

    connect(m_search, &QLineEdit::textChanged, this, [this] { rebuildGroups(); });
    connect(&m_transition, &QVariantAnimation::valueChanged, this,
            [this](const QVariant &value) { applyProgress(value.toReal()); });
    connect(&m_transition, &QVariantAnimation::finished, this, [this] {
        if (m_state == State::Closing) {
            const QString app = m_pendingApp;
            m_pendingApp.clear();
            m_state = State::Closed;
            hide();
            emit dismissed();
            if (app.startsWith(QStringLiteral("xpk/"))) {
                for (const auto &entry : m_installed)
                    if (entry.enabled && entry.id == app.mid(4)) {
                        emit package_requested(entry.id, entry.label, entry.icon);
                        break;
                    }
            } else if (!app.isEmpty())
                emit applicationLaunched(app);
        } else if (m_state == State::Opening) {
            m_state = State::Open;
        }
    });
    background->installEventFilter(this);
    hide();
}

void ApplicationBrowser::loadApplications()
{
    // Re-read the catalog on every fresh opening so configuration edits take effect immediately.
    m_applications.clear();
    m_icons.clear();
    m_installed.clear();
    m_problem.clear();
#ifdef XOS_INSTALLED_CATALOG
    using namespace mobius::catalog;
    std::unique_ptr<snapshot> listing(new (std::nothrow) snapshot);
    if (const char *error = listing ? installed(*listing) : "Insufficient memory for applications") {
        m_problem = QString::fromUtf8(error);
        std::printf("MU3_CATALOG_ERROR %s\n", error);
    } else {
        for (unsigned i = 0; i < listing->count; ++i) {
            const auto &app = listing->entries[i];
            installed_item entry{};
            entry.id = QString::fromLatin1(app.id);
            entry.enabled = app.status == state::available;
            if (entry.enabled) {
                entry.label = QString::fromUtf8(app.program->label);
                entry.status = tr("Ready  ·  r%1").arg(app.program->revision);
                if (app.has_icon)
                    entry.icon = QImage(app.pixels, 32, 32, 128, QImage::Format_RGBA8888).copy();
            } else {
                entry.label = entry.id;
                entry.status = app.status == state::modified ? tr("Files changed or missing")
                                                             : tr("Installed  ·  Not approved");
            }
            std::printf("MU3_ITEM id=%s status=%u icon=%u\n", app.id, unsigned(app.status), unsigned(app.has_icon));
            m_installed.append(entry);
        }
        std::printf("MU3_CATALOG count=%u\n", listing->count);
    }
#endif
    const QJsonObject config = auroraSystemConfiguration().value(QStringLiteral("docker")).toObject();
    for (const auto &value : config.value(QStringLiteral("allapps")).toArray()) {
        const QString name = value.toString().trimmed();
        if (!name.isEmpty() && !m_applications.contains(name, Qt::CaseInsensitive))
            m_applications.append(name);
    }
    std::sort(m_applications.begin(), m_applications.end(), [](const QString &a, const QString &b) {
        return QString::compare(a, b, Qt::CaseInsensitive) < 0;
    });
    const auto icons = config.value(QStringLiteral("icon")).toObject();
    for (auto it = icons.begin(); it != icons.end(); ++it)
        m_icons.insert(it.key(), it.value().toString());
}

QString ApplicationBrowser::iconPathFor(const QString &appName) const
{
    return auroraIconPath(appName, m_icons.value(appName));
}

void ApplicationBrowser::add_installed_rows(int &y, int width, const QString &query)
{
    if (m_installed.isEmpty() && m_problem.isEmpty()) return;
    const auto pixels = [this](int n) { return qMax(1, qRound(n * m_scale)); };
    const int gap = pixels(12), height = pixels(84);
    const int columns = qMax(1, (width + gap) / (pixels(300) + gap));
    const int column_width = (width - (columns - 1) * gap) / columns;
    int index = 0;
    auto heading = [&](const QString &text) {
        auto *label = new QLabel(text, m_content);
        label->setTextFormat(Qt::PlainText);
        QFont font = label->font();
        font.setPixelSize(pixels(20));
        font.setBold(true);
        label->setFont(font);
        label->setStyleSheet(QStringLiteral("color: white;"));
        label->setGeometry(pixels(6), y, width - pixels(6), pixels(32));
        m_headings.append(label);
        label->show();
        y += pixels(40);
    };
    if (!m_problem.isEmpty()) {
        heading(tr("Installed apps unavailable  ·  %1").arg(m_problem));
        return;
    }
    for (const auto &item : m_installed) {
        if (!item.label.contains(query, Qt::CaseInsensitive) && !item.id.contains(query, Qt::CaseInsensitive))
            continue;
        if (index == 0) heading(tr("Installed applications"));
        auto *tile = new QToolButton(m_content);
        tile->setObjectName(QStringLiteral("package_") + item.id);
        tile->setAccessibleName(item.label + " " + item.id + " " + item.status);
        tile->setGeometry((index % columns) * (column_width + gap), y + (index / columns) * (height + gap),
                          column_width, height);
        tile->setStyleSheet(QStringLiteral("QToolButton{background:rgba(22,31,47,184);border:0;border-radius:%1px;}"
                                          "QToolButton:hover{background:rgba(34,81,151,210);}"
                                          "QToolButton:pressed{background:#164da1;}").arg(pixels(14)));
        tile->setEnabled(item.enabled);
        if (item.enabled) tile->setCursor(Qt::PointingHandCursor);
        const int side = pixels(48);
        QImage image = item.icon;
        if (image.isNull()) {
            image = QImage(side, side, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            DesignIcon generic(auroraIconPath(item.id, {}));
            generic.prepare(side);
            generic.render(&painter, QRectF(image.rect()));
        }
        auto *icon = new QLabel(tile);
        icon->setAttribute(Qt::WA_TransparentForMouseEvents);
        icon->setGeometry(gap, (height - side) / 2, side, side);
        icon->setPixmap(QPixmap::fromImage(image.scaled(side, side, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)));
        auto line = [&](const QString &text, int top, int size, const char *color) {
            auto *label = new QLabel(tile);
            label->setAttribute(Qt::WA_TransparentForMouseEvents);
            label->setTextFormat(Qt::PlainText);
            label->setGeometry(side + 2 * gap, pixels(top), column_width - side - 3 * gap, pixels(size + 5));
            auto font = label->font();
            font.setPixelSize(pixels(size));
            font.setBold(size == 17);
            label->setFont(font);
            label->setStyleSheet(QStringLiteral("background:transparent;color:") + color);
            label->setText(label->fontMetrics().elidedText(text, Qt::ElideMiddle, label->width()));
        };
        line(item.label, 9, 17, "#ffffff");
        line(item.id, 33, 13, "#d6e1f4");
        line(item.status, 54, 13, item.enabled ? "#98e6c8" : "#ffcf94");
        connect(tile, &QToolButton::clicked, this, [this, id = item.id] { closeAnimated("xpk/" + id); });
        m_package_tiles.append(tile);
        tile->show();
        ++index;
    }
    if (index) y += ((index + columns - 1) / columns) * (height + gap) + pixels(10);
}

void ApplicationBrowser::rebuildGroups()
{
    qDeleteAll(m_tiles);
    qDeleteAll(m_package_tiles);
    m_package_tiles.clear();
    qDeleteAll(m_headings);
    m_tiles.clear();
    m_headings.clear();
    const int side = qMax(1, qRound(92 * m_scale));
    const int gap = qMax(1, qRound(20 * m_scale));
    const int tileHeight = qMax(side + 1, qRound(124 * m_scale));
    const int headingHeight = qMax(1, qRound(32 * m_scale));
    // Reserve scrollbar width so crossing the scroll threshold cannot change columns.
    const int availableWidth = qMax(1, m_scrollArea->width() - 8);
    const int columns = qMax(1, (availableWidth + gap) / (side + gap));
    // Lay each alphabetical section out as a stable row-major grid.
    QChar currentLetter;
    int y = 0;
    int groupIndex = 0;
    const QString query = m_search->text().trimmed();
    add_installed_rows(y, availableWidth, query);
    for (const QString &name : m_applications) {
        if (!name.contains(query, Qt::CaseInsensitive))
            continue;
        QChar letter = name.front().toUpper();
        if (letter < QLatin1Char('A') || letter > QLatin1Char('Z'))
            letter = QLatin1Char('#');
        if (letter != currentLetter) {
            if (!currentLetter.isNull())
                y += ((groupIndex + columns - 1) / columns) * (tileHeight + gap) + qRound(6 * m_scale);
            currentLetter = letter;
            groupIndex = 0;
            auto *heading = new QLabel(QString(letter), m_content);
            heading->setObjectName(QStringLiteral("group_%1").arg(letter));
            QFont font = heading->font();
            font.setPixelSize(qMax(1, qRound(28 * m_scale)));
            heading->setFont(font);
            heading->setGeometry(qRound(8 * m_scale), y, availableWidth - qRound(8 * m_scale), headingHeight);
            heading->setAttribute(Qt::WA_TransparentForMouseEvents);
            m_headings.append(heading);
            heading->show();
            y += headingHeight + qRound(10 * m_scale);
        }
        auto *tile = new ApplicationTile(name, iconPathFor(name), m_content);
        QFont font = tile->font();
        font.setPixelSize(qMax(1, qRound(18 * m_scale)));
        tile->setFont(font);
        tile->setGeometry((groupIndex % columns) * (side + gap),
                          y + (groupIndex / columns) * (tileHeight + gap), side, tileHeight);
        static_cast<ApplicationTile *>(tile)->prepareIcon(side);
        tile->installEventFilter(this);
        connect(tile, &QToolButton::clicked, this, [this, name] { closeAnimated(name); });
        m_tiles.append(tile);
        tile->show();
        ++groupIndex;
    }
    if (groupIndex)
        y += ((groupIndex + columns - 1) / columns) * (tileHeight + gap);
    m_content->resize(availableWidth, qMax(y, m_scrollArea->viewport()->height()));
    applyProgress(m_progress);
}

void ApplicationBrowser::updateLayout()
{
    // Fit the browser layout to the smaller axis so the grid keeps a consistent visual scale.
    m_scale = qMax(0.1, qMin(width() / 1024.0, height() / 768.0));
    const int searchHeight = qMax(1, qRound(30 * m_scale));
    const int searchWidth = qMin(qRound(260 * m_scale), qRound(width() * 0.65));
    m_searchTarget = QRect((width() - searchWidth) / 2, qRound(52 * m_scale), searchWidth, searchHeight);
    const int left = qRound(width() * 0.084);
    const int top = qRound(120 * m_scale);
    m_scrollArea->setGeometry(left, top, qMax(1, width() - 2 * left),
                              qMax(1, height() - top - qRound(28 * m_scale)));
    rebuildGroups();
}

void ApplicationBrowser::applyProgress(qreal progress)
{
    // Every foreground element shares this progress to keep entry and exit synchronized.
    m_progress = qBound(0.0, progress, 1.0);
    const qreal searchScale = 0.65 + 0.35 * m_progress;
    const QSize searchSize(qMax(1, qRound(m_searchTarget.width() * searchScale)),
                           qMax(1, qRound(m_searchTarget.height() * searchScale)));
    const QPointF center = QRectF(m_searchTarget).center();
    m_search->setGeometry(qRound(center.x() - searchSize.width() / 2.0),
                          qRound(center.y() - searchSize.height() / 2.0), searchSize.width(), searchSize.height());
    static_cast<SearchField *>(m_search)->setAppearance(m_progress, m_scale * searchScale);
    m_search->setVisible(m_progress > 0.01);
    for (QToolButton *tile : m_tiles)
        static_cast<ApplicationTile *>(tile)->setProgress(m_progress);
    for (auto *tile : m_package_tiles) tile->setVisible(m_progress > 0.1);
    for (QLabel *heading : m_headings) {
        QPalette palette = heading->palette();
        palette.setColor(QPalette::WindowText, QColor(245, 245, 248, qRound(235 * m_progress)));
        heading->setPalette(palette);
    }
}

void ApplicationBrowser::captureBackground()
{
    // Work at quarter resolution so Qt's software blur scales with 1/16 as many pixels.
    m_snapshot = parentWidget()->grab();
    const QSize reducedSize(qMax(1, m_snapshot.width() / 4), qMax(1, m_snapshot.height() / 4));
    const QPixmap reduced = m_snapshot.scaled(reducedSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    QGraphicsScene scene;
    auto *item = scene.addPixmap(reduced);
    auto *blur = new QGraphicsBlurEffect;
    blur->setBlurHints(QGraphicsBlurEffect::AnimationHint);
    blur->setBlurRadius(4.5 * m_scale);
    item->setGraphicsEffect(blur);
    QPixmap reducedBlur(reducedSize);
    reducedBlur.fill(Qt::transparent);
    QPainter painter(&reducedBlur);
    scene.render(&painter, QRectF(reducedBlur.rect()), QRectF(reduced.rect()));
    painter.end();
    const QPixmap blurred = reducedBlur.scaled(m_snapshot.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    m_blurredSnapshot = QPixmap(m_snapshot.size());
    m_blurredSnapshot.setDevicePixelRatio(m_snapshot.devicePixelRatio());
    m_blurredSnapshot.fill(Qt::transparent);
    QPainter composite(&m_blurredSnapshot);
    composite.drawPixmap(m_blurredSnapshot.rect(), blurred);
    composite.fillRect(m_blurredSnapshot.rect(), QColor(0, 0, 0, 128));
}

void ApplicationBrowser::open()
{
    if (m_state == State::Open || m_state == State::Opening)
        return;
    // Reversing a close keeps its current progress instead of rebuilding the snapshot.
    const bool reversing = m_state == State::Closing;
    m_transition.stop();
    m_pendingApp.clear();
    if (!reversing) {
        hide();
        loadApplications();
        const QSignalBlocker blocker(m_search);
        m_search->clear();
        setGeometry(parentWidget()->rect());
        updateLayout();
        m_scrollArea->verticalScrollBar()->setValue(0);
        captureBackground();
        applyProgress(0.0);
    }
    m_state = State::Opening;
    show();
    raise();
    m_search->clearFocus();
    setFocus(Qt::OtherFocusReason);
    m_transition.setDuration(qMax(1, qRound(OpenDuration * (1.0 - m_progress))));
    m_transition.setEasingCurve(QEasingCurve::OutCubic);
    m_transition.setStartValue(m_progress);
    m_transition.setEndValue(1.0);
    m_transition.start();
}

void ApplicationBrowser::dismiss() { closeAnimated(); }

void ApplicationBrowser::closeAnimated(const QString &appName)
{
    if (m_state == State::Closed || m_state == State::Closing)
        return;
    m_transition.stop();
    // Launch the selected app only after the browser has finished its exit animation.
    m_pendingApp = appName;
    m_state = State::Closing;
    m_transition.setDuration(CloseDuration);
    m_transition.setEasingCurve(QEasingCurve::InOutCubic);
    m_transition.setStartValue(m_progress);
    m_transition.setEndValue(0.0);
    m_transition.start();
}

bool ApplicationBrowser::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == parentWidget() && event->type() == QEvent::Resize) {
        setGeometry(parentWidget()->rect());
    } else if (isVisible() && event->type() == QEvent::KeyPress
               && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
        dismiss();
        return true;
    } else if (isVisible() && event->type() == QEvent::MouseButtonPress
               && (watched == m_content || watched == m_scrollArea->viewport())) {
        if (static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
            dismiss();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ApplicationBrowser::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.drawPixmap(rect(), m_blurredSnapshot);
}

void ApplicationBrowser::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateLayout();
}

void ApplicationBrowser::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        dismiss();
    else
        QWidget::mousePressEvent(event);
}

void ApplicationBrowser::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape)
        dismiss();
    else
        QWidget::keyPressEvent(event);
}
