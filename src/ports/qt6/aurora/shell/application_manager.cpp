// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "application_manager.h"
#include "fileworkspace.h"
#include "filewindow.h"
#include "settingwindow.h"
#include <QGuiApplication>
#include <QScreen>
#include <QContextMenuEvent>
#include <QFileInfo>

#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace {
QString normalized(const QString &id) { return id.trimmed().toLower(); }
}

ApplicationManager::ApplicationManager(QWidget *desktop, const QString &settingConfig)
    : QObject(desktop), m_desktop(desktop), m_settingConfig(settingConfig)
{
    m_store = new FileStore(this);
    m_broker = new FileDragBroker(m_store,this);
    m_actions = new FileActions(m_store,desktop);
    connect(m_actions,&FileActions::applicationRequested,this,[this](const QString &id){activate(id);});
    connect(m_actions,&FileActions::directoryOpened,this,[this](const QString &path){openDirectory(path);});
    m_actions->registerApplication("notes","Notes",[this](const QString &id){
        activate("notes");
        auto *editor=window("notes")->findChild<QPlainTextEdit *>();
        editor->setProperty("fileId",id);
        editor->setPlainText(m_store->content(id));
        window("notes")->setWindowName("Notes - "+m_store->entry(id).value("name").toString());
    });
    m_actions->registerMenuAction("application:notes","new-note",[this]{
        activate("notes");auto *editor=window("notes")->findChild<QPlainTextEdit *>();editor->setProperty("fileId",QString());editor->clear();
    });
    // Stable ids are used by Dock, ApplicationBrowser, and a future system registry.
    m_entries = {
        {QStringLiteral("file"),QStringLiteral("File"),QStringLiteral("icon/file.svg")},
        {QStringLiteral("setting"),QStringLiteral("Setting"),QStringLiteral("icon/setting.svg")},
        {QStringLiteral("examplewindow"), QStringLiteral("Counter"),
         QStringLiteral("icon/unknown/unknown_E.svg")},
        {QStringLiteral("notes"), QStringLiteral("Notes"),
         QStringLiteral("icon/unknown/unknown_N.svg")},
    };
    for (int i = 0; i < m_entries.size(); ++i)
        m_indices.insert(m_entries[i].id, i);
}

QStringList ApplicationManager::applicationIds() const
{
    QStringList result;
    for (const Entry &entry : m_entries) result.append(entry.id);
    return result;
}

ApplicationManager::Entry *ApplicationManager::find(const QString &id)
{
    const auto it = m_indices.constFind(normalized(id));
    return it == m_indices.cend() ? nullptr : &m_entries[it.value()];
}

const ApplicationManager::Entry *ApplicationManager::find(const QString &id) const
{
    const auto it = m_indices.constFind(normalized(id));
    return it == m_indices.cend() ? nullptr : &m_entries[it.value()];
}

bool ApplicationManager::contains(const QString &id) const { return find(id) != nullptr; }

QString ApplicationManager::displayName(const QString &id) const
{
    const Entry *entry = find(id); return entry ? entry->name : QString();
}

QString ApplicationManager::iconPath(const QString &id) const
{
    const Entry *entry = find(id); return entry ? entry->icon : QString();
}

WindowEdge::State ApplicationManager::state(const QString &id) const
{
    const Entry *entry = find(id);
    return entry && entry->window ? entry->window->state() : WindowEdge::State::Closed;
}

WindowEdge *ApplicationManager::window(const QString &id) const
{
    const Entry *entry = find(id);
    return entry ? entry->window : nullptr;
}

QRect ApplicationManager::windowGeometry(const QString &id) const
{
    const Entry *entry = find(id);
    return entry && entry->window ? entry->window->geometry() : QRect();
}

QWidget *ApplicationManager::createClient(const QString &id, QWidget *window)
{
    auto *client = new QWidget(window);
    client->setProperty("mobiusContext", "application:"+id);
    client->setStyleSheet("QLabel { color: white; }");
    client->setObjectName(QStringLiteral("Client_%1").arg(id));
    auto *layout = new QVBoxLayout(client);
    layout->setContentsMargins(22, 18, 22, 18);
    layout->setSpacing(12);

    if (normalized(id) == QStringLiteral("notes")) {
        layout->addWidget(new QLabel(QStringLiteral("Quick note"), client));
        auto *entry = new QLineEdit(client);
        entry->setPlaceholderText(QStringLiteral("Type a note and press Add"));
        layout->addWidget(entry);
        auto *editor = new QPlainTextEdit(client);
        editor->setPlainText(QStringLiteral("Mobius Notes\n\nYour notes appear here."));
        layout->addWidget(editor, 1);
        auto *save = new QPushButton("Save opened file",client);
        layout->addWidget(save);
        connect(save,&QPushButton::clicked,client,[this,editor]{
            auto id=editor->property("fileId").toString();
            if(id.isEmpty()) {
                for(int n=1;n<1000;++n){id=m_store->createText(m_store->home()+"/Documents",QStringLiteral("Note %1.txt").arg(n),editor->toPlainText());if(!id.isEmpty())break;}
                editor->setProperty("fileId",id);emit editor->textChanged();
            } else m_store->writeText(id,editor->toPlainText());
        });
        auto *exportFile = new FileSurface(m_store,m_broker,client);
        exportFile->setObjectName("NotesFileAttachment");
        exportFile->setMaximumHeight(52);
        exportFile->setToolTip("Drag the opened file to Desktop or File. Ctrl-drag copies.");
        layout->addWidget(exportFile);
        connect(editor,&QPlainTextEdit::textChanged,client,[this,editor,exportFile]{
            exportFile->clear();const auto id=editor->property("fileId").toString();const auto e=m_store->entry(id);if(e.isEmpty())return;
            auto *item=new QListWidgetItem(mobiusFileIcon("file"),e.value("name").toString(),exportFile);
            item->setData(FileIdRole,id);item->setData(FilePathRole,e.value("path").toString());item->setData(FileDirectoryRole,false);
        });
        m_broker->registerReceiver(editor,[this,editor](const QStringList &ids){
            if(ids.size()!=1 || m_store->entry(ids.first()).value("type")=="folder")return false;
            editor->setProperty("fileId",ids.first());editor->setPlainText(m_store->content(ids.first()));
            return true;
        });
        auto *add = new QPushButton(QStringLiteral("Add note"), client);
        layout->addWidget(add);
        connect(add, &QPushButton::clicked, client, [entry, editor] {
            const QString text = entry->text().trimmed();
            if (text.isEmpty()) return;
            editor->appendPlainText(text);
            entry->clear();
            entry->setFocus();
        });
        connect(entry, &QLineEdit::returnPressed, add, &QPushButton::click);
    } else {
        auto *label = new QLabel(QStringLiteral("0"), client);
        label->setAlignment(Qt::AlignCenter);
        QFont font = label->font(); font.setPixelSize(42); label->setFont(font);
        layout->addWidget(new QLabel(QStringLiteral("Mobius Counter"), client));
        layout->addWidget(label, 1);
        auto *increment = new QPushButton(QStringLiteral("Increment"), client);
        layout->addWidget(increment);
        connect(increment, &QPushButton::clicked, client, [label, count = 0]() mutable {
            label->setText(QString::number(++count));
        });
    }
    return client;
}

SettingWindow *ApplicationManager::settingsWindow()
{
    return qobject_cast<SettingWindow *>(ensureWindow(QStringLiteral("setting")));
}

void ApplicationManager::applyFilePreferences(const QJsonObject &preferences)
{
    if (m_filePreferences["list"] == preferences["list"] &&
        m_filePreferences["sort"] == preferences["sort"] &&
        m_filePreferences["extensions"] == preferences["extensions"]) return;
    m_filePreferences = preferences;
    for (auto *file : m_desktop->findChildren<FileWindow *>()) file->applyPreferences(preferences);
}

WindowEdge *ApplicationManager::ensureWindow(const QString &id)
{
    Entry *entry = find(id);
    if (!entry) return nullptr;
    if (entry->window) return entry->window;
    if (entry->id == "setting") {
        auto *settings = new SettingWindow(m_settingConfig, m_desktop, m_store->home());
        entry->window = settings;
        connect(settings, &WindowEdge::stateChanged, this, [this](WindowEdge::State state) {
            if (state != WindowEdge::State::Running) m_backgroundPicker = nullptr;
        });
        auto supplyStatus = [this, settings](const QString &page) {
            if (page == "appearance") return; // The desktop owns publication status.
            QString summary;
            const auto screen = QGuiApplication::primaryScreen();
            if (page == "display" && screen)
                summary = QStringLiteral("%1 × %2 • %3").arg(screen->geometry().width()).arg(screen->geometry().height()).arg(QGuiApplication::platformName());
            else if (page == "file")
                summary = m_store->diskBacked() ? QStringLiteral("XOS work disk is connected at /") : QStringLiteral("File is using its local preview provider.");
            else if (page == "disk")
                summary = m_store->diskBacked() ? QStringLiteral("System disk is connected; capacity details are not exposed by the current file API.") : QStringLiteral("No guest disk provider is connected.");
            else if (page == "defaults")
                summary = QStringLiteral("Registered applications: %1.").arg(applicationIds().join(QStringLiteral(", ")));
            else if (page == "installed")
                summary = QStringLiteral("Mobius built-in applications: %1.").arg(applicationIds().join(QStringLiteral(", ")));
            else if (page == "about")
                summary = QStringLiteral("XylophoneOS desktop • Qt %1 • %2").arg(QString::fromLatin1(qVersion()), QGuiApplication::platformName());
            else if (page == "sdk")
                summary = QStringLiteral("Qt Widgets desktop running on %1.").arg(QGuiApplication::platformName());
            settings->supplyStatus(page, summary);
        };
        connect(settings, &SettingWindow::pageRequested, this, supplyStatus);
        connect(settings, &SettingWindow::backgroundPickerRequested, this, [this, settings](bool video) {
            if (video) return;
            m_backgroundPicker = settings;
            openDirectory(m_store->home());
        });
        connect(settings, &SettingWindow::previewChanged, this, &ApplicationManager::settingsPreviewChanged);
        connect(settings, &SettingWindow::videoFrameReady, this, &ApplicationManager::settingsWallpaperFrameChanged);
        connect(settings, &SettingWindow::preferencesSaved, this, [this](const QJsonObject &values) { applyFilePreferences(values); });
        for (const QString &page : {QStringLiteral("display"), QStringLiteral("file"), QStringLiteral("disk"),
                                    QStringLiteral("defaults"), QStringLiteral("installed"), QStringLiteral("about"),
                                    QStringLiteral("sdk")}) supplyStatus(page);
    } else if (entry->id == "file") {
        auto *file = new FileWindow(m_store,m_broker,m_actions,m_desktop);
        if (!m_filePreferences.isEmpty()) file->applyPreferences(m_filePreferences);
        entry->window = file;
        connect(file, &WindowEdge::stateChanged, this, [this](WindowEdge::State state) {
            if (state != WindowEdge::State::Running) m_backgroundPicker = nullptr;
        });
        connect(file,&FileWindow::fileActivated,this,&ApplicationManager::handleFileActivated);
        connect(file,&FileWindow::newWindowRequested,this,[this,file]{openDirectory(file->currentPath(),true);});
    } else entry->window = new WindowEdge(m_desktop);
    entry->window->setObjectName(QStringLiteral("Window_%1").arg(entry->id));
    entry->window->setWindowName(entry->name);
    if (entry->id != "file" && entry->id != "setting") entry->window->setContentWidget(createClient(entry->id, entry->window));
    // Keep the design's square WindowEdge footprint so title controls and
    // Dock transition anchors remain consistent across both sample apps.
    const int width = qMax(280, qRound(418 * m_desktop->height() / 768.0));
    const int height = qMax(280, qRound(418 * m_desktop->height() / 768.0));
    const int offset = entry->id == QStringLiteral("notes") ? 70 : 0;
    if (entry->id != "file" && entry->id != "setting") entry->window->resize(width, height);
    entry->window->move(qMax(0,(m_desktop->width() - entry->window->width()) / 2 + offset),
                        qMax(25,(m_desktop->height() - entry->window->height()) / 2 + offset));
    entry->window->setAvailableGeometry(m_availableGeometry);
    connect(entry->window, &WindowEdge::stateChanged, this,
            [this, id = entry->id](WindowEdge::State state) {
                emit applicationStateChanged(id, state);
            });
    connect(entry->window, &WindowEdge::stackingRequested,
            this, &ApplicationManager::stackingRequested);
    connect(entry->window, &WindowEdge::maximizedChanged,
            this, [this] { emit stackingRequested(); });
    return entry->window;
}

void ApplicationManager::handleFileActivated(const QString &id, const QString &path)
{
    if (m_backgroundPicker && sender() == window("file") && m_store->entry(id).value("type") == "file") {
        auto *settings = m_backgroundPicker;
        m_backgroundPicker = nullptr;
        settings->chooseBackground(path, false);
        activate(QStringLiteral("setting"));
        return;
    }
    m_actions->open(id);
}

void ApplicationManager::activate(const QString &id, bool toggleRunning)
{
    activate(id, toggleRunning, QRect());
}

void ApplicationManager::activate(const QString &id, bool toggleRunning, const QRect &dockIconGeometry)
{
    Entry *entry = find(id);
    if (!entry) return;
    if (entry->id == QStringLiteral("setting")) std::printf("[mobius-setting] activated\n");
    WindowEdge *window = ensureWindow(entry->id);
    if (toggleRunning && window->state() == WindowEdge::State::Running) {
        window->minimizeAnimated();
        return;
    }
    const QRect icon = dockIconGeometry.isValid() ? dockIconGeometry
        : QRect(window->parentWidget()->mapToGlobal(QPoint(window->parentWidget()->width() / 2,
                                                           window->parentWidget()->height() - 30)), QSize(1, 1));
    window->openAnimated(icon);
}

void ApplicationManager::setAvailableGeometry(const QRect &geometry)
{
    m_availableGeometry = geometry;
    for (auto *window : m_desktop->findChildren<WindowEdge *>()) window->setAvailableGeometry(geometry);
}

void ApplicationManager::openDirectory(const QString &path, bool newWindow)
{
    if (!m_store->isDirectory(path)) return;
    auto *file=static_cast<FileWindow *>(ensureWindow("file"));
    if(newWindow) {
        file=new FileWindow(m_store,m_broker,m_actions,m_desktop);
        file->applyPreferences(m_filePreferences);
        file->setAvailableGeometry(m_availableGeometry);
        connect(file,&FileWindow::fileActivated,this,&ApplicationManager::handleFileActivated);
        connect(file,&FileWindow::newWindowRequested,this,[this,file]{openDirectory(file->currentPath(),true);});
        connect(file,&WindowEdge::stackingRequested,this,&ApplicationManager::stackingRequested);
        file->move(35,45);
    }
    file->openDirectory(path);file->openAnimated({});
}
