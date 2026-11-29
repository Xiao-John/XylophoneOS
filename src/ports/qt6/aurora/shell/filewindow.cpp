#include "filewindow.h"
#include "fileworkspace.h"
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsOpacityEffect>
#include <QScrollBar>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QResizeEvent>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QItemSelectionModel>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>
#include <cstdio>

namespace {
enum Roles { IdRole = Qt::UserRole, PathRole, DirectoryRole, SizeRole, TimeRole };

QString sizeText(qint64 bytes)
{
    if (bytes >= 1024*1024) return QString::number(bytes / (1024.0*1024.0), 'f', 1) + " MB";
    if (bytes >= 1024) return QString::number(bytes / 1024.0, 'f', 1) + " KB";
    return QString::number(bytes) + " B";
}

/** Explicit sidebar geometry avoids platform-style padding and minimum row heights. */
class Sidebar final : public QListWidget
{
public:
    explicit Sidebar(QWidget *parent) : QListWidget(parent), animation(this)
    {
        animation.setDuration(260);
        animation.setEasingCurve(QEasingCurve::OutCubic);
        connect(&animation, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            highlight = v.toRectF(); viewport()->update();
        });
        connect(this, &QListWidget::currentItemChanged, this, [this] { moveHighlight(true); });
        connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { moveHighlight(false); });
    }
    void setScale(qreal value)
    {
        if (qFuzzyCompare(scale,value) && layoutWidth==viewport()->width()) return;
        scale = value; layoutWidth=viewport()->width();
        for (int row=0; row<count(); ++row)
            item(row)->setSizeHint(QSize(1,qRound((item(row)->data(PathRole).isValid() ? 40 : 28)*scale)));
        doItemsLayout();
        moveHighlight(false);
    }
    QRectF highlight;
    qreal scale = 1;
private:
    void moveHighlight(bool animate)
    {
        animation.stop();
        if (!currentItem() || !(currentItem()->flags() & Qt::ItemIsEnabled)) {
            highlight = {}; viewport()->update(); return;
        }
        const QRectF target = QRectF(visualItemRect(currentItem())).adjusted(0,1*scale,0,-1*scale);
        if (!animate || !isVisible() || !highlight.isValid()) {
            highlight = target; viewport()->update(); return;
        }
        animation.setStartValue(highlight);
        animation.setEndValue(target);
        animation.start();
    }
    QVariantAnimation animation;
    int layoutWidth = -1;
};

/** Paint a shared moving highlight behind row content, including between destinations. */
class SidebarDelegate final : public QStyledItemDelegate
{
public:
    explicit SidebarDelegate(Sidebar *sidebar) : QStyledItemDelegate(sidebar), sidebar(sidebar) {}
    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        p->save();
        p->setClipRect(option.rect);
        p->setRenderHint(QPainter::Antialiasing);
        const qreal s=sidebar->scale;
        p->setPen(Qt::NoPen); p->setBrush(QColor("#EAE8E8"));
        p->drawRoundedRect(sidebar->highlight,8*s,8*s);
        const bool location=index.data(PathRole).isValid();
        const bool enabled=index.flags() & Qt::ItemIsEnabled;
        QFont f=option.font; f.setPixelSize(qMax(1,qRound(16*s))); p->setFont(f);
        p->setPen(enabled || !location ? QColor("#606060") : QColor("#D0D0D0"));
        const QRectF r=option.rect;
        if(location) {
            const auto icon=qvariant_cast<QIcon>(index.data(Qt::DecorationRole));
            icon.paint(p,QRectF(r.left()+10*s,r.center().y()-10*s,20*s,20*s).toRect(),Qt::AlignCenter,
                       enabled ? QIcon::Normal : QIcon::Disabled);
        }
        const qreal left=(location?40:8)*s;
        p->drawText(r.adjusted(left,0,-6*s,0),Qt::AlignLeft|Qt::AlignVCenter,
                    QFontMetrics(f).elidedText(index.data().toString(),Qt::ElideRight,qMax(1,int(r.width()-left-6*s))));
        p->restore();
    }
private:
    Sidebar *sidebar;
};

/** Paint the selection behind the caption, below the icon, as in the reference. */
class FileDelegate final : public QStyledItemDelegate
{
public:
    explicit FileDelegate(QListWidget *view) : QStyledItemDelegate(view), view(view), animation(this)
    {
        animation.setDuration(240); animation.setEasingCurve(QEasingCurve::OutCubic);
        connect(&animation,&QVariantAnimation::valueChanged,this,[this](const QVariant &v) {
            highlight=v.toRectF(); this->view->viewport()->update();
        });
        connect(view,&QListWidget::itemSelectionChanged,this,[this] { refreshSelection(true); });
    }
    void refreshSelection(bool animate)
    {
        const auto selected=view->selectedItems();
        if(selected.size()!=1) { animation.stop(); highlight={}; view->viewport()->update(); return; }
        const QRectF r=view->visualItemRect(selected.first());
        const QRectF target=listMode ? r.adjusted(4,2,-4,-2)
            : QRectF(r.left()+5*scale,r.top()+(20+iconSide+7)*scale,r.width()-10*scale,32*scale);
        if(!animate) {
            if(animation.state()==QAbstractAnimation::Running && animation.endValue().toRectF()==target) return;
            animation.stop(); highlight=target; view->viewport()->update(); return;
        }
        animation.stop();
        if(!highlight.isValid()) { highlight=target; view->viewport()->update(); return; }
        animation.setStartValue(highlight); animation.setEndValue(target); animation.start();
    }
    bool listMode = false;
    qreal scale = 1;
    int iconSide = 84;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    { return listMode ? QSize(option.rect.width(),qRound(50*scale))
                      : QSize(qRound((iconSide+81)*scale),qRound((iconSide+71)*scale)); }
    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRectF r = option.rect;
        const qreal side = (listMode ? 32 : iconSide) * scale;
        const QRectF iconRect(listMode ? r.left()+12*scale : r.center().x()-side/2,
                              r.top()+(listMode ? 8 : 20)*scale, side, side);
        QRectF caption = listMode ? r.adjusted(58*scale, 0, -220*scale, 0)
                                 : QRectF(r.left()+5*scale, r.top()+(20+iconSide+7)*scale,
                                          r.width()-10*scale, 32*scale);
        const bool multiple=view->selectedItems().size()>1;
        if (multiple ? bool(option.state & QStyle::State_Selected) : highlight.isValid()) {
            p->save(); p->setClipRect(option.rect);
            p->setPen(Qt::NoPen);
            p->setBrush(QColor("#C7C7C7"));
            p->drawRoundedRect(multiple ? (listMode?r.adjusted(4,2,-4,-2):caption) : highlight, 8*scale, 8*scale);
            p->restore();
        }
        qvariant_cast<QIcon>(index.data(Qt::DecorationRole)).paint(p, iconRect.toRect());
        p->setPen(QColor("#585858"));
        QFont f = option.font; f.setPixelSize(qMax(1,qRound(16*scale))); p->setFont(f);
        const QString text = QFontMetrics(f).elidedText(index.data().toString(), Qt::ElideRight, qMax(1,int(caption.width()-8*scale)));
        p->drawText(caption, (listMode ? Qt::AlignLeft : Qt::AlignHCenter) | Qt::AlignVCenter, text);
        if (listMode) {
            f.setPixelSize(qMax(1,qRound(12*scale))); p->setFont(f);
            p->drawText(QRectF(r.right()-210*scale,r.top(),80*scale,r.height()), Qt::AlignVCenter|Qt::AlignRight,
                        index.data(DirectoryRole).toBool() ? "Folder" : sizeText(index.data(SizeRole).toLongLong()));
            p->drawText(QRectF(r.right()-120*scale,r.top(),110*scale,r.height()), Qt::AlignVCenter|Qt::AlignRight,
                        index.data(TimeRole).toString().left(10));
        }
        p->restore();
    }
private:
    QListWidget *view;
    QVariantAnimation animation;
    QRectF highlight;
};
}

/** Child popup with a painted capsule outline and reversible nonlinear geometry animation. */
class FileOptions final : public QWidget
{
public:
    FileOptions(QWidget *parent, std::function<void(QString)> sort, std::function<void(bool)> view,
                bool showExtensions, std::function<void(bool)> extensions)
        : QWidget(parent), animation(this)
    {
        setObjectName("FileOptions");
        setAttribute(Qt::WA_NoSystemBackground);
        auto *layout = new QVBoxLayout(this);
        layout->setSizeConstraint(QLayout::SetNoConstraint);
        layout->setContentsMargins(14,12,14,12);
        layout->setSpacing(4);
        layout->setAlignment(Qt::AlignTop);
        auto heading = [this,layout](const QString &text) {
            auto *label = new QLabel(text,this);
            label->setObjectName("OptionsHeading_"+text);
            label->setAlignment(Qt::AlignLeft|Qt::AlignVCenter);
            label->setStyleSheet("color:#888; font-weight:bold; background:transparent;");
            layout->addWidget(label);
        };
        heading("Sort by");
        for (const QString &key : {QString("time"),QString("name"),QString("size")}) {
            auto *button = new QPushButton(key.left(1).toUpper()+key.mid(1),this);
            button->setObjectName("Sort_"+key); button->setCheckable(true);
            button->setChecked(key == "name"); sortButtons.append(button);
            layout->addWidget(button);
            connect(button,&QPushButton::clicked,this,[this,button,key,sort] {
                for(auto *b:sortButtons) b->setChecked(b==button);
                sort(key);
            });
        }
        heading("View");
        for (const QString &key : {QString("Icons"),QString("List")}) {
            auto *button = new QPushButton(key,this);
            button->setObjectName("View_"+key); button->setCheckable(true);
            button->setChecked(key=="Icons"); viewButtons.append(button);
            layout->addWidget(button);
            connect(button,&QPushButton::clicked,this,[this,button,key,view] {
                for(auto *b:viewButtons) b->setChecked(b==button);
                view(key=="List");
            });
        }
        auto *extensionToggle=new QCheckBox("Show file extensions",this);
        extensionToggle->setObjectName("ShowFileExtensions");
        extensionToggle->setChecked(showExtensions);
        extensionToggle->setStyleSheet("QCheckBox{color:#555;background:transparent;spacing:8px;}");
        layout->addWidget(extensionToggle);
        connect(extensionToggle,&QCheckBox::toggled,this,[extensions](bool checked) { extensions(checked); });
        setStyleSheet("QPushButton{border:0;border-radius:7px;padding:7px;text-align:left;color:#555;background:transparent;}"
                      "QPushButton:hover{background:#E6E6E6;} QPushButton:checked{background:#D8D8D8;font-weight:bold;}");
        connect(&animation,&QVariantAnimation::valueChanged,this,[this](const QVariant &v){progress=v.toReal();apply();});
        connect(&animation,&QVariantAnimation::finished,this,[this]{if(!expanded) hide();});
        hide();
    }
    void setTarget(const QRect &rect) {
        // Anchor content at the top rather than distributing spare height among headings.
        const qreal s=rect.width()/210.0;
        QFont f=font(); f.setPixelSize(qMax(1,qRound(14*s))); setFont(f);
        layout()->setContentsMargins(qRound(12*s),qRound(8*s),qRound(12*s),qRound(10*s));
        layout()->setSpacing(qRound(3*s));
        for(auto *label:findChildren<QLabel*>()) label->setFixedHeight(qRound(24*s));
        for(auto *button:findChildren<QPushButton*>()) button->setFixedHeight(qRound(30*s));
        findChild<QCheckBox*>()->setFixedHeight(qRound(32*s));
        target=rect; target.setHeight(layout()->sizeHint().height()); apply();
    }
    void toggle() { transition(!expanded); }
    void dismiss() { if(isVisible()) transition(false); }
    void reset() { animation.stop(); expanded=false; progress=0; hide(); }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor("#D0D0D0"),1)); p.setBrush(QColor("#FAFAFA"));
        p.drawRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5),14,14);
    }
private:
    void transition(bool open) {
        expanded=open; animation.stop();
        show(); raise();
        animation.setStartValue(progress); animation.setEndValue(open?1.0:0.0);
        animation.setDuration(open?260:190); animation.setEasingCurve(QEasingCurve::OutCubic); animation.start();
    }
    void apply() {
        if(!target.isValid()) return;
        const qreal factor=.85+.15*progress;
        const int w=qRound(target.width()*factor), h=qRound(target.height()*progress);
        setGeometry(target.right()-w+1,target.top(),w,qMax(1,h));
    }
    QVariantAnimation animation;
    QList<QPushButton*> sortButtons,viewButtons;
    QRect target;
    qreal progress=0;
    bool expanded=false;
};

FileWindow::FileWindow(FileStore *store, FileDragBroker *broker, FileActions *actions, QWidget *parent) : WindowEdge(parent), m_store(store), m_searchAnimation(this)
{
    setObjectName("FileWindow"); setWindowName("File");
    setChrome(68,QColor("#DEDEDE"),false,36);
    const QJsonObject settings = store->settings();
    m_showExtensions=settings.value("showExtensions").toBool(true);
    m_brand=new QLabel(this);
    m_brand->setText("File"); m_brand->setStyleSheet("color:#585858;background:transparent;");
    auto *brandIcon=new QLabel(this); brandIcon->setObjectName("FileBrandIcon");
    brandIcon->setPixmap(asset("folder").pixmap(32,32)); brandIcon->setAttribute(Qt::WA_TransparentForMouseEvents);
    brandIcon->setScaledContents(true);
    brandIcon->setAlignment(Qt::AlignCenter);
    m_brand->setAttribute(Qt::WA_TransparentForMouseEvents);
    const auto button=[this](const QString &text,const QString &name) {
        auto *b=new QToolButton(this); b->setText(text); b->setObjectName(name);
        b->setCursor(Qt::PointingHandCursor);
        b->setStyleSheet("QToolButton{background:#F7F7F7;border:0;border-radius:8px;color:#777;}"
                         "QToolButton:hover{background:white;}QToolButton:disabled{color:#C5C5C5;background:#E8E8E8;}");
        return b;
    };
    m_searchButton=button(QString::fromUtf8("⌕"),"FileSearchButton");
    auto *newWindow=button("+", "FileNewWindow");
    newWindow->setAccessibleName("New File window");
    connect(newWindow,&QToolButton::clicked,this,&FileWindow::newWindowRequested);
    m_back=button(QString::fromUtf8("‹"),"FileBack");
    m_forward=button(QString::fromUtf8("›"),"FileForward");
    m_optionsButton=button(QString::fromUtf8("≡"),"FileOptionsButton");
    m_searchButton->setIcon(asset("search")); m_searchButton->setText({});
    m_back->setIcon(asset("back")); m_back->setText({});
    m_forward->setIcon(asset("forward")); m_forward->setText({});
    m_optionsButton->setIcon(asset("options")); m_optionsButton->setText({});
    m_back->setAccessibleName("Back"); m_forward->setAccessibleName("Forward");
    m_optionsButton->setAccessibleName("Options"); m_searchButton->setAccessibleName("Search");
    m_address=new QLineEdit(this); m_address->setObjectName("FileAddress"); m_address->setAlignment(Qt::AlignCenter);
    m_search=new QLineEdit(this); m_search->setObjectName("FileSearch"); m_search->setPlaceholderText("Search this folder"); m_search->hide();
    for(auto *edit:{m_address,m_search}) edit->setStyleSheet("QLineEdit{border:0;border-radius:8px;background:#F7F7F7;color:#666;padding:5px;}");
    m_sidebar=new Sidebar(this);
    m_sidebar->setItemDelegate(new SidebarDelegate(static_cast<Sidebar*>(m_sidebar))); m_sidebar->setObjectName("FileSidebar");
    m_sidebar->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_sidebar->setFrameShape(QFrame::NoFrame);
    m_sidebar->setStyleSheet("QListWidget{background:#F7F7F7;border-radius:14px;padding:6px;color:#5D5D5D;outline:0;}");
    auto addHeading=[this](const QString &text){auto *i=new QListWidgetItem(text,m_sidebar);i->setFlags(Qt::NoItemFlags);i->setForeground(QColor("#666"));};
    for(bool storage:{false,true}) {
        bool heading=false;
        for(const auto &v:settings.value("locations").toArray()) {
            const auto loc=v.toObject();
            if(loc.value("storage").toBool()!=storage)continue;
            if(!heading){addHeading(storage?"Storage":"Quick Access");heading=true;}
            auto *i=new QListWidgetItem(asset(loc.value("icon").toString()),loc.value("name").toString(),m_sidebar);
            i->setData(PathRole,loc.value("path").toString());
        }
    }
    m_files=new FileSurface(store,broker,this); m_files->setObjectName("FileEntries");
    m_files->setFrameShape(QFrame::NoFrame); m_files->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_files->setMovement(QListView::Static); m_files->setResizeMode(QListView::Adjust);
    m_files->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_files->setStyleSheet("QListWidget{background:transparent;border:0;outline:0;} QScrollBar:vertical{width:7px;background:transparent;}"
                          "QScrollBar::handle:vertical{background:#BBB;border-radius:3px;min-height:25px;}");
    m_files->setItemDelegate(new FileDelegate(m_files));
    m_empty=new QLabel("This folder is empty",this);m_empty->setAlignment(Qt::AlignCenter);m_empty->setStyleSheet("color:#888;background:transparent;");
    m_empty->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_options=new FileOptions(this,[this](QString sort){m_sort=sort;rebuild();},[this](bool list){setListView(list);},
        m_showExtensions,[this](bool show){m_showExtensions=show;rebuild();});
    connect(m_optionsButton,&QToolButton::clicked,m_options,&FileOptions::toggle);
    connect(m_sidebar,&QListWidget::itemClicked,this,[this](QListWidgetItem *i){navigate(i->data(PathRole).toString());});
    connect(m_back,&QToolButton::clicked,this,[this]{if(m_historyIndex>0) navigate(m_history[--m_historyIndex],false);});
    connect(m_forward,&QToolButton::clicked,this,[this]{if(m_historyIndex+1<m_history.size()) navigate(m_history[++m_historyIndex],false);});
    connect(m_address,&QLineEdit::returnPressed,this,[this]{navigate(m_address->text());});
    auto *searchOpacity=new QGraphicsOpacityEffect(m_search);
    searchOpacity->setOpacity(0); m_search->setGraphicsEffect(searchOpacity);
    connect(&m_searchAnimation,&QVariantAnimation::valueChanged,this,[this,searchOpacity](const QVariant &v) {
        m_searchProgress=v.toReal(); searchOpacity->setOpacity(m_searchProgress); updateLayout();
    });
    connect(&m_searchAnimation,&QVariantAnimation::finished,this,[this] {
        if(!m_searchExpanded) { m_search->hide(); m_search->clear(); }
        else m_search->setFocus(Qt::OtherFocusReason);
    });
    connect(m_searchButton,&QToolButton::clicked,this,&FileWindow::toggleSearch);
    connect(m_search,&QLineEdit::textChanged,this,[this]{rebuild();});
    connect(m_files,&QListWidget::itemDoubleClicked,this,[this](QListWidgetItem *i){
        if(i->data(DirectoryRole).toBool()) navigate(i->data(PathRole).toString());
        else emit fileActivated(i->data(IdRole).toString(),i->data(PathRole).toString());
    });
    auto *surface = static_cast<FileSurface *>(m_files);
    surface->context = [this,actions](const QString &id,const QStringList &selection,const QPoint &global) {
        actions->menu("directory",id,m_path,global,selection,[this](const QString &action) {
            if(action=="view-list")setListView(true);
            else if(action=="view-small"){setListView(false);setIconSizePreset("small");}
            else if(action=="view-medium"){setListView(false);setIconSizePreset("medium");}
            else if(action=="view-large"){setListView(false);setIconSizePreset("large");}
        });
    };
    connect(store,&FileStore::changed,this,[this] {
        if (!m_store->isDirectory(m_path)) m_path=m_store->home();
        static_cast<FileSurface *>(m_files)->directory=m_path;
        updateNavigation(); rebuild();
    });
    qApp->installEventFilter(this);
    resize(qRound(900*desktopScale()),qRound(620*desktopScale()));
    navigate(settings.value("initialPath").toString(store->home()));
    updateLayout(); hide();
}

QIcon FileWindow::asset(const QString &name) const { return mobiusFileIcon(name); }

void FileWindow::setListView(bool enabled)
{
    if(m_listMode==enabled)return;
    m_listMode=enabled;
    updateLayout();
}

void FileWindow::setIconSizePreset(const QString &preset)
{
    const int next=preset=="small"?56:preset=="large"?112:84;
    if(m_iconSize==next)return;
    m_iconSize=next;
    updateLayout();
}

void FileWindow::navigate(const QString &raw, bool record)
{
    const QString path=QDir::cleanPath(raw.trimmed());
    if(!m_store->isDirectory(path)) {m_address->setText(m_path);m_address->setToolTip("Unknown virtual directory");return;}
    m_address->setToolTip({});
    if(record && path!=m_path) {
        m_history=m_history.mid(0,m_historyIndex+1);m_history.append(path);m_historyIndex=m_history.size()-1;
    }
    std::printf("[mobius-file] directory=%s\n",qPrintable(path));
    m_path=path; static_cast<FileSurface *>(m_files)->directory=path; m_search->clear(); updateNavigation(); rebuild();
}

void FileWindow::updateNavigation()
{
    m_address->setText(m_path);
    m_back->setEnabled(m_historyIndex>0);m_forward->setEnabled(m_historyIndex+1<m_history.size());
    for(int i=0;i<m_sidebar->count();++i) {
        auto *item=m_sidebar->item(i);
        if(item->data(PathRole).toString()==m_path)m_sidebar->setCurrentItem(item);
    }
}

void FileWindow::rebuild()
{
    const auto selected=static_cast<FileSurface *>(m_files)->selectedIds();
    const QString current=m_files->currentItem()?m_files->currentItem()->data(IdRole).toString():QString();
    m_files->clear();
    QList<QJsonObject> entries;
    for(const auto &v:m_store->entries(m_path)) {
        const auto e=v.toObject();
        if(e.value("name").toString().contains(m_search->text(),Qt::CaseInsensitive))entries.append(e);
    }
    std::stable_sort(entries.begin(),entries.end(),[this](const QJsonObject &a,const QJsonObject &b){
        if(m_sort=="size" && a.value("size").toDouble()!=b.value("size").toDouble())return a.value("size").toDouble()>b.value("size").toDouble();
        if(m_sort=="time" && a.value("modified")!=b.value("modified"))return a.value("modified").toString()>b.value("modified").toString();
        return QString::compare(a.value("name").toString(),b.value("name").toString(),Qt::CaseInsensitive)<0;
    });
    for(const auto &e:entries) {
        const QString id=e.value("id").toString(); const bool folder=e.value("type").toString()=="folder";
        QIcon icon=asset(folder?"folder":"file");
        if(m_thumbnails.contains(id))icon=QIcon(m_thumbnails.value(id));
        const QString fullName=e.value("name").toString();
        const QString displayName=!folder && !m_showExtensions && !QFileInfo(fullName).suffix().isEmpty()
            ? QFileInfo(fullName).completeBaseName() : fullName;
        auto *item=new QListWidgetItem(icon,displayName,m_files);
        item->setData(IdRole,id);item->setData(DirectoryRole,folder);item->setData(PathRole,e.value("path").toString());
        item->setData(SizeRole,e.value("size").toVariant());item->setData(TimeRole,e.value("modified").toString());
        item->setToolTip(e.value("name").toString()+"\n"+e.value("modified").toString());
        if(id==current)m_files->setCurrentItem(item,QItemSelectionModel::NoUpdate);
        item->setSelected(selected.contains(id));
        if(!folder && !m_requested.contains(id) && !e.value("thumbnailSource").toString().isEmpty()) {
            m_requested.append(id);
            const QString source=e.value("thumbnailSource").toString();
            QTimer::singleShot(0,this,[this,id,source]{emit thumbnailRequested(id,source);});
        }
    }
    m_empty->setVisible(entries.isEmpty());
}

void FileWindow::supplyThumbnail(const QString &entryId, const QPixmap &thumbnail)
{
    if (m_store->entry(entryId).isEmpty()) return;
    if(thumbnail.isNull())m_thumbnails.remove(entryId);else m_thumbnails.insert(entryId,thumbnail);
    rebuild();
}

void FileWindow::updateLayout()
{
    if(!m_files)return;
    const qreal s=desktopScale();
    setMinimumSize(qRound(730*s),qRound(400*s));
    if(auto *plus=findChild<QToolButton *>("FileNewWindow"))plus->setGeometry(qRound(125*s),qRound(16*s),qRound(32*s),qRound(36*s));
    const int sidebar=qRound(qMin(250*s,width()*.26));
    QFont f=font();f.setPixelSize(qMax(1,qRound(16*s)));
    for(QWidget *w:QList<QWidget*>{m_brand,m_sidebar,m_address,m_search})w->setFont(f);
    m_brand->setGeometry(qRound(62*s),qRound(18*s),qRound(56*s),qRound(32*s));
    // Scale the pixmap with its label; a fixed 32px pixmap was clipped when
    // desktop scaling reduced the label to 25px on the 800x600 guest display.
    const int brandSide=qMax(1,qRound(28*s));
    findChild<QLabel*>("FileBrandIcon")->setGeometry(qRound(22*s),
        (qRound(68*s)-brandSide)/2,brandSide,brandSide);
    int x=qMax(qRound(166*s),sidebar-qRound(18*s));const int button=qRound(36*s),gap=qRound(8*s);
    for(auto *b:{m_searchButton,m_back,m_forward}) {b->setGeometry(x,qRound(16*s),button,button);x+=button+gap;QFont bf=f;bf.setPixelSize(qRound(28*s));b->setFont(bf);}
    const int right=width()-qRound(300*s);
    for(auto *b:{m_searchButton,m_back,m_forward,m_optionsButton})b->setIconSize(QSize(qRound(21*s),qRound(21*s)));
    m_optionsButton->setGeometry(right-button,qRound(16*s),button,button);m_optionsButton->setFont(f);
    m_address->setGeometry(x,qRound(16*s),qMax(30,right-button-gap-x),button);
    m_sidebar->setGeometry(qRound(12*s),qRound(64*s),sidebar-qRound(12*s),height()-qRound(76*s));
    m_sidebar->setIconSize(QSize(qRound(20*s),qRound(20*s)));
    static_cast<Sidebar*>(m_sidebar)->setScale(s);
    // Keep the rounded field live while its extent, opacity and content spacing ease together.
    const qreal searchWidth=qMax(30,width()-sidebar-qRound(48*s));
    const qreal factor=.92+.08*m_searchProgress;
    m_search->setGeometry(qRound(sidebar+24*s+searchWidth*(1-factor)/2),
                          qRound((68-6*(1-m_searchProgress))*s),qRound(searchWidth*factor),
                          qMax(1,qRound(32*s*(.65+.35*m_searchProgress))));
    const int top=qRound((72+40*m_searchProgress)*s);
    m_files->setGeometry(sidebar+qRound(24*s),top,qMax(1,width()-sidebar-qRound(36*s)),qMax(1,height()-top-qRound(12*s)));
    auto *delegate=static_cast<FileDelegate*>(m_files->itemDelegate());delegate->scale=s;delegate->listMode=m_listMode;
    m_files->setViewMode(m_listMode?QListView::ListMode:QListView::IconMode);
    m_files->setFlow(m_listMode?QListView::TopToBottom:QListView::LeftToRight);
    m_files->setWrapping(!m_listMode);
    m_files->setGridSize(m_listMode?QSize(m_files->viewport()->width(),qRound(50*s)):
                         QSize(qRound((m_iconSize+81)*s),qRound((m_iconSize+71)*s)));
    m_files->setIconSize(QSize(qRound(m_iconSize*s),qRound(m_iconSize*s)));
    delegate->iconSide=m_iconSize;
    m_empty->setGeometry(m_files->geometry());
    m_options->setTarget(QRect(qMax(8,m_optionsButton->geometry().right()-qRound(210*s)),qRound(58*s),qRound(210*s),qRound(300*s)));
    m_files->doItemsLayout();
    delegate->refreshSelection(false);
    m_files->viewport()->update();
}

void FileWindow::toggleSearch()
{
    m_searchExpanded=!m_searchExpanded;
    m_searchAnimation.stop();
    m_search->show();
    m_search->setEnabled(m_searchExpanded);
    m_searchAnimation.setStartValue(m_searchProgress);
    m_searchAnimation.setEndValue(m_searchExpanded?1.0:0.0);
    m_searchAnimation.setDuration(m_searchExpanded?280:210);
    m_searchAnimation.setEasingCurve(QEasingCurve::OutCubic);
    m_searchAnimation.start();
}

void FileWindow::resizeEvent(QResizeEvent *event) { WindowEdge::resizeEvent(event);updateLayout(); }
void FileWindow::hideEvent(QHideEvent *event) { if(m_options)m_options->reset();WindowEdge::hideEvent(event); }
bool FileWindow::eventFilter(QObject *watched,QEvent *event)
{
    if(event->type()==QEvent::MouseButtonPress) {
        auto *widget=qobject_cast<QWidget*>(watched);
        if(widget && (widget==this || isAncestorOf(widget))) {
            raise(); emit stackingRequested();
            auto *mouse=static_cast<QMouseEvent*>(event);
            // Blank file space and the exposed window surface clear only file selection.
            if(mouse->button()==Qt::LeftButton && m_files
                && widget==this && !(mouse->modifiers()&(Qt::ControlModifier|Qt::ShiftModifier))) {
                m_files->clearSelection();
                m_files->setCurrentItem(nullptr);
            }
        }
    }
    if(m_options && m_options->isVisible()) {
        if(event->type()==QEvent::MouseButtonPress) {
            auto *widget=qobject_cast<QWidget*>(watched);
            if(widget && widget!=m_optionsButton && widget!=m_options && !m_options->isAncestorOf(widget))m_options->dismiss();
        } else if(event->type()==QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key()==Qt::Key_Escape)m_options->dismiss();
    }
    return WindowEdge::eventFilter(watched,event);
}
