// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Mobius shell: desktop components hosted by the Interactium Qt platform.
#ifdef XOS_RESIDENT_SHELL
#include "../../aurora_desktop/session_client.hpp"
#include "shell/resident_session.h"
#endif
#include "shell/background.h"
#include <QApplication>
#include <QFont>
#include <QLabel>
#include <QVBoxLayout>
#include <QPushButton>
#include <QPlainTextEdit>
#include "shell/fileworkspace.h"
#include <QtPlugin>
#include <cstdio>
#ifdef __XOS__
Q_IMPORT_PLUGIN(QXosIntegrationPlugin)
#endif
int main(int argc, char **argv) {
#ifdef XOS_RESIDENT_SHELL
    mobius::session::client runtime;
    if (argc < 2 || !xos::sdk::equal(argv[argc - 1], "--mu1")) return 2;
    const auto result = runtime.open();
    if (result) {
        std::printf("MU1_DESKTOP_HELLO_FAILED error=%lld\n", static_cast<long long>(result));
        return 1;
    }
    argv[--argc] = nullptr;
#endif
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("Mobius"));
    app.setStyle(QStringLiteral("Fusion"));
    app.setFont(QFont(QStringLiteral("DejaVu Sans"), 10));
    if(app.arguments().contains("--notes-peer")) {
        QWidget peer;peer.setWindowTitle("Mobius Notes");peer.setGeometry(430,20,350,300);
        peer.setStyleSheet("QWidget{background:#e8edf3;color:#182535;} QPlainTextEdit,QListWidget{background:white;}");
        FileStore store;FileDragBroker broker(&store);
        auto *layout=new QVBoxLayout(&peer);
        layout->addWidget(new QLabel("Independent Notes: drop one file to open",&peer));
        auto *editor=new QPlainTextEdit(&peer);editor->setObjectName("PeerEditor");layout->addWidget(editor,1);
        auto *attachment=new FileSurface(&store,&broker,&peer);attachment->setObjectName("PeerAttachment");
        attachment->setFixedHeight(50);layout->addWidget(attachment);
        auto refresh=[&]{
            attachment->clear();const auto id=editor->property("fileId").toString();const auto entry=store.entry(id);
            if(entry.isEmpty())return;
            auto *item=new QListWidgetItem(mobiusFileIcon("file"),entry.value("name").toString(),attachment);
            item->setData(FileIdRole,id);item->setData(FilePathRole,entry.value("path").toString());
            item->setData(FileDirectoryRole,false);
        };
        broker.registerReceiver(editor,[&](const QStringList &ids){
            if(ids.size()!=1 || store.entry(ids.first()).value("type")!="file")return false;
            editor->setProperty("fileId",ids.first());editor->setPlainText(store.content(ids.first()));refresh();
            std::printf("[mobius-notes-peer] opened=%s\n",qPrintable(store.entry(ids.first()).value("path").toString()));return true;
        });
        auto *save=new QPushButton("Save",&peer);layout->addWidget(save);
        QObject::connect(save,&QPushButton::clicked,&peer,[&]{store.writeText(editor->property("fileId").toString(),editor->toPlainText());refresh();});
        QObject::connect(&store,&FileStore::changed,&peer,refresh);
        peer.show();std::printf("[mobius-notes-peer] ready\n");return app.exec();
    }
    if(app.arguments().contains("--file-peer")) {
        QWidget peer;peer.setWindowTitle("Mobius File transfer peer");peer.setGeometry(430,260,350,260);
        peer.setStyleSheet("QWidget{background:#e8edf3;color:#182535;} QListWidget{background:white;}");
        FileStore store;FileDragBroker broker(&store);FileActions actions(&store,&peer);
        auto *layout=new QVBoxLayout(&peer);layout->addWidget(new QLabel("Independent process: Downloads",&peer));
        auto *surface=new FileSurface(&store,&broker,&peer);surface->directory=store.home()+"/Downloads";
        surface->setObjectName("PeerFiles");surface->setViewMode(QListView::IconMode);surface->setIconSize(QSize(44,44));surface->setGridSize(QSize(110,80));
        layout->addWidget(surface);
        surface->context=[&](const QString &id,const QStringList &selection,const QPoint &point){
            actions.menu("directory",id,surface->directory,point,selection);
        };
        auto *label=new QLabel("Drop files here; drag them back to Desktop.",&peer);layout->addWidget(label);
        QObject::connect(&store,&FileStore::changed,surface,&FileSurface::refreshDesktop);
        surface->refreshDesktop();peer.show();
        std::printf("[mobius-file-peer] ready directory=%s\n", qPrintable(surface->directory));
        return app.exec();
    }
    Background desktop;
    desktop.show();
#ifdef XOS_SESSION_APPEARANCE
    desktop.publish_appearance();
#endif
#ifdef XOS_RESIDENT_SHELL
    mobius::attach_session(desktop, runtime);
#endif
    std::printf("[mobius] ready: Interactium desktop %dx%d\n", desktop.width(), desktop.height());
    return app.exec();
}
