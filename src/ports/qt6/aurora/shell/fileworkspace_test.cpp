// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "background.h"
#include "application_manager.h"
#include "fileworkspace.h"
#include "filewindow.h"
#include "docker.h"
#include "contextmenu.h"
#include "settingwindow.h"
#include <QApplication>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QContextMenuEvent>
#include <QJsonDocument>
#include <QLineEdit>
#include <QFontDatabase>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QMouseEvent>
#include <QToolButton>
#include <QSignalSpy>
#include <QtTest/QTest>
#include <cstdio>
#include <cstdlib>
#include <QTemporaryDir>
#include <QFile>
#include <QMessageBox>
#include <QTimer>

static void check(bool v,const char *message){if(!v){std::fprintf(stderr,"FAIL: %s\n",message);std::exit(1);}}
int main(int argc,char **argv){
    QApplication app(argc,argv);app.setStyle("Fusion");
    QFontDatabase::addApplicationFont("build/qt_enabled/qt_source/src/3rdparty/wasm/DejaVuSans.ttf");
    app.setFont(QFont("DejaVu Sans",10));
    {
        FileStore store;
        FileSurface view(&store,nullptr);
        view.desktop=true;view.directory=store.desktopPath();view.setViewMode(QListView::IconMode);
        view.resize(480,240);view.show();view.refreshDesktop();
        for (int side : {32,52,72}) {
            view.setDesktopIconSize(side);QCoreApplication::processEvents();
            auto *entry=view.item(0);const auto index=view.model()->index(0,0);
            const auto cell=view.visualItemRect(entry);
            const auto render=[&](QStyle::State state) {
                QImage image(view.viewport()->size(),QImage::Format_ARGB32_Premultiplied);image.fill(Qt::transparent);
                QPainter paint(&image);QStyleOptionViewItem option;option.rect=cell;option.state=state;
                view.itemDelegate()->paint(&paint,option,index);return image;
            };
            auto idle=render(QStyle::State_HasFocus|QStyle::State_MouseOver);
            auto selected=render(QStyle::State_Selected);
            view.beginRename(entry->data(FileIdRole).toString());
            auto *editor=view.viewport()->findChild<QLineEdit *>();check(editor,"desktop inline editor exists");
            const QRect caption=editor->geometry();
            const QPoint padding(caption.left()+2,caption.center().y());
            check(idle.pixelColor(padding).alpha()==0,"focused or hovered caption padding is transparent");
            check(selected.pixelColor(padding).alpha()>0,"editor overlaps the selection behind the filename");
            check(qAbs(cell.center().x()-caption.center().x())<=1 && editor->alignment().testFlag(Qt::AlignHCenter),
                  "desktop editor shares caption center at each icon size");
            auto editing=render(QStyle::State_Selected);
            for(int y=caption.top();y<=caption.bottom();++y)for(int x=caption.left();x<=caption.right();++x)
                check(editing.pixelColor(x,y).alpha()==0,"original caption is hidden beneath editor");
            QTest::keyClick(editor,Qt::Key_Return);QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        }
    }
    {
        QWidget host;host.resize(800,600);host.show();QTest::qWait(20);
        ContextMenu menu(&host);QSignalSpy triggered(&menu,&ContextMenu::actionTriggered);
        menu.openAt(host.mapToGlobal(QPoint(120,120)),ContextMenu::Kind::Folder,false);
        QTest::qWait(240);
        const int scale=qMax(1,qRound(host.height()/768.0*1000));
        const int width=qRound(220.0*scale/1000.0),margin=qRound(8.0*scale/1000.0);
        const int row=qRound(40.0*scale/1000.0),header=qRound(70.0*scale/1000.0);
        const int cell=(width-2*margin)/3;
        check(menu.mainActionIds()==QStringList({"file-open","file-quick-look","file-copy-address","file-rename","file-compress","file-delete","file-config"}),
              "folder menu omits Open As");
        check(!menu.actionEnabled("file-paste"),"Paste disabled without file clipboard");
        const auto bluePixels=[](const QImage &image,const QRect &region){
            int count=0;const QRect r=region.intersected(image.rect());
            for(int y=r.top();y<=r.bottom();++y)for(int x=r.left();x<=r.right();++x)
                if(image.pixelColor(x,y)==QColor("#168BFF"))++count;
            return count;
        };
        QTest::mouseMove(&menu,QPoint(margin+cell/2,margin+header/2));QTest::qWait(20);
        const QImage quickHover=menu.grab().toImage();
        const QRect quickRect(margin,margin,cell,header);
        check(bluePixels(quickHover,quickRect)>100,"quick action hover highlight");
        const int listTop=margin+header+8;
        QTest::mouseClick(&menu,Qt::LeftButton,Qt::NoModifier,QPoint(margin+2*cell+cell/2,margin+header/2));
        check(triggered.isEmpty()&&menu.isVisible(),"disabled Paste cannot be activated");
        QTest::mouseMove(&menu,QPoint(margin+width/2,listTop+row/2));QTest::qWait(20);
        const QImage listHover=menu.grab().toImage();
        check(bluePixels(listHover,quickRect)==0,"list hover clears quick action highlight");
        check(bluePixels(listHover,QRect(margin,listTop,width-2*margin,row))>100,
              "list row receives shared hover highlight");
        const int compressTop=listTop+4*row;
        QTest::mouseMove(&menu,QPoint(margin+width/2,compressTop+row/2));QTest::qWait(20);
        check(menu.submenuVisible(),"Compress submenu opens on hover");
        check(menu.submenuActionIds()==QStringList({"file-compress-none"})&&!menu.actionEnabled("file-compress-none"),
              "Compress submenu shows disabled no-software row");
        QTest::mouseMove(&menu,QPoint(width+margin+width/2,compressTop+margin+row/2));QTest::qWait(20);
        const QImage submenuHover=menu.grab().toImage();
        check(bluePixels(submenuHover,QRect(width+margin+2,compressTop+2,width-2*margin-4,row-4))==0,
              "disabled Compress row has no hover highlight");
        menu.dismiss();QTest::qWait(180);

        menu.openAt(host.mapToGlobal(QPoint(120,120)),ContextMenu::Kind::File,true);
        check(menu.mainActionIds()==QStringList({"file-open","file-open-as","file-quick-look","file-copy-address","file-rename","file-compress","file-delete","file-config"}),
              "file menu includes Open As");
        check(menu.actionEnabled("file-paste"),"Paste enabled with file clipboard");
        menu.dismiss();QTest::qWait(180);

        menu.openAt(host.mapToGlobal(QPoint(120,120)),ContextMenu::Kind::Directory,false);
        const int blankRowTop=margin;
        QTest::mouseMove(&menu,QPoint(margin+width/2,blankRowTop+row/2));QTest::qWait(20);
        check(menu.submenuActionIds()==QStringList({"view-small","view-medium","view-large","view-list"}),
              "File blank-area View includes List");
        QTest::mouseMove(&menu,QPoint(margin+width/2,blankRowTop+row+row/2));QTest::qWait(20);
        check(menu.submenuActionIds()==QStringList({"create-text","create-folder"}),
              "Create submenu has text document and folder");
        menu.dismiss();QTest::qWait(180);

        menu.openAt(host.mapToGlobal(QPoint(120,120)),ContextMenu::Kind::Desktop,false);
        QTest::mouseMove(&menu,QPoint(margin+width/2,blankRowTop+row/2));QTest::qWait(20);
        check(menu.submenuActionIds()==QStringList({"view-small","view-medium","view-large"}),
              "Desktop View has three icon sizes");
        // Switching submenus must erase the previous larger panel, including corners.
        QTest::mouseMove(&menu,menu.actionRect("create").center());QTest::qWait(240);
        check(menu.submenuActionIds()==QStringList({"create-text","create-folder"}),"only Create submenu remains active");
        const auto pixels=menu.grab().toImage();
        check(pixels.pixelColor(0,0).alpha()==0,"rounded menu corner stays transparent");
        check(pixels.pixelColor(menu.width()-1,0).alpha()==0,"unused submenu area is cleared");
        // Qt popups may route outside presses to the popup itself.
        const QPoint outside(menu.width()+20,menu.height()+20);
        QMouseEvent outsidePress(QEvent::MouseButtonPress,QPointF(outside),QPointF(menu.mapToGlobal(outside)),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(&menu,&outsidePress);
        check(!menu.isVisible(),"outside press routed to popup closes menu");
        menu.openAt(host.mapToGlobal(QPoint(120,120)),ContextMenu::Kind::Desktop);
        ContextMenu other(&host);
        other.openAt(host.mapToGlobal(QPoint(250,120)),ContextMenu::Kind::Desktop);
        check(!menu.isVisible()&&other.isVisible(),"opening another context menu closes the previous owner");
        other.dismiss();QTest::qWait(180);host.hide();
    }
    {
        QTemporaryDir disk;check(disk.isValid(),"temporary disk sandbox");
        FileStore writer(nullptr,disk.path()),reader(nullptr,disk.path());
        check(writer.diskBacked()&&reader.isDirectory("/"),"real disk root");
        check(writer.createFolder("/","RootFolder"),"create folder at disk root");
        check(!writer.createText("/","Root.txt","root file").isEmpty(),"create text at disk root");
        check(writer.settings().value("locations").toArray().last().toObject().value("path")=="/","disk sidebar");
        const auto diskLocation=writer.settings().value("locations").toArray().last().toObject();
        check(diskLocation.value("storage").toBool() && diskLocation.value("icon")=="disk","disk belongs to Storage");
        check(!mobiusFileIcon("desktop").isNull() && !mobiusFileIcon("download").isNull(),"Desktop and Download SVG assets");
        const auto id=writer.createText(writer.home()+"/Documents","Persistent.txt","on disk");
        check(!id.isEmpty(),"create real file");
        QStringList resolved;const auto offer=writer.offer({id});
        check(reader.decodeOffer(offer,&resolved)&&reader.content(resolved[0])=="on disk","independent provider offer");
        check(reader.transfer(resolved,reader.desktopPath(),false),"disk move");
        check(writer.idAt(writer.home()+"/Documents/Persistent.txt").isEmpty(),"source really removed");
        const auto moved=writer.idAt(writer.desktopPath()+"/Persistent.txt");
        check(writer.writeText(moved,"saved after move"),"atomic disk save");
        check(reader.content(moved)=="saved after move","peer reads saved data");
        check(reader.transfer({moved},reader.home()+"/Downloads",true),"disk copy");
        check(!reader.transfer({moved,"disk-bad"},reader.home()+"/Videos",false),"invalid batch fails before mutations");
        check(!writer.idAt(writer.desktopPath()+"/Persistent.txt").isEmpty(),"failed batch retained source");
        FileStore restarted(nullptr,disk.path());
        check(restarted.content(restarted.idAt(restarted.home()+"/Downloads/Persistent.txt"))=="saved after move","restart persistence");
        check(writer.idAt("/../outside").isEmpty(),"path escape rejected");
        check(writer.createFolder(writer.desktopPath(),"Tree"),"real directory create");
        const auto tree=writer.idAt(writer.desktopPath()+"/Tree");
        check(!writer.createText(writer.desktopPath()+"/Tree","child.txt","nested").isEmpty(),"nested real file");
        check(writer.transfer({tree},writer.home()+"/Pictures",true),"disk subtree copy");
        check(restarted.content(restarted.idAt(restarted.home()+"/Pictures/Tree/child.txt"))=="nested","copied bytes persist");
        check(writer.renameEntry(writer.idAt(writer.home()+"/Pictures/Tree"),"Renamed Tree"),"disk folder rename");
        check(restarted.content(restarted.idAt(restarted.home()+"/Pictures/Renamed Tree/child.txt"))=="nested",
              "disk folder rename preserves children");
        check(writer.removeEntry(writer.idAt(writer.home()+"/Pictures/Renamed Tree")),"recursive disk delete");
        check(writer.idAt(writer.home()+"/Pictures/Renamed Tree/child.txt").isEmpty(),"recursive disk delete removes descendants");
    }
    FileStore storage;
    const auto home=storage.home();const auto desk=storage.desktopPath();
    check(storage.entries(home).size()==5,"Applications is hidden from user folders");
    const auto readme=storage.idAt(home+"/Documents/Read me.txt");
    const auto before=storage.offer({readme});QStringList ids;
    check(storage.decodeOffer(before,&ids)&&ids==QStringList{readme},"offer round trip");
    check(!storage.decodeOffer("{}",&ids),"malformed offer rejection");
    check(storage.transfer({readme},desk,false),"move file");
    check(storage.idAt(desk+"/Read me.txt")==readme,"stable id after move");
    check(!storage.decodeOffer(before,&ids),"stale revision rejection");
    const auto revision=storage.revision();
    check(!storage.transfer({readme},desk,false)&&storage.revision()==revision,"collision is atomic");
    check(!storage.transfer({readme,"bad-id"},home+"/Videos",false)&&storage.idAt(desk+"/Read me.txt")==readme,"batch rollback");
    const auto projects=storage.idAt(desk+"/Projects");
    check(storage.createFolder(desk+"/Projects","Nested"),"folder creation");
    check(!storage.transfer({projects},desk+"/Projects/Nested",false),"self descendant rejection");
    check(storage.transfer({projects},home+"/Documents",true),"recursive copy");
    check(storage.isDirectory(home+"/Documents/Projects/Nested"),"copy subtree");
    check(storage.idAt(home+"/Documents/Projects")!=projects,"copy identity");
    check(!storage.createFolder(home,"../escape"),"invalid folder name");
    const auto operationFolder=home+"/Documents/Action Folder";
    check(storage.createFolder(home+"/Documents","Action Folder"),"create folder for rename and delete");
    const auto operationFile=storage.createText(operationFolder,"inside.txt","operation test");
    check(!operationFile.isEmpty(),"create nested operation file");
    check(storage.renameEntry(storage.idAt(operationFolder),"Renamed Folder"),"mock folder rename");
    check(storage.content(storage.idAt(home+"/Documents/Renamed Folder/inside.txt"))=="operation test",
          "mock rename preserves descendant path and data");
    check(!storage.renameEntry(storage.idAt(home+"/Documents/Renamed Folder"),"../escape"),"invalid rename rejected");
    check(storage.removeEntry(storage.idAt(home+"/Documents/Renamed Folder")),"mock recursive delete");
    check(storage.idAt(home+"/Documents/Renamed Folder/inside.txt").isEmpty(),"mock recursive delete removes descendants");
    check(!storage.removeEntry(storage.idAt(home+"/Documents")),"default user directory protected from deletion");

    // Verify menu contexts, clipboard actions, and creation; store tests cover mutations.
    {
        FileStore data;QWidget canvas;canvas.resize(800,600);canvas.show();QTest::qWait(20);
        FileActions actions(&data,&canvas);
        const QPoint anchor=canvas.mapToGlobal(QPoint(100,100));
        auto openMenu=[&](const QString &id,const QString &directory,const QStringList &selection={}) {
            actions.menu("directory",id,directory,anchor,selection);
            QCoreApplication::processEvents();
            return canvas.findChild<ContextMenu *>("MobiusContextMenu");
        };
        {
            QSignalSpy settingRequest(&actions, &FileActions::applicationRequested);
            auto *menu=openMenu({},data.desktopPath());
            QTest::mouseClick(menu,Qt::LeftButton,Qt::NoModifier,menu->actionRect("setting").center());
            QCoreApplication::processEvents();
            check(settingRequest.size()==1 && settingRequest.first().first().toString()=="setting",
                  "desktop Setting action requests the registered Setting application");
        }
        {
            auto *menu=openMenu({},data.desktopPath());
            bool shown=false;
            QTimer::singleShot(20,&canvas,[&] {
                for(auto *widget : QApplication::topLevelWidgets())
                    if(auto *box=qobject_cast<QMessageBox *>(widget)) {
                        shown=box->isVisible()&&!menu->isVisible();box->accept();
                    }
            });
            QTest::mouseClick(menu,Qt::LeftButton,Qt::NoModifier,menu->actionRect("open-terminal").center());
            QTest::qWait(80);
            check(shown,"unlinked Terminal action displays MessageBox after popup closes");
        }
        const QString sourceId=data.idAt(data.home()+"/Documents/Read me.txt");
        auto *menu=openMenu(sourceId,data.home()+"/Documents",{sourceId});
        check(menu&&menu->kind()==ContextMenu::Kind::File,"right-click file selects file menu");
        check(!menu->actionEnabled("file-paste"),"Paste starts disabled without file clipboard");
        QTest::mouseClick(menu,Qt::LeftButton,Qt::NoModifier,menu->actionRect("file-copy").center()); QCoreApplication::processEvents();
        check(actions.hasFileClipboard(),"Copy places file references on shared clipboard");
        const QString folderId=data.idAt(data.desktopPath()+"/Projects");
        menu=openMenu(folderId,data.desktopPath(),{folderId});
        check(menu&&menu->actionEnabled("file-paste"),"Paste enabled on folder when file clipboard is populated");
        QTest::mouseClick(menu,Qt::LeftButton,Qt::NoModifier,menu->actionRect("file-paste").center()); QCoreApplication::processEvents();
        check(!data.idAt(data.desktopPath()+"/Projects/Read me.txt").isEmpty(),"Paste copies selected file into target folder");

        menu=openMenu(folderId,data.desktopPath(),{folderId});
        QTest::mouseClick(menu,Qt::LeftButton,Qt::NoModifier,menu->actionRect("file-copy-address").center()); QCoreApplication::processEvents();
        check(actions.clipboardText()==QString("\"")+data.desktopPath()+"/Projects\""&&!actions.hasFileClipboard(),
              "Copy Address writes quoted folder path and replaces file clipboard");

        menu=openMenu({},data.home()+"/Documents");
        QTest::mouseMove(menu,menu->actionRect("create").center());QTest::qWait(20);
        QTest::mouseClick(menu,Qt::LeftButton,Qt::NoModifier,menu->actionRect("create-text").center()); QCoreApplication::processEvents();
        check(!data.idAt(data.home()+"/Documents/New Text 1.txt").isEmpty(),"Create menu creates a text document");

        const QString renameId=data.idAt(data.desktopPath()+"/Projects/Read me.txt");
        menu=openMenu(renameId,data.desktopPath()+"/Projects",{renameId});
        check(menu->mainActionIds().contains("file-rename")&&menu->mainActionIds().contains("file-delete"),
              "file menu exposes Rename and Delete actions");
        canvas.hide();
    }


    // Rubber-band selection must survive release, refresh and a batch drag.
    {
        FileStore data;QWidget canvas;canvas.resize(760,480);
        FileDragBroker broker(&data,&canvas);
        FileSurface source(&data,&broker,&canvas),target(&data,&broker,&canvas);
        source.setGeometry(0,0,300,400);target.setGeometry(360,0,300,400);
        source.directory=data.home()+"/Documents";target.directory=data.desktopPath();
        source.refreshDesktop();target.refreshDesktop();canvas.show();canvas.raise();QTest::qWait(50);
        const QPoint start(280,350),end(2,2);
        QTest::mousePress(source.viewport(),Qt::LeftButton,Qt::NoModifier,start);
        QMouseEvent move(QEvent::MouseMove,end,source.viewport()->mapToGlobal(end),Qt::NoButton,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(source.viewport(),&move);
        QTest::mouseRelease(source.viewport(),Qt::LeftButton,Qt::NoModifier,end);
        check(source.selectedItems().size()==4,"rubber-band release retains every file");
        const auto selected=source.selectedIds();source.refreshDesktop();
        check(source.selectedItems().size()==4,"desktop refresh retains multiselection");
        const QPoint press=source.visualItemRect(source.item(0)).center();
        QTest::mousePress(source.viewport(),Qt::LeftButton,Qt::NoModifier,press);
        check(source.selectedItems().size()==4,"press selected file preserves drag batch");
        const auto global=target.viewport()->mapToGlobal(QPoint(180,250));
        const auto local=source.viewport()->mapFromGlobal(global);
        QMouseEvent drag(QEvent::MouseMove,local,global,Qt::NoButton,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(source.viewport(),&drag);
        QMouseEvent release(QEvent::MouseButtonRelease,local,global,Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
        QApplication::sendEvent(source.viewport(),&release);
        for(const auto &id:selected)check(data.entry(id).value("path").toString().startsWith(data.desktopPath()+"/"),"batch drag transfers every selected file");
        canvas.hide();
    }

    // Exercise the actual pointer broker rather than calling transfer directly.
    {
        FileStore data;QWidget canvas;canvas.resize(760,480);
        FileDragBroker broker(&data,&canvas);
        FileSurface source(&data,&broker,&canvas),target(&data,&broker,&canvas);
        source.setGeometry(0,0,300,400);target.setGeometry(360,0,300,400);
        source.directory=data.home()+"/Documents";target.directory=data.desktopPath();
        source.refreshDesktop();target.refreshDesktop();
        canvas.show();canvas.raise();QTest::qWait(50);
        const auto gesture=[&](FileSurface *from,const QPoint &destination,bool cancel){
            const QPoint start=from->visualItemRect(from->item(0)).center();
            const QPoint end=from->viewport()->mapFromGlobal(destination);
            QTest::mousePress(from->viewport(),Qt::LeftButton,Qt::NoModifier,start);
            QMouseEvent move(QEvent::MouseMove,end,destination,Qt::NoButton,Qt::LeftButton,Qt::NoModifier);
            QApplication::sendEvent(from->viewport(),&move);
            if(cancel)QTest::keyClick(from,Qt::Key_Escape);
            QMouseEvent release(QEvent::MouseButtonRelease,end,destination,Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
            QApplication::sendEvent(from->viewport(),&release);
        };
        const auto selected=source.item(0)->data(FileIdRole).toString();
        gesture(&source,target.viewport()->mapToGlobal(QPoint(160,180)),false);
        check(data.entry(selected).value("path").toString().startsWith(data.desktopPath()+"/"),"pointer broker cross window move");
        source.refreshDesktop();target.refreshDesktop();const auto rev=data.revision();
        gesture(&source,target.viewport()->mapToGlobal(QPoint(160,180)),true);
        check(data.revision()==rev,"Escape cancels drag");
        target.desktop=true;target.setViewMode(QListView::IconMode);target.setGridSize(QSize(85,85));target.doItemsLayout();
        const auto oldPosition=target.visualItemRect(target.item(0)).topLeft();
        gesture(&target,target.viewport()->mapToGlobal(QPoint(160,270)),false);
        check(target.visualItemRect(target.item(0)).topLeft()!=oldPosition,"free desktop icon placement");
        // Application receive is a reference handoff: no source mutation.
        QPlainTextEdit receiver(&canvas);receiver.setGeometry(360,0,300,400);receiver.show();receiver.raise();
        bool accepts=true;
        QStringList received;broker.registerReceiver(&receiver,[&](QStringList ids){if(!accepts)return false;received=ids;return true;});
        source.refreshDesktop();gesture(&source,receiver.mapToGlobal(QPoint(160,180)),false);
        check(received.size()==1 && data.revision()==rev,"application reference handoff");
        accepts=false;
        check(!broker.receiveOffer(data.offer(source.selectedIds()),receiver.mapToGlobal(QPoint(160,180)),false),"application rejection is acknowledged");
        check(data.revision()==rev,"rejected application drop leaves source intact");
        canvas.hide();
    }

    Background desktop;desktop.show();QTest::qWait(100);
    auto *manager=desktop.findChild<ApplicationManager *>();auto *dock=desktop.findChild<Docker *>();
    check(manager&&dock,"desktop composition");
    auto *surface=desktop.findChild<FileSurface *>("Desktop");check(surface&&surface->count()==2,"desktop files");
    QTest::mouseClick(dock->findChild<QToolButton *>("file"),Qt::LeftButton);QTest::qWait(500);
    auto *file=static_cast<FileWindow *>(manager->window("file"));check(file&&file->isVisible(),"File Dock launch");
    file->openDirectory(manager->fileStore()->home()+"/Documents");
    auto *entries=file->findChild<FileSurface *>("FileEntries");check(entries&&entries->count()==4,"File provider listing");
    entries->item(0)->setSelected(true);entries->item(1)->setSelected(true);
    entries->setCurrentItem(entries->item(1),QItemSelectionModel::NoUpdate);
    file->supplyThumbnail(entries->item(0)->data(FileIdRole).toString(),QPixmap());
    check(entries->selectedItems().size()==2,"File rebuild preserves multiselection");
    auto *address=file->findChild<QLineEdit *>("FileAddress");address->setText("/not-a-directory");
    QTest::keyClick(address,Qt::Key_Return);check(file->currentPath().endsWith("Documents"),"invalid navigation");
    {
        const QPoint menuAnchor=desktop.mapToGlobal(QPoint(100,100));
        QContextMenuEvent blank(QContextMenuEvent::Mouse,QPoint(100,400),menuAnchor);
        QApplication::sendEvent(entries->viewport(),&blank);
        auto *menu=desktop.findChild<ContextMenu *>("MobiusContextMenu");
        check(menu&&menu->kind()==ContextMenu::Kind::Directory,"File blank-space menu context");
        auto hoverAction=[](ContextMenu *target,const QString &action) {
            const QPoint position=target->actionRect(action).center();
            QMouseEvent move(QEvent::MouseMove,QPointF(position),QPointF(target->mapToGlobal(position)),
                             Qt::NoButton,Qt::NoButton,Qt::NoModifier);
            QApplication::sendEvent(target,&move);
        };
        hoverAction(menu,"view");QTest::qWait(20);
        check(menu->submenuActionIds().contains("view-list"),"File View submenu exposes List action");
        QTest::mouseClick(menu,Qt::LeftButton,Qt::NoModifier,menu->actionRect("view-list").center()); QCoreApplication::processEvents();
        check(file->listViewEnabled(),"File blank-space List action switches to List view");
        QContextMenuEvent again(QContextMenuEvent::Mouse,QPoint(700,400),menuAnchor);
        QApplication::sendEvent(entries->viewport(),&again);
        menu=desktop.findChild<ContextMenu *>("MobiusContextMenu");
        QSignalSpy viewAction(menu,&ContextMenu::actionTriggered);
        hoverAction(menu,"view");QTest::qWait(20);
        check(menu->submenuActionIds()==QStringList({"view-small","view-medium","view-large","view-list"}),
              "File view submenu stays available after List selection");
        QTest::mouseClick(menu,Qt::LeftButton,Qt::NoModifier,menu->actionRect("view-medium").center()); QCoreApplication::processEvents();
        check(viewAction.size()==1&&viewAction.first().first().toString()=="view-medium","File icon size menu activates Medium icons");
        check(!file->listViewEnabled()&&file->iconSize()==84,"File icon preset restores icon view");
    }
    const auto *store=manager->fileStore();
    auto offer=store->offer({store->idAt(store->home()+"/Documents/Read me.txt")});
    file->openDirectory(store->home()+"/Videos");
    check(entries->acceptOffer(offer,entries->viewport()->mapToGlobal(QPoint(220,150)),false),"cross view transfer");
    check(entries->count()==1,"view refresh after transfer");
    check(surface->acceptOffer(store->offer({store->idAt(store->home()+"/Videos/Read me.txt")}),surface->viewport()->mapToGlobal(QPoint(250,180)),false),"file to desktop");
    check(surface->count()==3,"desktop live refresh");
    manager->fileActions()->open(store->idAt(store->desktopPath()+"/Welcome.txt"));QTest::qWait(500);
    auto *editor=manager->window("notes")->findChild<QPlainTextEdit *>();
    check(editor&&editor->toPlainText().contains("Welcome"),"file association");
    auto *attachment=manager->window("notes")->findChild<FileSurface *>("NotesFileAttachment");
    check(attachment&&attachment->count()==1,"application outbound attachment");
    manager->fileActions()->open(store->idAt(store->home()+"/Downloads/Unknown.data"));
    auto *popup=desktop.findChild<QWidget *>("MobiusContextMenu");check(popup&&popup->isVisible(),"unknown file chooser");popup->hide();
    QContextMenuEvent menu(QContextMenuEvent::Mouse,QPoint(700,400),desktop.mapToGlobal(QPoint(100,100)));
    QApplication::sendEvent(surface->viewport(),&menu);check(desktop.findChild<QWidget *>("MobiusContextMenu")->isVisible(),"desktop context menu");
    auto *desktopMenu=desktop.findChild<ContextMenu *>("MobiusContextMenu");
    check(desktopMenu->kind()==ContextMenu::Kind::Desktop,"desktop blank-area menu context");
    const QPoint desktopView=desktopMenu->actionRect("view").center();
    QMouseEvent desktopHover(QEvent::MouseMove,QPointF(desktopView),QPointF(desktopMenu->mapToGlobal(desktopView)),
                             Qt::NoButton,Qt::NoButton,Qt::NoModifier);
    QApplication::sendEvent(desktopMenu,&desktopHover);QTest::qWait(20);
    check(desktopMenu->submenuActionIds()==QStringList({"view-small","view-medium","view-large"}),
          "Desktop View submenu exposes icon sizes");
    QSignalSpy desktopAction(desktopMenu,&ContextMenu::actionTriggered);
    QTest::mouseClick(desktopMenu,Qt::LeftButton,Qt::NoModifier,desktopMenu->actionRect("view-large").center()); QCoreApplication::processEvents();
    check(desktopAction.size()==1&&desktopAction.first().first().toString()=="view-large","Desktop Large icons action dispatch");
    check(surface->iconSize()==QSize(72,72),"Desktop Large icons action resizes desktop icons");
    manager->openDirectory(store->home()+"/Downloads",true);QTest::qWait(500);
    check(desktop.findChildren<FileWindow *>().size()==2,"multiple File windows");
    if(argc>1)check(desktop.grab().save(QString::fromLocal8Bit(argv[1])),"workspace screenshot");
    std::puts("PASS: mock provider, atomic transfers, stable ids, stale offers, File migration, desktop sync, open-with, context menu, multiple windows");
}
