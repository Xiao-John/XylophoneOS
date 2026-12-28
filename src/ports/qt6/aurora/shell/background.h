// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#ifndef BACKGROUND_H
#define BACKGROUND_H

#include <QPixmap>
#include <QWidget>

class ApplicationBrowser;
class ApplicationManager;
class Docker;
class Status;
class ContextMenu;
class SettingWindow;
class QJsonObject;

class Background : public QWidget
{
    Q_OBJECT

public:
    /** Create the configured desktop canvas and its shell components. */
    explicit Background(QWidget *parent = nullptr);
    void publish_appearance();

signals:
    void external_application_requested(const QString &name);
    void package_requested(const QString &id, const QString &label, const QImage &icon);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    /** Route a Dock or app-browser selection to the Mobius application manager. */
    void activateApplication(const QString &appName, bool toggleRunning = false);
    /** Recompute status-strip and maximized-window available geometry. */
    void updateShellLayout();
    /** Raise shell surfaces in their intended interaction order. */
    void raiseShellLayers();
    /** Keep Dock auto-hide enabled only for a running maximized app. */
    void updateDockAutoHide();
    void applyDesktopPreferences(const QJsonObject &preferences);
    void contextMenuEvent(QContextMenuEvent *event) override;

    // The desktop owns these widgets; the application browser is created on first use.
    QWidget *m_desktop = nullptr;
    QPixmap m_image;
    QString m_configPath;
    Docker *m_docker = nullptr;
    ApplicationManager *m_applicationManager = nullptr;
    Status *m_status = nullptr;
    ApplicationBrowser *m_applicationBrowser = nullptr;
    ContextMenu *m_contextMenu = nullptr;
    SettingWindow *m_settingWindow = nullptr;
    bool m_autoHideDock = true;
    bool m_daybreak = false;
    bool m_appearance_ready = false;
};

#endif // BACKGROUND_H
