// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "system_context.h"
#include "background.h"
#include "applicationbrowser.h"
#include "application_manager.h"
#include "fileworkspace.h"
#include "docker.h"
#include "windowedge.h"
#include "status.h"
#include "contextmenu.h"
#include "settingwindow.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QPainter>
#include <QDebug>
#include <QResizeEvent>
#include <QContextMenuEvent>
#include <QMouseEvent>
#include <QMessageBox>
#include <cstdio>
#if defined(XOS_SESSION_APPEARANCE) && defined(XOS_RESIDENT_SHELL)
#include <xos/interactium_abi.hpp>
namespace mobius { xos::i64 publish_appearance(QWindow *desktop, bool daybreak); }
#endif

Background::Background(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("Background"));
    QCoreApplication::instance()->setProperty("xosDesktopNextWindow",true);
    setWindowFlag(Qt::Window, true);
    setWindowTitle(QStringLiteral("Background"));

    m_configPath = QStringLiteral(":/aurora/catalog");
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
    setWindowTitle(QStringLiteral("Mobius"));
    // Docker owns its layout and follows this widget's resize events.
    m_docker = new Docker(this);
    m_status = new Status(this);
    m_applicationManager = new ApplicationManager(this);
    connect(m_applicationManager, &ApplicationManager::settingsPreviewChanged,
            this, &Background::applyDesktopPreferences);
    connect(m_applicationManager, &ApplicationManager::settingsWallpaperFrameChanged,
            this, [this](const QPixmap &frame) {
        if (frame.isNull()) return;
        m_image = frame;
        if (m_status) m_status->setBackgroundImage(m_image);
        update();
    });
    m_contextMenu = new ContextMenu(this, this);
    connect(m_contextMenu, &ContextMenu::actionTriggered, this, [this](const QString &id) {
        const QString dir = m_applicationManager->fileStore()->desktopPath();
        if (id == QStringLiteral("create-folder")) {
            for (int n = 1; n < 1000; ++n)
                if (m_applicationManager->fileStore()->createFolder(dir, QStringLiteral("New Folder %1").arg(n))) break;
        } else if (id == QStringLiteral("create-text")) {
            for (int n = 1; n < 1000; ++n)
                if (!m_applicationManager->fileStore()->createText(dir, QStringLiteral("New Text %1.txt").arg(n), QString()).isEmpty()) break;
        } else if (id == QStringLiteral("setting")) {
            m_applicationManager->activate(QStringLiteral("setting"));
        } else {
            const QString message = id == QStringLiteral("open-terminal")
                ? QStringLiteral("No Terminal application was found.")
                : QStringLiteral("This action is not available here.");
            const QString title = id == QStringLiteral("open-terminal") ? QStringLiteral("Terminal") : QStringLiteral("Mobius");
            QMessageBox::information(this, title, message);
        }
    });
    auto *desktop = new FileSurface(m_applicationManager->fileStore(),m_applicationManager->dragBroker(),this);
    m_desktop = desktop;
    desktop->setObjectName("Desktop");
    desktop->desktop = true;
    desktop->directory = m_applicationManager->fileStore()->desktopPath();
    desktop->setViewMode(QListView::IconMode);
    desktop->setDesktopIconSize(52);
    desktop->setMovement(QListView::Static);desktop->setWrapping(true);
    desktop->setFrameShape(QFrame::NoFrame);
    desktop->setStyleSheet("QListWidget{background:transparent;color:white;border:0;}");
    desktop->activated=[this](const QString &id){m_applicationManager->fileActions()->open(id);};
    desktop->context=[this,desktop](const QString &id,const QStringList &selection,const QPoint &global){
        m_applicationManager->fileActions()->menu(QStringLiteral("desktop"),id,desktop->directory,global,selection,
            [desktop](const QString &action) {
                if(action=="view-small")desktop->setDesktopIconSize(32);
                else if(action=="view-medium")desktop->setDesktopIconSize(52);
                else if(action=="view-large")desktop->setDesktopIconSize(72);
            });
    };
    connect(m_applicationManager->fileStore(),&FileStore::changed,desktop,&FileSurface::refreshDesktop);
    desktop->refreshDesktop();desktop->lower();
    connect(m_applicationManager, &ApplicationManager::applicationStateChanged,
            this, [this](const QString &id, WindowEdge::State state) {
        Docker::ApplicationState dockState = Docker::ApplicationState::Closed;
        if (state == WindowEdge::State::Running) dockState = Docker::ApplicationState::Running;
        else if (state == WindowEdge::State::Minimized) dockState = Docker::ApplicationState::Minimized;
        m_docker->setApplicationState(id, dockState);
        updateDockAutoHide();
    });
    connect(m_applicationManager, &ApplicationManager::stackingRequested,
            this, [this] { updateDockAutoHide(); raiseShellLayers(); });
    connect(m_docker, &Docker::applicationActivated, this, [this](const QString &appName) {
        activateApplication(appName, true);
    });
    connect(m_docker, &Docker::expansionRequested, this, [this] {
        if (!m_applicationBrowser) {
            m_applicationBrowser = new ApplicationBrowser(this, m_configPath);
            connect(m_applicationBrowser, &ApplicationBrowser::package_requested,
                    this, &Background::package_requested);
            connect(m_applicationBrowser, &ApplicationBrowser::applicationLaunched,
                    this, [this](const QString &appName) {
                        if (appName != QStringLiteral("Log out")) m_docker->addAppToDock(appName);
                        activateApplication(appName);
                    });
            connect(m_applicationBrowser, &ApplicationBrowser::dismissed,
                    this, [this] { m_docker->setMenuOpen(false); });
        }
        m_docker->setMenuOpen(true);
        m_applicationBrowser->open();
        raiseShellLayers();
    });

    const QJsonObject config = auroraSystemConfiguration();

    const QJsonObject background = config.value(QStringLiteral("background")).toObject();
    const int width = background.value(QStringLiteral("width")).toInt();
    const int height = background.value(QStringLiteral("height")).toInt();
    if (width > 0 && height > 0)
        setFixedSize(width, height);

    const QString imagePath = background.value(QStringLiteral("image")).toString();
    if (!imagePath.isEmpty()) {
        const QString resolvedImagePath = imagePath;
        if (!m_image.load(resolvedImagePath))
            qWarning() << "Unable to load background image:" << resolvedImagePath;
    }
    m_status->setBackgroundImage(m_image);
    m_settingWindow = m_applicationManager->settingsWindow();
    if (m_settingWindow) {
        const auto preferences = m_settingWindow->preferences();
        applyDesktopPreferences(preferences);
        m_applicationManager->applyFilePreferences(preferences);
    }

    updateShellLayout();
    raiseShellLayers();
}

void Background::activateApplication(const QString &appName, bool toggleRunning)
{
    if (!m_applicationManager) return;
    if (!m_applicationManager->contains(appName)) {
        emit external_application_requested(appName);
        return;
    }
    m_applicationManager->activate(appName, toggleRunning,
                                   m_docker->applicationIconGeometry(appName));
    raiseShellLayers();
}

void Background::updateDockAutoHide()
{
    bool maximized = false;
    for (const QString &id : m_applicationManager->applicationIds()) {
        auto *window = m_applicationManager->window(id);
        if (window && window->isMaximized() && window->state() == WindowEdge::State::Running) {
            maximized = true;
            break;
        }
    }
    m_docker->setAutoHideEnabled(m_autoHideDock && maximized);
}

void Background::applyDesktopPreferences(const QJsonObject &preferences)
{
    m_autoHideDock = preferences.value(QStringLiteral("autoHide")).toBool(true);
#ifdef XOS_SESSION_APPEARANCE
    const bool daybreak = preferences.value("scheme") == "Daybreak";
    const bool changed = daybreak != m_daybreak;
    m_daybreak = daybreak;
    m_docker->set_daybreak(daybreak);
    if (changed && m_appearance_ready) publish_appearance();
#endif
    if (m_settingWindow) {
        const QPixmap wallpaper = m_settingWindow->wallpaper(preferences);
        if (!wallpaper.isNull()) m_image = wallpaper;
    }
    if (m_status) {
        m_status->setBackgroundImage(m_image);
        if (m_settingWindow) m_status->setClockFormat(SettingWindow::clockFormat(preferences));
    }
    updateDockAutoHide();
    update();
}

void Background::publish_appearance()
{
#ifdef XOS_SESSION_APPEARANCE
    if (!m_settingWindow || !isVisible()) return;
    const bool initial=!m_appearance_ready;
    m_appearance_ready=true;
#ifdef XOS_RESIDENT_SHELL
    const auto rc=mobius::publish_appearance(windowHandle(), m_daybreak);
    std::printf("[mobius-settings] publish scheme=%d initial=%d result=%lld\n",
                int(m_daybreak),int(initial),static_cast<long long>(rc));
    if (rc) {
        m_settingWindow->supplyStatus("appearance",initial
            ? "Desktop colors loaded. Applications could not receive them."
            : "Saved on disk. Applications could not receive the change.");
        return;
    }
#endif
    if (!initial) m_settingWindow->supplyStatus("appearance",m_daybreak
        ? "Daybreak saved and applied." : "Midnight saved and applied.");
#endif
}

void Background::raiseShellLayers()
{
    // Raise in order so the clock remains visible above the Dock and sample window.
    if (m_applicationBrowser && m_applicationBrowser->isVisible()) m_applicationBrowser->raise();
    if (m_docker) m_docker->raise();
    if (m_status) m_status->raise();
    if (m_contextMenu && m_contextMenu->isVisible()) m_contextMenu->raise();
}

void Background::contextMenuEvent(QContextMenuEvent *event)
{
    if (m_applicationManager) {
        auto *desktop=qobject_cast<FileSurface *>(m_desktop);
        m_applicationManager->fileActions()->menu(QStringLiteral("desktop"),{},
            m_applicationManager->fileStore()->desktopPath(),event->globalPos(),{},[desktop](const QString &action) {
                if(!desktop)return;
                if(action=="view-small")desktop->setDesktopIconSize(32);
                else if(action=="view-medium")desktop->setDesktopIconSize(52);
                else if(action=="view-large")desktop->setDesktopIconSize(72);
            });
    }
    event->accept();
}

void Background::updateShellLayout()
{
    if (m_desktop) m_desktop->setGeometry(0,m_status ? m_status->height() : 24,width(),qMax(1,height()-90));
    if (!m_status || !m_applicationManager) return;
    m_status->refreshGeometry();
    m_applicationManager->setAvailableGeometry(QRect(0, m_status->height(), width(), height() - m_status->height()));
}

void Background::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateShellLayout();
}

void Background::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        if (auto *desktop = qobject_cast<FileSurface *>(m_desktop)) desktop->finishRename();
    }
    QWidget::mousePressEvent(event);
}

void Background::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);

    QPainter painter(this);
    if (!m_image.isNull())
        painter.drawPixmap(rect(), m_image);
    if (m_daybreak) painter.fillRect(rect(), QColor(222,238,255,62));
}
