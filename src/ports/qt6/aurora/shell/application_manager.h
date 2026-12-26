// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#ifndef APPLICATION_MANAGER_H
#define APPLICATION_MANAGER_H

#include "windowedge.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QStringList>

class QWidget;
class FileStore;
class FileDragBroker;
class FileActions;
class FileWindow;
class SettingWindow;
class QPixmap;

/**
 * Mobius application registry and in-process launcher.
 *
 * The registry is deliberately small: it is the desktop-side contract that
 * can later be backed by Interactium's name service and a process launcher.
 * For now the two sample applications are Qt widgets hosted in WindowEdge.
 */
class ApplicationManager : public QObject
{
    Q_OBJECT

public:
    explicit ApplicationManager(QWidget *desktop, const QString &settingConfig = QStringLiteral(":/aurora/setting/basicconfig.json"));
    FileStore *fileStore() const { return m_store; }
    FileDragBroker *dragBroker() const { return m_broker; }
    FileActions *fileActions() const { return m_actions; }
    SettingWindow *settingsWindow();
    void applyFilePreferences(const QJsonObject &preferences);
    void openDirectory(const QString &path, bool newWindow = false);

    QStringList applicationIds() const;
    bool contains(const QString &id) const;
    QString displayName(const QString &id) const;
    QString iconPath(const QString &id) const;
    WindowEdge::State state(const QString &id) const;
    WindowEdge *window(const QString &id) const;
    QRect windowGeometry(const QString &id) const;

public slots:
    /** Launch, restore, or minimize an application selected from the Dock. */
    void activate(const QString &id, bool toggleRunning = false);
    void activate(const QString &id, bool toggleRunning, const QRect &dockIconGeometry);
    /** Update the usable desktop rectangle for all managed windows. */
    void setAvailableGeometry(const QRect &geometry);

signals:
    void applicationStateChanged(const QString &id, WindowEdge::State state);
    void stackingRequested();
    void settingsPreviewChanged(const QJsonObject &preferences);
    void settingsWallpaperFrameChanged(const QPixmap &frame);

private:
    struct Entry {
        QString id;
        QString name;
        QString icon;
        WindowEdge *window = nullptr;
    };

    WindowEdge *ensureWindow(const QString &id);
    QWidget *createClient(const QString &id, QWidget *window);
    Entry *find(const QString &id);
    const Entry *find(const QString &id) const;
    void handleFileActivated(const QString &id, const QString &path);

    FileStore *m_store = nullptr;
    FileDragBroker *m_broker = nullptr;
    FileActions *m_actions = nullptr;
    QWidget *m_desktop = nullptr;
    QRect m_availableGeometry;
    QString m_settingConfig;
    QJsonObject m_filePreferences;
    SettingWindow *m_backgroundPicker = nullptr;
    QList<Entry> m_entries;
    QHash<QString, int> m_indices;
};

#endif // APPLICATION_MANAGER_H
