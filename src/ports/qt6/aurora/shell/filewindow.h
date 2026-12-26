// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#ifndef FILEWINDOW_H
#define FILEWINDOW_H

#include "windowedge.h"
#include <QHash>
#include <QJsonObject>
#include <QPixmap>

class QListWidget;
class QListWidgetItem;
class QLineEdit;
class QToolButton;
class QLabel;
class FileOptions;
class FileStore;
class FileDragBroker;
class FileActions;

/** Provider-backed file browser. Storage access is delegated to FileStore. */
class FileWindow final : public WindowEdge
{
    Q_OBJECT
public:
    explicit FileWindow(FileStore *store, FileDragBroker *broker, FileActions *actions, QWidget *parent = nullptr);
    void openDirectory(const QString &path) { navigate(path); }
    QString currentPath() const { return m_path; }
    void setListView(bool enabled);
    void setIconSizePreset(const QString &preset);
    void applyPreferences(const QJsonObject &preferences);
    bool listViewEnabled() const { return m_listMode; }
    int iconSize() const { return m_iconSize; }
    /** Deliver a decoded thumbnail on the GUI thread. Unknown IDs are ignored. */
    void supplyThumbnail(const QString &entryId, const QPixmap &thumbnail);
signals:
    void newWindowRequested();
    /** A future provider can decode source asynchronously and call supplyThumbnail. */
    void thumbnailRequested(const QString &entryId, const QString &source);
    /** File activation is an integration hook; no external program is launched here. */
    void fileActivated(const QString &entryId, const QString &virtualPath);
protected:
    void resizeEvent(QResizeEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
private:
    void navigate(const QString &path, bool record = true);
    void rebuild();
    void updateLayout();
    void updateNavigation();
    /** Reverse from the current progress when Search is toggled rapidly. */
    void toggleSearch();
    QIcon asset(const QString &name) const;
    QString m_baseDirectory;
    FileStore *m_store = nullptr;
    QHash<QString, QPixmap> m_thumbnails;
    QStringList m_requested;
    QStringList m_history;
    int m_historyIndex = -1;
    QString m_path;
    QString m_sort = QStringLiteral("name");
    bool m_listMode = false;
    int m_iconSize = 84;
    bool m_showExtensions = true;
    QVariantAnimation m_searchAnimation;
    qreal m_searchProgress = 0;
    bool m_searchExpanded = false;
    QListWidget *m_sidebar = nullptr;
    QListWidget *m_files = nullptr;
    QLineEdit *m_address = nullptr;
    QLineEdit *m_search = nullptr;
    QToolButton *m_back = nullptr;
    QToolButton *m_forward = nullptr;
    QToolButton *m_optionsButton = nullptr;
    QToolButton *m_searchButton = nullptr;
    QLabel *m_brand = nullptr;
    QLabel *m_empty = nullptr;
    FileOptions *m_options = nullptr;
};
#endif
