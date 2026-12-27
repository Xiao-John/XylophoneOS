// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <QObject>
#include <QJsonObject>
#include <QJsonArray>
#include <QListWidget>
#include <QPointer>
#include <functional>

// These roles retain the File UI handoff's stable identities and virtual paths.
inline constexpr const char *mobiusFileMime = "application/vnd.mobius.file-offer+json";

enum FileRoles { FileIdRole = Qt::UserRole, FilePathRole, FileDirectoryRole, FileSizeRole, FileTimeRole };

class FileStore : public QObject {
    Q_OBJECT
public:
    explicit FileStore(QObject *parent = nullptr, const QString &diskRoot = {});
    bool diskBacked() const { return !m_diskRoot.isEmpty(); }
    static QString usersRoot() { return QStringLiteral("/Users"); }
    QString home() const { return usersRoot() + QStringLiteral("/Developer"); }
    QString desktopPath() const { return home() + "/Desktop"; }
    QJsonObject settings() const;
    QJsonArray entries(const QString &directory) const;
    QJsonObject entry(const QString &id) const;
    QString idAt(const QString &path) const;
    bool isDirectory(const QString &path) const;
    QString content(const QString &id) const;
    bool writeText(const QString &id, const QString &text);
    QString createText(const QString &parent, const QString &name, const QString &text);
    bool createFolder(const QString &parent, const QString &name);
    bool renameEntry(const QString &id, const QString &name);
    bool removeEntry(const QString &id);
    // Batch transfer validates all operands before changing the mock tree.
    bool transfer(const QStringList &ids, const QString &destination, bool copy, QString *error = nullptr);
    QByteArray offer(const QStringList &ids) const;
    bool decodeOffer(const QByteArray &bytes, QStringList *ids, QString *error = nullptr) const;
    quint64 revision() const { return m_revision; }
signals:
    void changed();
private:
    mutable QJsonObject m_entries;
    QString m_diskRoot;
    mutable QHash<QString,QByteArray> m_watched;
    QString diskPath(const QString &path) const;
    QJsonObject diskEntry(const QString &path) const;
    bool saveDisk(const QString &path, const QByteArray &bytes);
    bool diskTransfer(const QStringList &ids, const QString &destination, bool copy, QString *error);
    QHash<QString, QString> m_text;
    quint64 m_revision = 1;
    unsigned m_next = 0;
    void seed(const QString &path, bool folder, const QString &text = {});
};

class DesktopItemDelegate;
class FileSurface;
class ContextMenu;
class QLineEdit;
// Pointer-driven fallback for the XOS QPA, which has no QPlatformDrag backend.
// No nested event loop: cancel on Escape/focus loss, commit only after a valid release.
class FileDragBroker : public QObject {
    Q_OBJECT
public:
    explicit FileDragBroker(FileStore *store, QObject *parent = nullptr);
    void registerSurface(FileSurface *surface);
    void registerReceiver(QWidget *widget, std::function<bool(QStringList)> receive);
    bool receiveOffer(const QByteArray &offer, const QPoint &global, bool copy);
protected:
    bool eventFilter(QObject *object, QEvent *event) override;
private:
    struct Receiver { QPointer<QWidget> widget; std::function<bool(QStringList)> receive; };
    QList<Receiver> m_receivers;
    FileStore *m_store;
    QList<QPointer<FileSurface>> m_surfaces;
    QPointer<FileSurface> m_source;
    QPointer<QWidget> m_dragBadge;
    QPoint m_press;
    QByteArray m_offer;
    bool m_dragging = false;
    bool m_nativeDrag = false;
    void cancel();
};

class FileSurface : public QListWidget {
    Q_OBJECT
public:
    FileSurface(FileStore *store, FileDragBroker *broker, QWidget *parent = nullptr);
    QString directory;
    bool desktop = false;
    std::function<void(const QString &, const QStringList &, const QPoint &)> context;
    std::function<void(const QString &)> activated;
    bool acceptOffer(const QByteArray &offer, const QPoint &global, bool copy);
    QStringList selectedIds() const;
    void placeSelection(const QPoint &global);
    void rememberPositions();
    void restorePositions();
    void refreshDesktop();
    void setDesktopIconSize(int iconSize);
    void beginRename(const QString &id);
    void finishRename();
protected:
    void contextMenuEvent(QContextMenuEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
private:
    void selectRectangle(const QPoint &point);
    FileStore *m_store;
    QHash<QString, QPoint> m_positions;
    QWidget *m_selectionBand = nullptr;
    QPoint m_selectionStart;
    QStringList m_selectionBase;
    QString m_pressedSelection;
    bool m_selecting = false;
    DesktopItemDelegate *m_desktopDelegate = nullptr;
    QPointer<QLineEdit> m_renameEditor;
    QString m_renameId;
};

QIcon mobiusFileIcon(const QString &name);

class FileActions : public QObject {
    Q_OBJECT
public:
    using MenuActionHandler = std::function<void(const QString &)>;
    FileActions(FileStore *store, QWidget *canvas);
    void open(const QString &id);
    void menu(const QString &scope, const QString &id, const QString &directory, const QPoint &global,
              const QStringList &selection = {}, MenuActionHandler viewHandler = {});
    bool hasFileClipboard() const;
    QString clipboardText() const { return m_clipboardText; }
    // A client registers semantic receive/open hooks. Config cannot execute commands.
    void registerMenuAction(const QString &scope, const QString &action, std::function<void()> handler);
    void registerApplication(const QString &id, const QString &name, std::function<void(QString)> open);

signals:
    void directoryOpened(const QString &path);
    void clipboardStateChanged(bool hasFiles);
    void applicationRequested(const QString &applicationId);
protected:
    bool eventFilter(QObject *object, QEvent *event) override;
private:
    FileStore *m_store;
    QWidget *m_canvas;
    QPointer<QWidget> m_popup;
    ContextMenu *m_contextMenu = nullptr;
    QString m_contextScope, m_contextId, m_contextDirectory;
    QStringList m_contextSelection, m_clipboardIds;
    QString m_clipboardText;
    MenuActionHandler m_viewHandler;
    bool m_settingClipboard = false;
    QJsonObject m_config;
    struct App { QString name; std::function<void(QString)> open; };
    QHash<QString, App> m_apps;
    QHash<QString, std::function<void()>> m_commands;
    void chooser(const QString &id);
    void dispatchContextAction(const QString &action);
    void setFileClipboard(const QStringList &ids);
    void setTextClipboard(const QString &text);
    void updateClipboardOffer();
    void panel(const QString &title, const QList<QPair<QString, std::function<void()>>> &actions,
               const QPoint &global);
};
