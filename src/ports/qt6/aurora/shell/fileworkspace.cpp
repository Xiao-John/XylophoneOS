// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "fileworkspace.h"
#include "contextmenu.h"
#include <QApplication>
#include <QContextMenuEvent>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLabel>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>
#include <QImage>
#include <QTimer>
#include <QSaveFile>
#include <QDateTime>
#include <QClipboard>
#include <QGuiApplication>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QRubberBand>
#include <QItemSelectionModel>
#include <QStyledItemDelegate>
#include <QProxyStyle>
#ifdef __XOS__
#include "../../editor/safe_file.hpp"
#include <xos/file_client.hpp>
extern "C" long long xos_file_drag_begin(QWindow*,const char*,unsigned);
extern "C" long long xos_file_drag_status(QWindow*);
extern "C" void xos_file_drag_cancel(QWindow*);
#endif
#include <cstdio>

namespace {
bool within(const QString &path, const QString &base) { return path == base || path.startsWith(base + '/'); }
QString parentPath(const QString &path) { return path.left(path.lastIndexOf('/')); }

bool rename_disk_entry(const QString &source, const QString &target) {
    if (source.isEmpty() || target.isEmpty()) return false;
#ifdef __XOS__
    // A competing creator can win after the UI preflight. Only Files can
    // check and move in one request, preserving open files and whole trees.
    xos::file::client client{};
    return client.init() && client.rename_noreplace(source.toUtf8().constData(),
                                                    target.toUtf8().constData()) == 0;
#else
    return QDir().rename(source, target);
#endif
}

class RenameEditorStyle final : public QProxyStyle {
public:
    RenameEditorStyle() : QProxyStyle(QStringLiteral("Fusion")) {}
    int pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const override {
        if (metric == PM_TextCursorWidth) return 0;
        return QProxyStyle::pixelMetric(metric, option, widget);
    }
};

class DesktopRenameEditor final : public QLineEdit {
public:
    explicit DesktopRenameEditor(QWidget *parent) : QLineEdit(parent) {
        auto *caretStyle = new RenameEditorStyle;
        caretStyle->setParent(this);
        setStyle(caretStyle);
        connect(this, &QLineEdit::cursorPositionChanged, this, [this] { update(); });
        connect(this, &QLineEdit::selectionChanged, this, [this] { update(); });
    }
protected:
    void paintEvent(QPaintEvent *event) override {
        QLineEdit::paintEvent(event);
        if (!hasFocus() || hasSelectedText()) return;
        const QRect cursor = cursorRect();
        // Qt 6.8 pads the zero-width cursor update rectangle by five pixels on
        // the left and four on the right. Its center is one pixel left of the caret.
        const QRect line(cursor.center().x() + 1, cursor.top(), 1, fontMetrics().height());
        QPainter painter(this);
        painter.fillRect(line.intersected(contentsRect().adjusted(2, 2, -2, -2)), QColor(96, 96, 96, 128));
    }
};
}

// Desktop labels and their inline editors occupy the same viewport rectangle.
class DesktopItemDelegate final : public QStyledItemDelegate {
public:
    explicit DesktopItemDelegate(FileSurface *view) : QStyledItemDelegate(view), view(view) {}
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override {
        return view->gridSize();
    }
    QRect iconRect(const QRect &cell) const {
        const QSize icon = view->iconSize();
        return QRect(cell.x() + (cell.width() - icon.width()) / 2, cell.y() + 4,
                     icon.width(), icon.height());
    }
    QRect captionRect(const QRect &cell) const {
        const int top = iconRect(cell).bottom() + 5;
        return QRect(cell.x() + 2, top, cell.width() - 4, view->fontMetrics().height() + 8);
    }
    void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &index) const override {
        const QRect icon = iconRect(o.rect), caption = captionRect(o.rect);
        const bool editing = editingIndex == index;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->setFont(view->font());
        if (o.state & QStyle::State_Selected) {
            p->setPen(Qt::NoPen);
            p->setBrush(QColor(80, 130, 220, 130));
            p->drawRoundedRect(icon.adjusted(-3, -3, 3, 3), 6, 6);
            if (!editing) p->drawRoundedRect(caption, 6, 6);
        }
        qvariant_cast<QIcon>(index.data(Qt::DecorationRole)).paint(p, icon);
        if (!editing) {
            p->setPen(Qt::white);
            p->drawText(caption, Qt::AlignCenter, view->fontMetrics().elidedText(
                index.data().toString(), Qt::ElideRight, caption.width() - 6));
        }
        p->restore();
    }
    QPersistentModelIndex editingIndex;
private:
    FileSurface *view;
};

QIcon mobiusFileIcon(const QString &name)
{
    QFile file(":/aurora/icon/filemanager/" + name + ".svg");
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto bytes = file.readAll();
    if (bytes.size() != 192*192*4) return {};
    const auto image = QImage(reinterpret_cast<const uchar *>(bytes.constData()),192,192,768,
                              QImage::Format_ARGB32_Premultiplied).copy();
    return QIcon(QPixmap::fromImage(image));
}

QString FileStore::diskPath(const QString &path) const {
    if (!path.startsWith('/') || path.contains(QChar(0)) || QDir::cleanPath(path)!=path || path.toUtf8().size()>=256) return {};
    QString current=m_diskRoot;
    for(const auto &part:path.mid(1).split('/',Qt::SkipEmptyParts)) {
        current=QDir(current).filePath(part);
        if(QFileInfo(current).isSymLink())return {};
    }
    return current;
}
QJsonObject FileStore::diskEntry(const QString &path) const {
    const auto native=diskPath(path);if(native.isEmpty())return {};
    const QFileInfo info(native);if(!info.exists())return {};
    const auto id="disk-"+QString::fromLatin1(path.toUtf8().toHex());
    QJsonObject e{{"id",id},{"name",path=="/"?"System disk":info.fileName()},{"path",path},
        {"type",info.isDir()?"folder":"file"},{"size",double(info.size())},
        {"modified",info.lastModified().toString(Qt::ISODate)}};
    m_entries[id]=e;return e;
}
bool FileStore::saveDisk(const QString &path,const QByteArray &bytes) {
    const auto native=diskPath(path);if(native.isEmpty() || bytes.size()>1024*1024)return false;
#ifdef __XOS__
    const auto result=xos_editor::save(native,bytes);
    if(!result.saved)std::printf("[mobius-files] save failed: %s\n",qPrintable(result.message));
    return result.saved;
#else
    QSaveFile f(native);return f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size()&&f.commit();
#endif
}

QString FileStore::createText(const QString &parent, const QString &name, const QString &text) {
    if(!isDirectory(parent) || name.trimmed().isEmpty() || name.contains('/') || name.contains('\\') || name=="." || name=="..") return {};
    const auto path=(parent=="/"?QString():parent)+'/'+name;if(!idAt(path).isEmpty())return {};
    if(diskBacked()){if(!saveDisk(path,text.toUtf8()))return {};const auto id=idAt(path);++m_revision;emit changed();return id;}
    seed(path,false,text);const auto id=idAt(path);++m_revision;emit changed();return id;
}

FileStore::FileStore(QObject *parent,const QString &diskRoot) : QObject(parent),m_diskRoot(diskRoot)
{
#ifdef __XOS__
    if(m_diskRoot.isEmpty())m_diskRoot="/";
#endif
    if(diskBacked()) {
        m_diskRoot=QDir(m_diskRoot).absolutePath();
        const bool newUser=!isDirectory(home());
        for(const QString &path:{usersRoot(),home(),desktopPath(),home()+"/Applications",home()+"/Documents",home()+"/Videos",home()+"/Pictures",home()+"/Downloads"})
            if(!QDir(diskPath(path)).exists() && !QDir().mkdir(diskPath(path)))std::printf("[mobius-files] mkdir failed %s\n",qPrintable(path));
        if(newUser)createText(desktopPath(),"Welcome.txt","Welcome to Mobius! This file is on the XOS work disk.\n");
        auto *timer=new QTimer(this);timer->setInterval(2000);
        connect(timer,&QTimer::timeout,this,[this]{
            bool dirty=false;
            for(const auto &path:m_watched.keys()) {
                const auto before=m_watched.value(path);entries(path);
                dirty|=before!=m_watched.value(path);
            }
            if(dirty){++m_revision;emit changed();}
        });timer->start();
        std::printf("[mobius-files] provider=xos.work-disk root=/\n");
        return;
    }
    seed(home(), true);
    for (const QString &name : {"Desktop", "Applications", "Documents", "Videos", "Pictures", "Downloads"})
        seed(home() + '/' + name, true);
    seed(desktopPath()+"/Projects",true);
    seed(desktopPath()+"/Welcome.txt",false,"Welcome to Mobius!\nDrag files between Desktop and File.\n");
    seed(home()+"/Documents/Read me.txt",false,"A file with spaces in its name.\n");
    seed(home()+"/Documents/README",false,"This file has no suffix.\n");
    seed(home()+"/Documents/archive.notes.txt",false,"Multiple dots are preserved.\n");
    seed(home()+"/Documents/.profile",false,"Mock user profile\n");
    seed(home()+"/Downloads/Unknown.data",false,"Choose an application to open this file.\n");
}

void FileStore::seed(const QString &path, bool folder, const QString &text)
{
    const QString id = QStringLiteral("mock-%1").arg(++m_next);
    m_entries[id] = QJsonObject{{"id",id},{"name",QFileInfo(path).fileName()},{"path",path},
        {"type",folder?"folder":"file"},{"size",text.toUtf8().size()},
        {"modified","2026-11-10T00:00:00Z"}};
    if (!folder) m_text[id] = text;
}
QJsonObject FileStore::entry(const QString &id) const {
    if(diskBacked()) {
        if(!id.startsWith("disk-"))return {};
        const auto path=QString::fromUtf8(QByteArray::fromHex(id.mid(5).toLatin1()));
        const auto e=diskEntry(path);return e.value("id")==id?e:QJsonObject{};
    }
    return m_entries.value(id).toObject();
}
QString FileStore::idAt(const QString &path) const {
    if(diskBacked())return diskEntry(path).value("id").toString();
    for (const auto &v : m_entries) if(v.toObject().value("path").toString()==path) return v.toObject().value("id").toString();
    return {};
}
bool FileStore::isDirectory(const QString &path) const { return entry(idAt(path)).value("type")=="folder"; }
QJsonArray FileStore::entries(const QString &directory) const {
    QJsonArray result;
    if(diskBacked()) {
        const auto native=diskPath(directory);if(native.isEmpty())return result;
        for(const auto &info:QDir(native).entryInfoList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden,QDir::DirsFirst|QDir::Name)) {
            const auto path=(directory=="/"?QString():directory)+'/'+info.fileName();
            if(path==home()+"/Applications")continue;
            if(info.fileName().startsWith("XOS")&&info.fileName().endsWith(".TMP"))continue;
            const auto e=diskEntry(path);if(!e.isEmpty())result.append(e);
        }
        m_watched[directory]=QJsonDocument(result).toJson(QJsonDocument::Compact);
        return result;
    }
    for (const auto &v : m_entries) {
        const auto path=v.toObject().value("path").toString();
        if(parentPath(path)==directory && path!=home()+"/Applications")result.append(v);
    }
    return result;
}
QString FileStore::content(const QString &id) const {
    if(diskBacked()) {const auto e=entry(id);if(e.isEmpty()||e.value("type")=="folder")return {};
        QFile f(diskPath(e.value("path").toString()));if(!f.open(QIODevice::ReadOnly)||f.size()>1024*1024)return {};
        return QString::fromUtf8(f.readAll());}
    return m_text.value(id);
}
bool FileStore::writeText(const QString &id, const QString &text) {
    auto e=entry(id); if(e.isEmpty() || e.value("type")=="folder") return false;
    if(diskBacked()){if(!saveDisk(e.value("path").toString(),text.toUtf8()))return false;++m_revision;emit changed();return true;}
    m_text[id]=text; e["size"]=text.toUtf8().size();m_entries[id]=e;++m_revision;emit changed();return true;
}
bool FileStore::createFolder(const QString &parent, const QString &name) {
    if(!isDirectory(parent) || name.trimmed().isEmpty() || name.contains('/') || name.contains('\\') || name=="." || name=="..") return false;
    const auto path=(parent=="/"?QString():parent)+'/'+name;if(!idAt(path).isEmpty())return false;
    if(diskBacked()){if(!QDir().mkdir(diskPath(path)))return false;++m_revision;emit changed();return true;}
    seed(path,true);++m_revision;emit changed();return true;
}
bool FileStore::renameEntry(const QString &id, const QString &name) {
    const auto source = entry(id);
    const QString oldPath = source.value("path").toString();
    if (source.isEmpty() || oldPath.isEmpty() || oldPath == "/" || oldPath == usersRoot() || oldPath == home() ||
        parentPath(oldPath) == home() || name.trimmed().isEmpty() || name == "." || name == ".." ||
        name.contains('/') || name.contains('\\') || name.contains(QChar(0)))
        return false;

    QString parent = parentPath(oldPath);
    if (parent.isEmpty()) parent = "/";
    const QString target = (parent == "/" ? QString() : parent) + '/' + name;
    if (target == oldPath) return true;
    if (!idAt(target).isEmpty()) return false;

    if (diskBacked()) {
        const QString oldNative = diskPath(oldPath);
        const QString newNative = diskPath(target);
        if (!rename_disk_entry(oldNative, newNative)) return false;
#ifdef __XOS__
        xos::file::client client{};
        if (!client.init() || client.sync() != 0) return false;
#endif
        ++m_revision;
        emit changed();
        return true;
    }

    auto updated = m_entries;
    for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
        auto item = it.value().toObject();
        const QString itemPath = item.value("path").toString();
        if (!within(itemPath, oldPath)) continue;
        item["path"] = target + itemPath.mid(oldPath.size());
        if (itemPath == oldPath) item["name"] = name;
        updated[it.key()] = item;
    }
    m_entries = updated;
    ++m_revision;
    emit changed();
    return true;
}

bool FileStore::removeEntry(const QString &id) {
    const auto source = entry(id);
    const QString path = source.value("path").toString();
    if (source.isEmpty() || path.isEmpty() || path == "/" || path == usersRoot() || path == home() ||
        parentPath(path) == home())
        return false;

    if (diskBacked()) {
        std::function<bool(const QString &, int)> erase = [&](const QString &current, int depth) {
            if (depth > 32) return false;
            const auto item = diskEntry(current);
            if (item.isEmpty()) return false;
            const QString native = diskPath(current);
            if (native.isEmpty()) return false;
            if (item.value("type") == "folder") {
                const auto children = entries(current);
                for (const auto &child : children) {
                    const QString childPath = child.toObject().value("path").toString();
                    if (childPath.isEmpty() || !erase(childPath, depth + 1)) return false;
                }
                return QDir().rmdir(native);
            }
            return QFile::remove(native);
        };
        if (!erase(path, 0)) return false;
#ifdef __XOS__
        xos::file::client client{};
        if (!client.init() || client.sync() != 0) return false;
#endif
        ++m_revision;
        emit changed();
        return true;
    }

    QStringList removed;
    for (const QString &entryId : m_entries.keys()) {
        const QString itemPath = m_entries.value(entryId).toObject().value("path").toString();
        if (within(itemPath, path)) removed.append(entryId);
    }
    if (removed.isEmpty()) return false;
    for (const auto &entryId : removed) {
        m_entries.remove(entryId);
        m_text.remove(entryId);
    }
    ++m_revision;
    emit changed();
    return true;
}
QJsonObject FileStore::settings() const {
    QJsonArray locations;
    locations.append(QJsonObject{{"name","Home"},{"icon","recommend"},{"path",home()}});
    for(const QString &name : {"Desktop","Documents","Pictures","Videos","Downloads"})
        locations.append(QJsonObject{{"name",name},{"icon",name=="Pictures"?"image":name=="Videos"?"video":name=="Desktop"?"desktop":name=="Downloads"?"download":"document"},{"path",home()+'/'+name}});
    if(diskBacked())locations.append(QJsonObject{{"name","System disk"},{"icon","disk"},{"path","/"},{"storage",true}});
    return {{"locations",locations},{"initialPath",home()},{"showExtensions",true}};
}
QByteArray FileStore::offer(const QStringList &ids) const {
    QJsonArray items;
    for(const QString &id:ids){const auto e=entry(id); if(!e.isEmpty()) items.append(QJsonObject{{"id",id},{"path",e.value("path")},{"size",e.value("size")},{"modified",e.value("modified")}});}
    return QJsonDocument(QJsonObject{{"version",1},{"provider",diskBacked()?"xos.work-disk":"mobius.mock-user"},
        {"revision",QString::number(m_revision)},{"items",items}}).toJson(QJsonDocument::Compact);
}
bool FileStore::decodeOffer(const QByteArray &bytes, QStringList *ids, QString *error) const {
    auto fail=[error]{if(error)*error="Invalid or stale file offer";return false;};
    if(!ids || bytes.size()>65536)return fail();
    const auto o=QJsonDocument::fromJson(bytes).object();
    if(o.value("version").toInt()!=1 || o.value("provider")!=(diskBacked()?"xos.work-disk":"mobius.mock-user") ||
       (!diskBacked() && o.value("revision").toString()!=QString::number(m_revision)))return fail();
    const auto items=o.value("items").toArray();if(items.isEmpty() || items.size()>128)return fail();
    QStringList result;
    for(const auto &v:items){const auto item=v.toObject();const auto id=item.value("id").toString();
        if(entry(id).isEmpty() || entry(id).value("path")!=item.value("path") || result.contains(id) ||
           (diskBacked() && (entry(id).value("size")!=item.value("size") || entry(id).value("modified")!=item.value("modified"))))return fail();result.append(id);}
    *ids=result;return true;
}
bool FileStore::transfer(const QStringList &ids, const QString &destination, bool copy, QString *error) {
    if(diskBacked())return diskTransfer(ids,destination,copy,error);
    auto fail=[error](QString message){if(error)*error=message;return false;};
    if(ids.isEmpty() || !isDirectory(destination))return fail("Destination is not a folder");
    QStringList roots, targets;
    for(const auto &id:ids){const auto e=entry(id);const QString path=e.value("path").toString();
        if(e.isEmpty() || path==home() || parentPath(path)==home())return fail("User folders cannot be moved or copied");
        if(within(destination,path))return fail("Cannot place a folder inside itself");
        for(const auto &root:roots)if(within(path,root)||within(root,path))return fail("Nested selections are not supported");
        const auto target=destination+'/'+e.value("name").toString();
        if(!idAt(target).isEmpty() || targets.contains(target))return fail("An item with that name already exists");
        roots.append(path);targets.append(target);
    }
    auto updated=m_entries; auto texts=m_text;
    for(int i=0;i<roots.size();++i)for(auto it=m_entries.begin();it!=m_entries.end();++it){
        auto e=it.value().toObject();const auto path=e.value("path").toString();if(!within(path,roots[i]))continue;
        QString id=it.key();if(copy)id=QStringLiteral("mock-%1").arg(++m_next);
        e["id"]=id;e["path"]=targets[i]+path.mid(roots[i].size());updated[id]=e;
        if(copy && m_text.contains(it.key()))texts[id]=m_text.value(it.key());
    }
    m_entries=updated;m_text=texts;++m_revision;emit changed();
    std::printf("[mobius-files] %s items=%d destination=%s\n",copy?"copy":"move",int(ids.size()),qPrintable(destination));return true;
}

bool FileStore::diskTransfer(const QStringList &ids,const QString &destination,bool copy,QString *error) {
    auto fail=[error](const QString &why){if(error)*error=why;std::printf("[mobius-files] transfer failed: %s\n",qPrintable(why));return false;};
    if(ids.isEmpty()||ids.size()>128||!isDirectory(destination))return fail("Invalid destination/selection");
    QStringList roots,targets;
    for(const auto &id:ids) {
        const auto e=entry(id);const auto path=e.value("path").toString();
        if(e.isEmpty()||path=="/"||path==usersRoot()||path==home()||parentPath(path)==home())return fail("Reserved folder");
        if(within(destination,path))return fail("Cannot transfer into itself");
        for(const auto &root:roots)if(within(path,root)||within(root,path))return fail("Nested selection");
        const auto target=(destination=="/"?QString():destination)+'/'+e.value("name").toString();
        if(diskPath(target).isEmpty()||!idAt(target).isEmpty()||targets.contains(target))return fail("Destination exists or invalid path");
        roots.append(path);targets.append(target);
    }
    QStringList created,moved;
    auto rollback=[&]{
        for(int n=moved.size()-1;n>=0;--n)rename_disk_entry(diskPath(targets[n]),diskPath(roots[n]));
        for(int n=created.size()-1;n>=0;--n) {
            const auto path=diskPath(created[n]);if(QFileInfo(path).isDir())QDir().rmdir(path);else QFile::remove(path);
        }
    };
    // Bound recursive copies; stream bytes rather than loading a whole tree.
    quint64 bytes=0;int count=0;
    std::function<bool(QString,QString,int)> duplicate=[&](QString source,QString target,int depth) {
        if(depth>32||++count>4096||diskPath(target).isEmpty())return false;
        if(isDirectory(source)) {
            if(!QDir().mkdir(diskPath(target)))return false;created.append(target);
            for(const auto &v:entries(source)){const auto e=v.toObject();if(!duplicate(e.value("path").toString(),target+'/'+e.value("name").toString(),depth+1))return false;}
            return true;
        }
        QFile input(diskPath(source)),output(diskPath(target));
        if(!input.open(QIODevice::ReadOnly)||!output.open(QIODevice::WriteOnly|QIODevice::NewOnly))return false;
        created.append(target);
        while(!input.atEnd()) {
            const auto chunk=input.read(32768);bytes+=chunk.size();
            if(chunk.isEmpty()||bytes>64*1024*1024||output.write(chunk)!=chunk.size())return false;
        }
        const bool ok=input.error()==QFileDevice::NoError&&output.flush();output.close();
        return ok&&output.error()==QFileDevice::NoError;
    };
    for(int n=0;n<roots.size();++n) {
        if(copy) {if(!duplicate(roots[n],targets[n],0)){rollback();return fail("Copy failed; rolled back created entries");}}
        else {if(!rename_disk_entry(diskPath(roots[n]),diskPath(targets[n]))){rollback();return fail("Move failed; rollback attempted");}moved.append(roots[n]);}
    }
#ifdef __XOS__
    xos::file::client client{};if(!client.init()||client.sync()!=0)return fail("Sync failed; inspect disk before retry");
#endif
    ++m_revision;emit changed();
    std::printf("[mobius-files] %s items=%d destination=%s\n",copy?"copy":"move",int(ids.size()),qPrintable(destination));return true;
}

FileSurface::FileSurface(FileStore *store, FileDragBroker *broker, QWidget *parent)
    : QListWidget(parent),m_store(store) {
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setDragEnabled(false);setAcceptDrops(false);
    m_selectionBand=new QRubberBand(QRubberBand::Rectangle,viewport());
    m_selectionBand->setAttribute(Qt::WA_TransparentForMouseEvents);
    if(broker)broker->registerSurface(this);
    connect(this,&QListWidget::itemDoubleClicked,this,[this](QListWidgetItem *item){if(activated)activated(item->data(FileIdRole).toString());});
}
QStringList FileSurface::selectedIds() const {QStringList ids;for(auto *i:selectedItems())ids.append(i->data(FileIdRole).toString());return ids;}
void FileSurface::selectRectangle(const QPoint &point) {
    const QRect area=QRect(m_selectionStart,point).normalized();
    m_selectionBand->setGeometry(area);
    for(int row=0;row<count();++row) {
        auto *entry=item(row);
        entry->setSelected(m_selectionBase.contains(entry->data(FileIdRole).toString()) ||
                           area.intersects(visualItemRect(entry)));
    }
}
void FileSurface::mousePressEvent(QMouseEvent *event) {
    m_pressedSelection.clear();
    if(event->button()==Qt::LeftButton) {
        auto *entry=itemAt(event->position().toPoint());
        if(!entry) {
            if (desktop) finishRename();
            m_selectionBase=(event->modifiers()&(Qt::ControlModifier|Qt::ShiftModifier))?selectedIds():QStringList{};
            if(m_selectionBase.isEmpty())clearSelection();
            m_selectionStart=event->position().toPoint();m_selecting=true;
            m_selectionBand->setGeometry(QRect(m_selectionStart,QSize()));
            m_selectionBand->show();event->accept();return;
        }
        if(entry->isSelected() && selectedItems().size()>1 && event->modifiers()==Qt::NoModifier) {
            m_pressedSelection=entry->data(FileIdRole).toString();
            setCurrentItem(entry,QItemSelectionModel::NoUpdate);event->accept();return;
        }
    }
    QListWidget::mousePressEvent(event);
}
void FileSurface::mouseMoveEvent(QMouseEvent *event) {
    if(m_selecting){selectRectangle(event->position().toPoint());event->accept();return;}
    if(!m_pressedSelection.isEmpty()){event->accept();return;}
    QListWidget::mouseMoveEvent(event);
}
void FileSurface::mouseReleaseEvent(QMouseEvent *event) {
    if(event->button()==Qt::LeftButton && m_selecting) {
        selectRectangle(event->position().toPoint());m_selecting=false;
        m_selectionBand->hide();event->accept();return;
    }
    if(!m_pressedSelection.isEmpty()) {
        auto *entry=itemAt(event->position().toPoint());
        if(entry && entry->data(FileIdRole).toString()==m_pressedSelection) {
            clearSelection();entry->setSelected(true);
        }
        m_pressedSelection.clear();event->accept();return;
    }
    QListWidget::mouseReleaseEvent(event);
}
bool FileSurface::acceptOffer(const QByteArray &bytes,const QPoint &global,bool copy) {
    QStringList ids;if(!m_store->decodeOffer(bytes,&ids))return false;
    QString target=directory;auto *item=itemAt(viewport()->mapFromGlobal(global));
    if(item && item->data(FileDirectoryRole).toBool())target=item->data(FilePathRole).toString();
    return m_store->transfer(ids,target,copy);
}
void FileSurface::rememberPositions(){if(!desktop)return;for(int row=0;row<count();++row)m_positions[item(row)->data(FileIdRole).toString()]=visualItemRect(item(row)).topLeft();}
void FileSurface::restorePositions(){if(!desktop)return;for(int row=0;row<count();++row){const auto id=item(row)->data(FileIdRole).toString();if(m_positions.contains(id))setPositionForIndex(m_positions[id],model()->index(row,0));}}
void FileSurface::placeSelection(const QPoint &global) {
    auto point=viewport()->mapFromGlobal(global);int offset=0;
    for(auto *item:selectedItems()){
        QPoint position(qBound(0,point.x()+offset,qMax(0,viewport()->width()-gridSize().width())),
                        qBound(0,point.y(),qMax(0,viewport()->height()-gridSize().height())));
        setPositionForIndex(position,model()->index(row(item),0));offset+=gridSize().width();}
    rememberPositions();
}
void FileSurface::refreshDesktop() {
    const auto selected=selectedIds();
    rememberPositions();clear();
    for(const auto &v:m_store->entries(directory)){const auto e=v.toObject();const bool folder=e.value("type")=="folder";
        auto *i=new QListWidgetItem(mobiusFileIcon(folder?"folder":"file"),e.value("name").toString(),this);
        i->setData(FileIdRole,e.value("id").toString());i->setData(FilePathRole,e.value("path").toString());i->setData(FileDirectoryRole,folder);
        i->setSelected(selected.contains(e.value("id").toString()));}
    doItemsLayout();restorePositions();
}
void FileSurface::setDesktopIconSize(int iconSize) {
    if (!desktop) return;
    if (!m_desktopDelegate) {
        m_desktopDelegate = new DesktopItemDelegate(this);
        setItemDelegate(m_desktopDelegate);
    }
    iconSize = qBound(24, iconSize, 128);
    setIconSize(QSize(iconSize, iconSize));
    setGridSize(QSize(iconSize + 48, iconSize + 48));
    doItemsLayout();
    viewport()->update();
}
void FileSurface::beginRename(const QString &id) {
    if (id.isEmpty() || !m_store || m_store->entry(id).isEmpty()) return;
    finishRename();
    QListWidgetItem *entryItem = nullptr;
    for (int row = 0; row < count(); ++row)
        if (item(row)->data(FileIdRole).toString() == id) { entryItem = item(row); break; }
    if (!entryItem) return;
    const QRect itemRect = visualItemRect(entryItem);
    QRect editRect = itemRect;
    if (!desktop) editRect = QRect(itemRect.left() + 5, itemRect.bottom() - 34, itemRect.width() - 10, 32);
    else if (m_desktopDelegate) editRect = m_desktopDelegate->captionRect(itemRect);
    QLineEdit *edit = desktop ? new DesktopRenameEditor(viewport()) : new QLineEdit(viewport());
    m_renameEditor = edit;
    m_renameId = id;
    edit->setText(m_store->entry(id).value("name").toString());
    edit->selectAll();
    edit->setStyleSheet("QLineEdit{background:#FFFFFF;color:#303030;border:2px solid #168BFF;border-radius:8px;padding:2px 7px;}");
    if (desktop && m_desktopDelegate) {
        m_desktopDelegate->editingIndex = indexFromItem(entryItem);
        edit->setFont(font());
        edit->setAlignment(Qt::AlignCenter);
        edit->setStyleSheet("QLineEdit{background:white;color:#303030;border:1px solid #168BFF;border-radius:6px;padding:0;}");
        viewport()->update(itemRect);
    }
    // The viewport already clips its children. Intersecting here would shift
    // the text center for a partially visible icon.
    edit->setGeometry(editRect);
    edit->raise();
    edit->show();
    // Closing the native context popup clears Qt's active window on XOS.
    // Restore the host before giving the inline editor keyboard focus.
    if (desktop) window()->activateWindow();
    edit->setFocus(Qt::OtherFocusReason);
    connect(edit, &QLineEdit::editingFinished, this, [this, edit] {
        if (m_renameEditor == edit) finishRename();
    });
}
void FileSurface::finishRename() {
    auto *edit = m_renameEditor.data();
    if (!edit) return;
    m_renameEditor = nullptr;
    const QString id = m_renameId;
    m_renameId.clear();
    const QString name = edit->text().trimmed();
    if (m_desktopDelegate) m_desktopDelegate->editingIndex = QPersistentModelIndex();
    edit->hide();
    edit->deleteLater();
    viewport()->update();
    if (!name.isEmpty() && name != m_store->entry(id).value("name").toString() && !m_store->renameEntry(id, name)) {
        QTimer::singleShot(0, this, [this] {
            QMessageBox::warning(this, "Rename failed", "The name is invalid or already in use.");
        });
    }
}
void FileSurface::contextMenuEvent(QContextMenuEvent *e) {
    auto *entry = itemAt(e->pos());
    if (!entry) {
        clearSelection();
        setCurrentItem(nullptr, QItemSelectionModel::NoUpdate);
    } else if (!entry->isSelected()) {
        clearSelection();
        entry->setSelected(true);
        setCurrentItem(entry, QItemSelectionModel::NoUpdate);
    } else {
        setCurrentItem(entry, QItemSelectionModel::NoUpdate);
    }
    if (context)
        context(entry ? entry->data(FileIdRole).toString() : QString(), selectedIds(), e->globalPos());
    e->accept();
}

FileDragBroker::FileDragBroker(FileStore *store,QObject *parent):QObject(parent),m_store(store){qApp->installEventFilter(this);}
void FileDragBroker::registerSurface(FileSurface *s){m_surfaces.append(s);}
void FileDragBroker::registerReceiver(QWidget *widget,std::function<bool(QStringList)> receive){m_receivers.append({widget,std::move(receive)});}
bool FileDragBroker::receiveOffer(const QByteArray &offer,const QPoint &global,bool copy) {
    auto *hit=QApplication::widgetAt(global);
    if(!hit)return false;
    for(auto surface:m_surfaces)if(surface && (surface==hit || surface->isAncestorOf(hit)))
        return surface->acceptOffer(offer,global,copy);
    for(const auto &receiver:m_receivers)if(receiver.widget && (receiver.widget==hit || receiver.widget->isAncestorOf(hit))) {
        QStringList ids;
        return m_store->decodeOffer(offer,&ids) && receiver.receive(ids);
    }
    return false;
}
void FileDragBroker::cancel(){
    const auto source=m_source;const bool dragged=m_dragging;
#ifdef __XOS__
    if(m_nativeDrag&&source)xos_file_drag_cancel(source->window()->windowHandle());
#endif
    m_nativeDrag=false;
    m_source=nullptr;m_dragging=false;m_offer.clear();
    if(m_dragBadge){m_dragBadge->hide();m_dragBadge->deleteLater();m_dragBadge=nullptr;}
    if(dragged) {
        QApplication::restoreOverrideCursor();
        // The view received the initial press. Release outside its rows before
        // mutating its model, otherwise it retains a stale pressed index.
        if(source){const QPoint local(-20,-20);QMouseEvent release(QEvent::MouseButtonRelease,local,
            source->viewport()->mapToGlobal(local),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
            QApplication::sendEvent(source->viewport(),&release);}
    }
}
bool FileDragBroker::eventFilter(QObject *object,QEvent *event){
    if(object==qApp&&event->type()==QEvent::User+176) {
        const auto bytes=qApp->property("xosFileDropOffer").toByteArray();
        const auto point=qApp->property("xosFileDropPosition").toPoint();
        const bool accepted=receiveOffer(bytes,point,qApp->property("xosFileDropCopy").toBool());
        qApp->setProperty("xosFileDropAccepted",accepted);return true;
    }
    if(event->type()==QEvent::ApplicationDeactivate || (event->type()==QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key()==Qt::Key_Escape)){cancel();return false;}
    if(event->type()==QEvent::MouseButtonPress){auto *mouse=static_cast<QMouseEvent*>(event);if(mouse->button()!=Qt::LeftButton)return false;
        cancel();for(auto s:m_surfaces)if(s && object==s->viewport() && s->itemAt(mouse->position().toPoint())){
            m_source=s;m_press=mouse->globalPosition().toPoint();break;}return false;}
    if(!m_source)return false;
    if(event->type()==QEvent::MouseMove){auto *mouse=static_cast<QMouseEvent*>(event);if(!(mouse->buttons()&Qt::LeftButton)){cancel();return false;}
        if(!m_dragging && (mouse->globalPosition().toPoint()-m_press).manhattanLength()>=QApplication::startDragDistance()){
            const auto ids=m_source->selectedIds();
            if(ids.isEmpty()){cancel();return true;}
            // A drop on the same desktop repositions icons. Still advertise
            // the file references so other windows can receive the drag.
            m_offer=m_store->offer(ids);
#ifdef __XOS__
            const auto begin=xos_file_drag_begin(m_source->window()->windowHandle(),
                                                  m_offer.constData(),unsigned(m_offer.size()));
            m_nativeDrag=begin==0;
            std::printf("[mobius-files] drag-ipc begin=%lld\n",begin);
            if(!m_nativeDrag && !m_source->desktop){cancel();return true;}
#endif
            m_dragging=true;
            QApplication::setOverrideCursor(Qt::ClosedHandCursor);
            auto *badge=new QLabel("Move files (Ctrl: copy)",m_source->window());m_dragBadge=badge;
            badge->setAttribute(Qt::WA_TransparentForMouseEvents);badge->setStyleSheet("background:#eeeeee;color:#222;padding:5px;border:1px solid #777;");badge->adjustSize();badge->show();}
        if(m_dragBadge){m_dragBadge->move(m_dragBadge->parentWidget()->mapFromGlobal(mouse->globalPosition().toPoint()+QPoint(12,12)));m_dragBadge->raise();}
        return m_dragging;
    }
    if(event->type()==QEvent::MouseButtonRelease && m_dragging){auto *mouse=static_cast<QMouseEvent*>(event);if(mouse->button()!=Qt::LeftButton)return false;
        auto *hit=QApplication::widgetAt(mouse->globalPosition().toPoint());
        const auto source=m_source;const auto offer=m_offer;
        // QWidget hit testing cannot see another process's window. Check the
        // compositor's physical drop route before treating it as desktop space.
#ifdef __XOS__
        if(m_nativeDrag) {
            const auto routed=xos_file_drag_status(source->window()->windowHandle());
            if(routed!=0) {m_nativeDrag=false;cancel();return true;}
        }
#endif
        if (source && source->desktop && hit && (source==hit || source->isAncestorOf(hit)) &&
            !source->itemAt(source->viewport()->mapFromGlobal(mouse->globalPosition().toPoint()))) {
            source->placeSelection(mouse->globalPosition().toPoint());
            cancel(); return true;
        }
        cancel();
        const QPoint point=mouse->globalPosition().toPoint();
        receiveOffer(offer,point,mouse->modifiers()&Qt::ControlModifier);
        cancel();return true;
    }
    return false;
}

FileActions::FileActions(FileStore *store,QWidget *canvas):QObject(canvas),m_store(store),m_canvas(canvas){
    qApp->installEventFilter(this);
    const QString overridePath=qEnvironmentVariable("MOBIUS_FILE_ACTIONS");
    QFile config(overridePath.isEmpty()?QStringLiteral(":/mobius/file-actions.json"):overridePath);if(config.open(QIODevice::ReadOnly))m_config=QJsonDocument::fromJson(config.readAll()).object();
    m_contextMenu = new ContextMenu(canvas, canvas);
    connect(m_contextMenu, &ContextMenu::actionTriggered, this, [this](const QString &action){ dispatchContextAction(action); });
    connect(m_store, &FileStore::changed, this, [this] {
        if (!m_clipboardIds.isEmpty()) {
            QStringList valid;
            for (const auto &id : m_clipboardIds)
                if (!m_store->entry(id).isEmpty()) valid.append(id);
            if (valid.size() != m_clipboardIds.size())
                setFileClipboard(valid);
            else
                updateClipboardOffer();
        }
        const bool available = hasFileClipboard();
        if (m_contextMenu) m_contextMenu->setPasteEnabled(available);
        emit clipboardStateChanged(available);
    });
    if (QApplication::clipboard()) {
        connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
            if (m_settingClipboard) return;
            const QMimeData *mime = QApplication::clipboard()->mimeData();
            QStringList ids;
            if (mime && mime->hasFormat(QString::fromLatin1(mobiusFileMime)) &&
                m_store->decodeOffer(mime->data(QString::fromLatin1(mobiusFileMime)), &ids)) {
                m_clipboardIds = ids;
                m_clipboardText.clear();
            } else {
                m_clipboardIds.clear();
                m_clipboardText = mime && mime->hasText() ? mime->text() : QString();
            }
            const bool available = hasFileClipboard();
            if (m_contextMenu) m_contextMenu->setPasteEnabled(available);
            emit clipboardStateChanged(available);
        });
    }
}
void FileActions::registerApplication(const QString &id,const QString &name,std::function<void(QString)> open){m_apps[id]={name,std::move(open)};}
void FileActions::panel(const QString &title,const QList<QPair<QString,std::function<void()>>> &actions,const QPoint &global){
    if(m_popup)delete m_popup.data();auto *popup=new QWidget(m_canvas);m_popup=popup;
    popup->setWindowFlags(Qt::Popup|Qt::FramelessWindowHint);
    popup->setObjectName("MobiusContextMenu");popup->setStyleSheet("QWidget#MobiusContextMenu{background:#eeeeee;border:1px solid #888;border-radius:8px;} QPushButton{padding:7px;color:#222;background:#fafafa;border:0;} QLabel{color:#222;}");
    auto *layout=new QVBoxLayout(popup);auto *label=new QLabel(title,popup);label->setWordWrap(true);layout->addWidget(label);
    for(const auto &a:actions){auto *button=new QPushButton(a.first,popup);layout->addWidget(button);connect(button,&QPushButton::clicked,popup,[this,fn=a.second]{if(m_popup)m_popup->hide();fn();});}
    auto *cancel=new QPushButton("Cancel",popup);layout->addWidget(cancel);connect(cancel,&QPushButton::clicked,popup,&QWidget::hide);
    std::printf("[mobius-files] menu=%s\n",qPrintable(title));
    popup->resize(260,popup->sizeHint().height());auto pos=m_canvas->mapFromGlobal(global);
    pos.setX(qBound(0,pos.x(),qMax(0,m_canvas->width()-popup->width())));
    pos.setY(qBound(0,pos.y(),qMax(0,m_canvas->height()-popup->height())));
    const QPoint globalPosition=m_canvas->mapToGlobal(pos);
    popup->move(globalPosition);popup->show();popup->raise();
}
void FileActions::chooser(const QString &id){
    if (m_contextMenu) m_contextMenu->setObjectName(QStringLiteral("ContextMenu"));
    QList<QPair<QString,std::function<void()>>> choices;
    for(auto it=m_apps.begin();it!=m_apps.end();++it)choices.append({it.value().name,[this,id,app=it.key()]{if(m_apps.contains(app))m_apps[app].open(id);}});
    panel("Choose an application to open "+m_store->entry(id).value("name").toString(),choices,m_canvas->mapToGlobal(m_canvas->rect().center()-QPoint(130,80)));
}
void FileActions::open(const QString &id){const auto e=m_store->entry(id);if(e.isEmpty())return;
    std::printf("[mobius-files] open path=%s\n",qPrintable(e.value("path").toString()));
    if(e.value("type")=="folder"){emit directoryOpened(e.value("path").toString());return;}
    const auto ext=QFileInfo(e.value("name").toString()).suffix().toLower();
    const auto app=m_config.value("associations").toObject().value(ext).toString();
    if(m_apps.contains(app))m_apps[app].open(id);else chooser(id);
}
bool FileActions::hasFileClipboard() const {
    if (m_clipboardIds.isEmpty()) return false;
    for (const auto &id : m_clipboardIds)
        if (m_store->entry(id).isEmpty()) return false;
    return true;
}
void FileActions::updateClipboardOffer() {
    if (!QApplication::clipboard()) return;
    m_settingClipboard = true;
    if (m_clipboardIds.isEmpty()) {
        const QMimeData *mime = QApplication::clipboard()->mimeData();
        if (mime && mime->hasFormat(QString::fromLatin1(mobiusFileMime)))
            QApplication::clipboard()->clear();
    } else {
        auto *mime = new QMimeData;
        mime->setData(QString::fromLatin1(mobiusFileMime), m_store->offer(m_clipboardIds));
        QApplication::clipboard()->setMimeData(mime);
    }
    m_settingClipboard = false;
}
void FileActions::setFileClipboard(const QStringList &ids) {
    m_clipboardIds.clear();
    for (const auto &id : ids)
        if (!id.isEmpty() && !m_clipboardIds.contains(id) && !m_store->entry(id).isEmpty())
            m_clipboardIds.append(id);
    m_clipboardText.clear();
    updateClipboardOffer();
    const bool available = hasFileClipboard();
    if (m_contextMenu) m_contextMenu->setPasteEnabled(available);
    emit clipboardStateChanged(available);
}
void FileActions::setTextClipboard(const QString &text) {
    m_clipboardIds.clear();
    m_clipboardText = text;
    if (QApplication::clipboard()) {
        m_settingClipboard = true;
        QApplication::clipboard()->setText(text);
        m_settingClipboard = false;
    }
    if (m_contextMenu) m_contextMenu->setPasteEnabled(false);
    emit clipboardStateChanged(false);
}
void FileActions::dispatchContextAction(const QString &action) {
    const QString id=m_contextId;
    std::printf("[mobius-context] action=%s\n",qPrintable(action));
    if(action.startsWith("view-")&&m_viewHandler){m_viewHandler(action);return;}
    if(action=="file-open"){open(id);return;}
    if(action=="file-open-as"||action=="file-select-app"){chooser(id);return;}
    if(action=="create-folder") { const auto d=m_contextDirectory.isEmpty()?m_store->desktopPath():m_contextDirectory; for(int n=1;n<1000;++n)if(m_store->createFolder(d,QStringLiteral("New Folder %1").arg(n)))return; QMessageBox::warning(m_canvas,"Create folder","Unable to create a folder here.");return; }
    if(action=="create-text") { const auto d=m_contextDirectory.isEmpty()?m_store->desktopPath():m_contextDirectory; for(int n=1;n<1000;++n)if(!m_store->createText(d,QStringLiteral("New Text %1.txt").arg(n),{}).isEmpty())return; QMessageBox::warning(m_canvas,"Create text document","Unable to create a text document here.");return; }
    if(action=="file-copy"){setFileClipboard(m_contextSelection);return;}
    if(action=="file-share"){QMessageBox::information(m_canvas,"Share","No application is available to share this item.");return;}
    if(action=="file-paste"){
        if(!hasFileClipboard())return;
        QString target=m_contextDirectory;
        const auto selected=m_store->entry(id);
        if(selected.value("type")=="folder")target=selected.value("path").toString();
        QString error;
        if(!m_store->transfer(m_clipboardIds,target,true,&error))
            QMessageBox::warning(m_canvas,"Paste failed",error.isEmpty()?"Unable to paste these items here.":error);
        return;
    }
    if(action=="file-quick-look"){QMessageBox::information(m_canvas,"Quick look","No application is available for Quick look.");return;}
    if(action=="file-copy-address"){
        const auto e=m_store->entry(id);
        if(!e.isEmpty())setTextClipboard(QStringLiteral("\"")+e.value("path").toString()+QStringLiteral("\""));
        return;
    }
    if(action=="file-rename"){
        const auto e=m_store->entry(id);if(e.isEmpty())return;
        for (auto *surface : m_canvas->findChildren<FileSurface *>()) {
            if (surface->directory == m_contextDirectory && surface->isVisible()) {
                surface->beginRename(id);
                return;
            }
        }
        if (!m_store->renameEntry(id, e.value("name").toString()))
            QMessageBox::warning(m_canvas,"Rename failed","The name is invalid or already in use.");
        return;
    }
    if(action=="file-delete"){
        const auto e=m_store->entry(id);if(e.isEmpty())return;
        const QString name=e.value("name").toString();
        if(QMessageBox::question(m_canvas,"Delete",QString("Are you sure you want to delete \"%1\"?").arg(name),
                                 QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        if(!m_store->removeEntry(id))QMessageBox::warning(m_canvas,"Delete failed","Unable to delete this item.");
        return;
    }
    if(action=="file-config"){QMessageBox::information(m_canvas,"Folder configuration","No application is available for folder configuration.");return;}
    if(action=="setting"){emit applicationRequested(QStringLiteral("setting"));return;}
    if(action=="open-terminal"){QMessageBox::information(m_canvas,"Terminal","No Terminal application was found.");return;}
    std::printf("[mobius-context] scope=%s id=%s action=%s\n",qPrintable(m_contextScope),qPrintable(id),qPrintable(action));
}
void FileActions::menu(const QString &scope,const QString &id,const QString &directory,const QPoint &global,
                       const QStringList &selection,MenuActionHandler viewHandler){
    m_contextScope=scope;m_contextId=id;m_contextDirectory=directory;m_viewHandler=std::move(viewHandler);
    m_contextSelection.clear();
    for(const auto &selectedId:selection)if(!m_store->entry(selectedId).isEmpty()&&!m_contextSelection.contains(selectedId))m_contextSelection.append(selectedId);
    if(!id.isEmpty()&&!m_contextSelection.contains(id))m_contextSelection={id};
    if(m_contextMenu){if(m_popup)delete m_popup.data();m_contextMenu->setObjectName(QStringLiteral("MobiusContextMenu"));
        ContextMenu::Kind kind=ContextMenu::Kind::Directory;
        if(id.isEmpty()&&scope=="desktop")kind=ContextMenu::Kind::Desktop;
        else if(!id.isEmpty())kind=m_store->entry(id).value("type")=="folder"?ContextMenu::Kind::Folder:ContextMenu::Kind::File;
        m_contextMenu->openAt(global,kind,hasFileClipboard());m_contextMenu->raise();return;}
    auto type=scope;if(!id.isEmpty())type=m_store->entry(id).value("type")=="folder"?"folder":"file";
    auto menus=m_config.value("menus").toObject();auto spec=menus.value(type).toArray();
    if(type=="file"){const auto ext=QFileInfo(m_store->entry(id).value("name").toString()).suffix().toLower();if(menus.contains("file:"+ext))spec=menus.value("file:"+ext).toArray();}
    QList<QPair<QString,std::function<void()>>> actions;
    for(const auto &v:spec){const auto a=v.toObject();const auto command=a.value("action").toString();const auto label=a.value("label").toString();
        if(m_commands.contains(type+":"+command))actions.append({label,m_commands.value(type+":"+command)});
        else if(command=="open" && !id.isEmpty())actions.append({label,[this,id]{open(id);}});
        else if(command=="open-with" && !id.isEmpty())actions.append({label,[this,id]{chooser(id);}});
        else if(command=="new-folder" && m_store->isDirectory(directory))actions.append({label,[this,directory]{for(int n=1;n<1000;++n)if(m_store->createFolder(directory,QStringLiteral("New Folder %1").arg(n)))break;}});
        else if(command=="properties" && !id.isEmpty())actions.append({label,[this,id]{const auto e=m_store->entry(id);panel(e.value("path").toString()+"\n"+QString::number(e.value("size").toInt())+" bytes",{},m_canvas->mapToGlobal(QPoint(200,150)));}});
    }
    panel(type,actions,global);
}

bool FileActions::eventFilter(QObject *object, QEvent *event) {
    if(m_popup && m_popup->isVisible()) {
        auto *w=qobject_cast<QWidget *>(object);
        if((event->type()==QEvent::MouseButtonPress && w && w!=m_popup && !m_popup->isAncestorOf(w)) ||
           (event->type()==QEvent::KeyPress && static_cast<QKeyEvent *>(event)->key()==Qt::Key_Escape)) m_popup->hide();
    }
    if(event->type()==QEvent::ContextMenu) {
        auto *w=qobject_cast<QWidget *>(object);
        while(w) {
            const auto context=w->property("mobiusContext").toString();
            if(!context.isEmpty()) {menu(context,{}, {},static_cast<QContextMenuEvent *>(event)->globalPos());return true;}
            w=w->parentWidget();
        }
    }
    return false;
}

void FileActions::registerMenuAction(const QString &scope,const QString &action,std::function<void()> handler) {
    m_commands[scope+":"+action]=std::move(handler);
}
