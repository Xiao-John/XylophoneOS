// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <QToolTip>
#include <QPointer>
#include <QShowEvent>
#include <QComboBox>
#include <QWheelEvent>
#ifndef __XOS__
#include <QFileDialog>
#endif
#include <QImageReader>
#include <QListView>
#include <QTimer>
#if defined(MOBIUS_SETTING_MULTIMEDIA) && !defined(__XOS__)
#include <QMediaPlayer>
#include <QVideoSink>
#include <QVideoFrame>
#endif
#include <QPainterPath>
#include <QTimeZone>
#include "settingwindow.h"
#include "preferences_codec.h"
#include <cstdio>
#include "shellsidebar.h"
#include <QIcon>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#ifdef __XOS__
#include "../../editor/safe_file.hpp"
#else
#include <QSaveFile>
#endif
#include <QScrollArea>
#include <QStandardPaths>
#include <QSysInfo>
#include <QVBoxLayout>

namespace {
QIcon settingIcon(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const QByteArray bytes = file.readAll();
    constexpr int side = 192;
    if (bytes.size() == side * side * 4) {
        const auto image = QImage(reinterpret_cast<const uchar *>(bytes.constData()), side, side,
                                  side * 4, QImage::Format_ARGB32_Premultiplied).copy();
        return QIcon(QPixmap::fromImage(image));
    }
#ifndef __XOS__
    return QIcon(path);
#else
    return {};
#endif
}
struct Section { QString id, title, detail; };
struct Category { QString icon, title; QList<Section> sections; };
// Stable IDs are independent of translated labels and sidebar order.
const QList<Category> categories = {
    {"personal", "Personalization", {
#ifdef XOS_SESSION_APPEARANCE
        {"appearance", "Appearance", "Choose a color scheme for the desktop, Notes and Qt Demo."},
#else
        {"appearance", "Appearance", "Desktop preview"},
#endif
        {"wallpaper", "Wallpaper", ""}, {"desktop", "Desktop", ""}, {"dock", "Dock", ""}, {"status", "Status bar", ""}}},
    {"display", "Display & windows", {
        {"display", "Display", ""}, {"windows", "Window behavior", "Interactium manages placement, snapping, title bar actions and window rules."},
        {"performance", "Performance", "Frame time, input latency and rendering presets require compositor data."}}},
    {"input", "Input devices", {
        {"mouse", "Mouse", "Pointer speed, cursor style, double-click timing and scroll direction require an input service."},
        {"keyboard", "Keyboard", "Key repeat, shortcuts and keyboard layouts require the active input profile."},
        {"touchpad", "Touchpad & peripherals", "Device information is unavailable."}}},
    {"access", "Accessibility", {
        {"vision", "Vision", "Text size, contrast, reduced motion, focus outlines and cursor visibility require desktop support."},
        {"assist", "Input assistance", "Keyboard navigation, extended click timing and sticky keys are unavailable."},
        {"hearing", "Hearing & reading", "Visual alerts, captions and text to speech require accessibility services."}}},
    {"files", "Files & storage", {
        {"file", "File view", ""}, {"operations", "File operations", "File associations, confirmations, context menus and thumbnail limits require the file service."},
        {"disk", "Disks", "Volume capacity, free space and mount status are unavailable."},
        {"backup", "Backup & storage", "Backup history and cache usage are unavailable."}}},
    {"apps", "Apps & packages", {
        {"defaults", "Default apps", "No registered handlers are available for file types or links."},
        {"installed", "Installed apps", "Package versions, dependencies and disk usage require the package registry."},
        {"sources", "Software sources", "Repository indexes, dependency locks and verification results require XYPM."},
        {"packages", "Package updates", "No package update plan is available."}}},
    {"network", "Network", {
        {"connection", "Connection status", "Guest adapter and IP information are unavailable. Host networking is managed separately."},
        {"ip", "IP address", "DHCP, static address, prefix and gateway require the guest network service."},
        {"dns", "DNS", "Name servers and search domains are unavailable."},
        {"proxy", "Proxy", "HTTP, HTTPS and proxy exceptions require a connection profile."},
        {"trust", "Network trust", "Certificates and outbound policies are unavailable."}}},
    {"sound", "Sound", {
        {"output", "Output", "Playback devices and volume are unavailable. Alert tones are managed separately."},
        {"microphone", "Input", "Microphone devices and recording levels are unavailable."},
        {"alerts", "System alerts", "Test tones and visual alerts require a supported alert service."}}},
    {"time", "Time & language", {
        {"time", "Time", ""}, {"region", "Region", "Number formats, currency, measurements and the first day of the week require a regional profile."},
        {"languages", "Language & input", "Installed languages, input methods and keyboard layouts are unavailable."}}},
    {"notifications", "Notifications", {
        {"notifications", "Notifications", "App banners, sounds and history require a notification service."},
        {"quiet", "Do not disturb", "Schedules and exceptions are unavailable."},
        {"startup", "Startup apps", "No desktop startup list is available."}, {"session", "Session restore", "Window and document recovery require a session service."}}},
    {"privacy", "Privacy & security", {
        {"permissions", "App permissions", "Verified permissions and their sources are unavailable."},
        {"diagnostics", "Diagnostics", "Log retention, local review and redacted export require the diagnostics service."},
        {"policy", "Trust policy", "Package origins, digests and verification status are unavailable."}}},
    {"developer", "Developer", {
        {"terminal", "Terminal", "Shell, working directory, fonts and scrollback require a graphical terminal."},
        {"environment", "Environment variables", "No launcher profile is connected. Session and app overrides apply only to newly launched processes. System defaults are read-only."},
        {"sdk", "SDK", "Guest SDK, runtime and build options are unavailable."},
        {"debug", "Debugging", "Launch arguments, local logs and process status require the guest diagnostics service."}}},
    {"system", "System", {
        {"about", "About", ""}, {"resources", "Resources & hardware", "Memory, CPU, uptime and process counts require system telemetry."},
        {"power", "Power", "Battery, sleep and energy profiles are unavailable."},
        {"updates", "System updates", "No system image or compatibility information is available."},
        {"recovery", "Recovery", "Import, export and recovery points require a backup service."}}}
};
QString searchable(const Section &part)
{
    static const QHash<QString,QString> terms = {
        {"file","extensions icons list sort name size time"}, {"desktop","icon size"},
        {"dock","auto-hide maximized"}, {"time","date format clock seconds weekday time zone"},
        {"status","clock seconds weekday date"}, {"wallpaper","background picture image video special original mist ocean dusk"},
        {"about","Qt architecture version XOS Mobius"}, {"display","canvas scale platform"}
    };
    return part.title+" "+part.detail+" "+part.id+" "+terms.value(part.id);
}
// Fade only the edges with more content. Keep the scroll bar and controls interactive.
class ScrollEdges final : public QWidget {
public:
    explicit ScrollEdges(QScrollArea *area) : QWidget(area), bar(area->verticalScrollBar()) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        area->viewport()->installEventFilter(this);
        connect(bar,&QScrollBar::valueChanged,this,[this]{ update(); });
        connect(bar,&QScrollBar::rangeChanged,this,[this]{ update(); });
    }
    bool eventFilter(QObject *object,QEvent *event) override {
        if (event->type()==QEvent::Resize || event->type()==QEvent::Show) {
            setGeometry(static_cast<QWidget *>(object)->geometry());
            raise();
        }
        return false;
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        const int depth=qMax(12,fontMetrics().height()*3/2);
        auto fade=[&](int y,int dy){
            QLinearGradient g(0,y,0,y+dy);
            g.setColorAt(0,QColor("#DEDEDE")); g.setColorAt(1,QColor(222,222,222,0));
            p.fillRect(0,qMin(y,y+dy),width(),depth,g);
        };
        if (bar->value()>bar->minimum()) fade(0,depth);
        if (bar->value()<bar->maximum()) fade(height(),-depth);
    }
private:
    QScrollBar *bar;
};

} // namespace

// Only the content pane moves. The title bar, sidebar and window controls stay live.
class PageSlide final : public QWidget {
public:
    explicit PageSlide(QWidget *parent) : QWidget(parent), motion(this) {
        setObjectName("SettingPageSlide");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        motion.setDuration(250);
        motion.setEasingCurve(QEasingCurve::OutCubic);
        motion.setStartValue(0.); motion.setEndValue(1.);
        connect(&motion,&QVariantAnimation::valueChanged,this,[this]{ update(); });
        connect(&motion,&QVariantAnimation::finished,this,[this]{ hide(); before={}; after={}; });
        hide();
    }
    void start(const QPixmap &from,const QPixmap &to,bool forward) {
        before=from; after=to; direction=forward?1:-1;
        setGeometry(parentWidget()->rect()); raise(); show(); motion.start();
    }
    void cancel() { motion.stop(); hide(); }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.fillRect(rect(),QColor("#DEDEDE"));
        const qreal t=motion.currentValue().toReal();
        const int distance=direction*(width()+12);
        const int offset=qRound(-distance*t);
        p.drawPixmap(offset,0,before);
        p.drawPixmap(offset+distance,0,after);
    }
private:
    QVariantAnimation motion;
    QPixmap before, after;
    int direction=1;
};

namespace {
// Keep native keyboard navigation while drawing the same rounded surface as File.
class SettingCombo final : public QComboBox {
public:
    explicit SettingCombo(qreal scale) : s(scale) {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setFixedSize(qRound(174*s),qRound(34*s));
        auto *list=new QListView;
        setView(list);
        // Animate the real popup while opening. Qt can dismiss it internally on
        // focus loss, so a non-interactive copy finishes the exit after Hide.
        popup=list->window();
        popup->installEventFilter(this);
        motion.setObjectName("SettingPopupMotion");
        connect(&motion,&QVariantAnimation::valueChanged,this,[this](const QVariant &v){
            progress=v.toReal(); update();
            if (ghost) ghost->setWindowOpacity(progress);
            else if (popup) popup->setWindowOpacity(progress);
        });
        connect(&motion,&QVariantAnimation::finished,this,[this]{
            if (ghost) { ghost->hide(); ghost->deleteLater(); ghost=nullptr; }
        });
        list->setStyleSheet(QString("QListView{background:#F7F7F7;color:#585858;border:0;padding:4px;outline:0;}"
            "QListView::item{height:%1px;padding-left:8px;border-radius:%2px;}"
            "QListView::item:selected,QListView::item:hover{background:#168BFF;color:white;}").arg(qRound(32*s)).arg(qRound(7*s)));
    }
    ~SettingCombo() override {
        if (popup) popup->removeEventFilter(this);
        delete ghost;
    }
    void showPopup() override {
        popup=view()->window();
        motion.stop(); delete ghost; ghost=nullptr;
        popup->setWindowOpacity(0);
        QComboBox::showPopup();
        QPainterPath path;
        path.addRoundedRect(QRectF(popup->rect()),10*s,10*s);
        popup->setMask(QRegion(path.toFillPolygon().toPolygon()));
    }
    bool eventFilter(QObject *obj,QEvent *event) override {
        if (obj==popup && event->type()==QEvent::Show) {
            animate(true);
        } else if (obj==popup && event->type()==QEvent::Hide && progress>0 && isVisible() && !ghost) {
            ghost=new QLabel(this,Qt::ToolTip|Qt::FramelessWindowHint|Qt::WindowTransparentForInput|Qt::WindowDoesNotAcceptFocus);
            ghost->setObjectName("SettingPopupExit");
            ghost->setAttribute(Qt::WA_ShowWithoutActivating);
            ghost->setAttribute(Qt::WA_TransparentForMouseEvents);
            ghost->setPixmap(popup->grab());
            ghost->setGeometry(popup->geometry()); ghost->setMask(popup->mask());
            ghost->setWindowOpacity(progress); ghost->show();
            animate(false);
        }
        return QComboBox::eventFilter(obj,event);
    }
    void animate(bool opening) {
        motion.stop(); motion.setDuration(opening?190:150);
        motion.setEasingCurve(opening?QEasingCurve::OutCubic:QEasingCurve::InQuad);
        motion.setStartValue(progress); motion.setEndValue(opening?1.:0.); motion.start();
    }
    void wheelEvent(QWheelEvent *event) override { event->ignore(); }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(QColor(underMouse()?"#E2E2E2":"#EAE8E8"));
        p.setPen(hasFocus()?QPen(QColor("#168BFF"),1.3*s):QPen(Qt::NoPen));
        p.drawRoundedRect(QRectF(rect()).adjusted(1,1,-1,-1),8*s,8*s);
        p.setPen(QColor(isEnabled()?"#555555":"#999999"));
        p.drawText(rect().adjusted(qRound(12*s),0,-qRound(30*s),0),Qt::AlignVCenter|Qt::AlignLeft,currentIndex()<0?placeholderText():currentText());
        p.translate(width()-17*s,height()*.5); p.scale(s,s);
        p.setPen(QPen(QColor("#828282"),1.8,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        p.rotate(180*progress);
        p.drawPolyline(QPolygonF{{-4,-2},{0,2},{4,-2}});
    }
private:
    qreal s, progress=0;
    QVariantAnimation motion{this};
    QPointer<QWidget> popup;
    QPointer<QLabel> ghost;
};

using mobius::preferences::choices;
}

class DesktopPreview final : public QWidget {
public:
    using QWidget::QWidget;
    QPixmap image;
    QIcon folder;
    QJsonObject values;
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const qreal s = height()/152.;
        QPainterPath clip;
        clip.addRoundedRect(QRectF(rect()), 11*s, 11*s);
        p.setClipPath(clip);
        if (image.width()==1) p.fillRect(rect(),image.toImage().pixelColor(0,0));
        else {
            QSizeF crop=size(); crop.scale(image.size(),Qt::KeepAspectRatio);
            QRectF source(QPointF(),crop); source.moveCenter(QRectF(image.rect()).center());
            p.drawPixmap(QRectF(rect()),image,source);
        }
        const int size = qRound((26+8*choices["icons"].indexOf(values["icons"].toString()))*s);
#ifdef XOS_SESSION_APPEARANCE
        const bool day = values["scheme"] == "Daybreak";
        if (day) p.fillRect(rect(), QColor(222,238,255,62));
        const QRectF card(width()*.29, height()*.12, width()*.49, height()*.53);
        p.setPen(Qt::NoPen);
        p.setBrush(day ? QColor("#f6f9ff") : QColor("#131e32"));
        p.drawRoundedRect(card, 6*s, 6*s);
        p.setBrush(day ? QColor("#2756b7") : QColor("#96bfff"));
        p.drawRoundedRect(QRectF(card.x()+10*s,card.y()+11*s,card.width()*.4,6*s),3*s,3*s);
        p.setBrush(day ? QColor("#b5c6e0") : QColor("#526684"));
        for (int i=0; i<3; ++i)
            p.drawRoundedRect(QRectF(card.x()+10*s,card.y()+(27+i*11)*s,
                                     card.width()*(i==2?.48:.73),4*s),2*s,2*s);
#endif
        folder.paint(&p, QRect(qRound(15*s),qRound(15*s),size,size));
        const int w = qRound(130*s), h = qRound(31*s);
        const QRect dock((width()-w)/2,height()-h-qRound(6*s),w,h);
        p.setPen(Qt::NoPen); p.setBrush(QColor(235,235,235,170));
        p.drawRoundedRect(dock,7*s,7*s);
        const QStringList colors = {"#575963", "#399afe", "#abb1bd", "#53b99d", "#f1f2f4"};
        for (int i=0;i<5;++i) {
            p.setBrush(QColor(colors[i]));
            p.drawRoundedRect(QRectF(dock.x()+(5+i*25)*s,dock.y()+5*s,21*s,21*s),5*s,5*s);
        }
    }
};

SettingWindow::SettingWindow(const QString &configPath, QWidget *desktop, const QString &profile) : WindowEdge(desktop)
{
    setWindowName("Setting"); setObjectName("SettingWindow");
    setChrome(68,QColor("#DEDEDE"),false,36);
    m_root = configPath.startsWith(QStringLiteral(":/"))
        ? QStringLiteral(":/aurora") : QFileInfo(configPath).absolutePath();
    QFile config(configPath);
    QJsonObject base;
    if (config.open(QIODevice::ReadOnly)) base = QJsonDocument::fromJson(config.readAll()).object();
    const QString image = base["background"].toObject()["image"].toString();
    if (!image.isEmpty()) {
        const QString imagePath = image.startsWith(QStringLiteral(":/")) || QFileInfo(image).isAbsolute()
            ? image : QDir(m_root).filePath(image);
        m_original.load(imagePath);
    }
    m_defaults = {{"wallpaper","Original"},{"icons","Medium"},{"autoHide",true},{"weekday",true},
                  {"showDate",true},{"hour24",true},{"seconds",false},{"date","yyyy/M/d"},
                  {"list",false},{"sort","Name"},{"extensions",base["filemanager"].toObject()["showExtensions"].toBool(true)}};
#ifdef XOS_SESSION_APPEARANCE
    m_defaults["scheme"]="Midnight";
#endif
#ifdef __XOS__
    m_path = profile + "/.config/Mobius/preferences.json";
#else
    Q_UNUSED(profile);
    m_path = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)+"/preferences.json";
#endif
    const auto loaded = mobius::preferences::load(m_path, m_defaults);
    m_saved = loaded.values;
    m_legacy = loaded.legacy;
    m_warning = loaded.error;
    m_readOnly = !m_warning.isEmpty();
#ifdef XOS_SESSION_APPEARANCE
    std::printf("[mobius-settings] load scheme=%s legacy=%d readonly=%d\n",
                qPrintable(m_saved["scheme"].toString()), int(m_legacy), int(m_readOnly));
#endif
    const auto source=m_saved["wallpaper"].toObject();
    if (!source.isEmpty()) chooseBackground(source["path"].toString(),source["type"]=="video");
    const int desired_width = qRound(900*desktopScale());
    resize(desktop ? qMin(desired_width,desktop->width()-8) : desired_width,qRound(650*desktopScale()));
    hide();
    // Prepare the real page before WindowEdge takes the opening animation
    // snapshot. Desktop startup needs the saved values, not the editor widgets.
    connect(this, &WindowEdge::stateChanged, this, [this](State state) {
        if (state == State::Running) ensure_controls();
    });
}

void SettingWindow::showEvent(QShowEvent *event)
{
    ensure_controls();
    WindowEdge::showEvent(event);
}

void SettingWindow::ensure_controls()
{
    if (m_scroll) return;
    m_icon = new QLabel(this); m_title = new QLabel("Setting",this);
    for (auto *label : {m_icon,m_title}) label->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_title->setStyleSheet("color:#585858;background:transparent");
    m_search = new QLineEdit(this); m_search->setObjectName("SettingSearch");
    m_search->setPlaceholderText("Search settings"); m_search->setClearButtonEnabled(true);
    m_search->addAction(settingIcon(m_root+"/icon/filemanager/search.svg"),QLineEdit::LeadingPosition);
    m_search->setStyleSheet("QLineEdit{background:#F7F7F7;color:#606060;border:0;border-radius:8px;padding:5px;selection-background-color:#168BFF;}");
    m_navigation = new QFrame(this);
    m_navigation->setObjectName("SettingNavigation");
    // A single highlight travels between the fixed Users row and the scrolling list.
    m_selection = new QFrame(m_navigation);
    m_selection->setObjectName("SettingSelection");
    m_selection->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_selectionMotion.setDuration(260);
    m_selectionMotion.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_selectionMotion,&QVariantAnimation::valueChanged,this,[this](const QVariant &v){
        m_selection->setGeometry(v.toRect());
    });
    auto *sidebar = new ShellNavigation::Sidebar(m_navigation); m_sidebar = sidebar;
    sidebar->externalHighlight=true;
    sidebar->viewport()->setAutoFillBackground(false);
    sidebar->setItemDelegate(new ShellNavigation::SidebarDelegate(sidebar));
    sidebar->setObjectName("SettingSidebar"); sidebar->setFrameShape(QFrame::NoFrame);
    sidebar->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    sidebar->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    const QString bars = "QScrollBar:vertical{width:6px;background:transparent;margin:0;} QScrollBar::handle:vertical{background:#B4B4B4;border-radius:3px;min-height:24px;} QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;} QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:transparent;}";
    sidebar->setStyleSheet("QListWidget{background:transparent;border:0;padding:0;color:#5D5D5D;outline:0;}"+bars);
    for (const auto &c : categories) {
        auto *item = new QListWidgetItem(settingIcon(m_root+"/icon/setting/"+c.icon+".svg"),c.title,sidebar);
        item->setData(ShellNavigation::LocationRole,c.icon);
        item->setToolTip(c.title);
    }
    // Keep the account entry accessible even when categories scroll or are filtered.
    m_user = new QPushButton(settingIcon(m_root+"/icon/setting/avatar.svg"),QStringLiteral("Users"),m_navigation);
    m_user->setObjectName("SettingUser");
    m_user->setCheckable(true);
    m_user->setCursor(Qt::PointingHandCursor);
    connect(m_user,&QPushButton::clicked,this,[this]{
        m_backgroundPage=false;
        m_user->setChecked(true);
        const QSignalBlocker block(m_sidebar);
        m_sidebar->setCurrentRow(-1);
        moveSelection(true);
        showPage();
    });
    m_scroll = new QScrollArea(this); m_scroll->setFrameShape(QFrame::NoFrame);
    new ScrollEdges(m_scroll);
    m_slide=new PageSlide(m_scroll);
    m_scroll->setStyleSheet("QScrollArea{background:transparent;border:none;}"+bars);
    m_scroll->setWidgetResizable(true); m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(sidebar,&QListWidget::currentRowChanged,this,[this]{ m_backgroundPage=false; m_user->setChecked(false); moveSelection(true); showPage(); });
    connect(sidebar->verticalScrollBar(),&QScrollBar::valueChanged,this,[this]{ moveSelection(false); });
    connect(sidebar->verticalScrollBar(),&QScrollBar::rangeChanged,this,[this]{
        QTimer::singleShot(0,this,[this]{ if (!m_selectionMotion.state()) moveSelection(false); });
    });
    connect(sidebar,&QListWidget::itemClicked,this,[this]{ if (m_backgroundPage) openBackground(false); });
    connect(m_search,&QLineEdit::textChanged,this,&SettingWindow::search);
    // layoutShell builds the current page at the active desktop scale.
    const QSignalBlocker block(sidebar);
    sidebar->setCurrentRow(0);
    layoutShell();
}

QString SettingWindow::clockFormat(const QJsonObject &v)
{
    QString format = v["hour24"].toBool() ? "HH:mm" : "h:mm";
    if (v["seconds"].toBool()) format += ":ss";
    if (!v["hour24"].toBool()) format += " AP";
    if (v["showDate"].toBool()) format += "   "+v["date"].toString();
    if (v["weekday"].toBool()) format += "   ddd";
    return format;
}

QPixmap SettingWindow::wallpaper(const QJsonObject &v) const
{
    if (v["wallpaper"].isObject()) return m_media.isNull() ? m_original : m_media;
    const QString name=v["wallpaper"].toString();
    if (name=="Original" && !m_original.isNull()) return m_original;
    QPixmap image(1,1);
    image.fill(QColor(name=="Ocean" ? "#286898" : name=="Dusk" ? "#655678" : "#BDD4DA"));
    return image;
}

bool SettingWindow::save_error(const QString &message, bool uncertain)
{
    if (uncertain) m_readOnly = true;
    m_warning = message;
    if (!m_scroll) return false;
    if (auto *label=m_scroll->findChild<QLabel *>("PreferencesWarning")) {
        label->setText(message);
        label->setVisible(!message.isEmpty());
    }
    if (m_readOnly) {
        for (auto *control:m_scroll->findChildren<QWidget *>())
            if (control->property("preferenceEditor").toBool()) control->setEnabled(false);
    }
    return false;
}

bool SettingWindow::save(const QString &key, const QJsonValue &value)
{
    if (m_readOnly) return false;
    if (!m_legacy && m_saved.value(key)==value) return true;
    auto data=m_saved;
    data[key]=value;
    const auto bytes=mobius::preferences::encode(data);
    if (bytes.isEmpty() || !mobius::preferences::decode(bytes,m_defaults).error.isEmpty())
        return save_error("Cannot save this preference. The previous value is still active.");
    if (!QDir().mkpath(QFileInfo(m_path).absolutePath()))
        return save_error("Cannot create the settings folder. Check access and try again.");
#ifdef __XOS__
    const auto result = xos_editor::save(m_path, bytes);
    if (!result.saved) {
        return result.unknown
            ? save_error("Save outcome unknown. Sign in again to check settings. Read only.",true)
            : save_error("Could not save. The previous value is still active.");
    }
#else
    QSaveFile out(m_path);
    if (!out.open(QIODevice::WriteOnly)
        || out.write(bytes)!=bytes.size() || !out.commit())
        return save_error("Could not save. The previous value is still active.");
#endif

    // Publish only committed values. Keep the current page, focus and scroll offset intact.
    m_saved[key]=value;
    m_legacy=false;
    if (!m_warning.isEmpty()) save_error({});
#ifdef XOS_SESSION_APPEARANCE
    if (key=="scheme") {
        std::printf("[mobius-settings] saved scheme=%s bytes=%lld\n",qPrintable(value.toString()),
                    static_cast<long long>(bytes.size()));
        supplyStatus("appearance",value.toString()+" saved.");
    }
#endif
    if (m_preview) {
        m_preview->image=wallpaper(m_saved); m_preview->values=m_saved; m_preview->update();
    }
    if (key!="list" && key!="sort" && key!="extensions") emit previewChanged(m_saved);
    emit preferencesSaved(m_saved);
    return true;
}

void SettingWindow::search(const QString &query)
{
    m_backgroundPage=false;
    m_user->setChecked(false);
    int first=-1;
    for (int i=0;i<categories.size();++i) {
        const auto &c=categories[i];
        bool match=c.title.contains(query.trimmed(),Qt::CaseInsensitive);
        for (const auto &part:c.sections)
            match |= searchable(part).contains(query.trimmed(),Qt::CaseInsensitive);
        m_sidebar->item(i)->setHidden(!match);
        if (match && first<0) first=i;
    }
    if (!m_sidebar->currentItem() || m_sidebar->currentItem()->isHidden()) {
        const QSignalBlocker block(m_sidebar);
        m_sidebar->setCurrentRow(first);
    }
    if (m_sidebar->currentItem()) m_sidebar->scrollToItem(m_sidebar->currentItem());
    m_sidebar->doItemsLayout();
    moveSelection(false);
    showPage();
}

void SettingWindow::supplyStatus(const QString &pageId,const QString &summary)
{
    for (const auto &c:categories) for (const auto &section:c.sections) {
        if (section.id!=pageId) continue;
        m_status[pageId]=summary;
        if (!m_scroll) return;
        if (auto *label=m_scroll->findChild<QLabel *>("Status_"+pageId)) {
            label->setText(summary.isEmpty()?section.detail:summary);
            label->setVisible(!label->text().isEmpty());
        }
        return;
    }
}

void SettingWindow::showPage()
{
    if (!m_scroll) return;
    m_slide->cancel();
    const auto px=[this](int n){ return qMax(1,qRound(n*desktopScale())); };
    m_preview=nullptr;
    auto *body=new QWidget;
    auto *stack=new QVBoxLayout(body); stack->setContentsMargins(0,0,px(4),0); stack->setSpacing(px(10));
    body->setStyleSheet(QString("QWidget{color:#585858;background:transparent;} QFrame#Group{background:#F7F7F7;border-radius:%1px;} QLabel#Note{color:#737373;} QPushButton{border:0;border-radius:%2px;background:#EAE8E8;color:#555;padding:%3px %4px;} QPushButton:hover{background:#ddd;} QPushButton:checked{background:#168BFF;color:white;} QPushButton:focus{border:1px solid #519eea;}").arg(px(14)).arg(px(8)).arg(px(6)).arg(px(10)));
    const int index=m_sidebar->currentRow();
    auto label=[&](const QString &text,int size,bool bold=false){
        auto *l=new QLabel; l->setTextFormat(Qt::PlainText); l->setText(text); l->setWordWrap(true);
        QFont f=font(); f.setPixelSize(px(size)); f.setBold(bold); l->setFont(f); return l;
    };
    const bool blank=index<0 || categories[index].sections.isEmpty();
    if (index<0 && !m_user->isChecked()) stack->addWidget(label("No settings found",20,true));
    if (m_backgroundPage) {
        auto *header=new QHBoxLayout;
        auto *back=new QPushButton(settingIcon(m_root+"/icon/filemanager/back.svg"),"");
        back->setObjectName("BackgroundBack"); back->setAccessibleName("Back to Personalization");
        back->setFixedSize(px(34),px(34)); back->setCursor(Qt::PointingHandCursor);
        connect(back,&QPushButton::clicked,this,[this]{openBackground(false);});
        header->addWidget(back); header->addWidget(label("Background",22,true),1); stack->addLayout(header);
    } else if (!blank) stack->addWidget(label(categories[index].title,22,true));
    QStringList requests;
    const QString query=m_search->text().trimmed();
    if (!blank) for (const auto &part:categories[index].sections) {
        // Keep the selected category but narrow long pages to the matching sections.
        if (m_backgroundPage && part.id!="wallpaper") continue;
        if (!m_backgroundPage && !categories[index].title.contains(query,Qt::CaseInsensitive)
            && !searchable(part).contains(query,Qt::CaseInsensitive)) continue;
        auto *group=new QFrame; group->setObjectName("Group");
        auto *box=new QVBoxLayout(group); box->setContentsMargins(px(16),px(12),px(16),px(12)); box->setSpacing(px(9));
        stack->addWidget(group);
        if (part.id!="wallpaper") box->addWidget(label(part.title,16,true));
        auto note=[&](const QString &text){auto *l=label(text,14); l->setObjectName("Note"); box->addWidget(l);};
        auto row=[&](const QString &name){
            auto *line=new QHBoxLayout; line->setSpacing(px(5)); box->addLayout(line);
            line->addWidget(label(name,15),1); return line;
        };
        auto info=[&](const QString &name,const QString &value){row(name)->addWidget(label(value,14));};
        auto select=[&](const QString &name,const QString &key,QStringList options=QStringList{}){
            auto *line=row(name); const bool binary=m_saved[key].isBool();
            if (options.isEmpty()) options=choices.value(key);
            auto *combo=new SettingCombo(desktopScale());
            combo->setObjectName(key); combo->setAccessibleName(name);
            combo->setProperty("preferenceEditor",true);
            combo->setEnabled(!m_readOnly); combo->addItems(options); line->addWidget(combo);
            const auto current=[this,key,binary,combo]{
                return binary ? int(m_saved[key].toBool()) : combo->findText(m_saved[key].toString());
            };
            combo->setCurrentIndex(current());
            connect(combo,&QComboBox::activated,this,[this,key,binary,combo,current](int i){
                if (save(key,binary ? QJsonValue(bool(i)) : QJsonValue(combo->itemText(i)))) return;
                combo->setCurrentIndex(current());
                QToolTip::showText(combo->mapToGlobal(combo->rect().center()),"Could not save this setting",combo);
            });
        };
        const auto &id=part.id;
        if (id=="appearance") {
            m_preview=new DesktopPreview; m_preview->setFixedHeight(px(134));
            m_preview->folder=settingIcon(m_root+"/icon/filemanager/folder.svg");
            m_preview->image=wallpaper(m_saved); m_preview->values=m_saved;
            box->addWidget(m_preview);
#ifdef XOS_SESSION_APPEARANCE
            auto *buttons=new QHBoxLayout; buttons->setSpacing(px(8)); box->addLayout(buttons);
            for (const auto &name:choices.value("scheme")) {
                auto *button=new QPushButton(name,group);
                button->setObjectName("Scheme_"+name);
                button->setProperty("preferenceEditor",true);
                button->setEnabled(!m_readOnly); button->setCheckable(true);
                button->setChecked(m_saved["scheme"]==name);
                button->setCursor(Qt::PointingHandCursor);
                button->setMinimumHeight(px(36));
                button->setStyleSheet(QStringLiteral(
                    "QPushButton{background:%1;color:%2;border:2px solid %3;font-weight:600;}"
                    "QPushButton:hover{border-color:#739be6;} QPushButton:checked{border-color:#1868d8;}"
                    "QPushButton:focus{border-color:#7d53bf;} QPushButton:disabled{color:#8896a8;}")
                    .arg(name=="Midnight"?"#17243b":"#f2f7ff",name=="Midnight"?"#f0f6ff":"#203555",
                         name=="Midnight"?"#17243b":"#d7e0ee"));
                buttons->addWidget(button,1);
                connect(button,&QPushButton::clicked,this,[this,name,group]{
                    save("scheme",name);
                    for (const auto &item:choices.value("scheme"))
                        if (auto *other=group->findChild<QPushButton *>("Scheme_"+item))
                            other->setChecked(m_saved["scheme"]==item);
                });
            }
#endif
        } else if (id=="wallpaper") {
            if (!m_backgroundPage) {
                box->setContentsMargins(0,0,0,0);
                auto *go=new QPushButton("Background"); go->setObjectName("OpenBackground");
                go->setCursor(Qt::PointingHandCursor);
                go->setFixedHeight(px(54));
                go->setStyleSheet(QString("QPushButton{font-weight:bold;font-size:%1px;background:#F7F7F7;text-align:left;padding:0 %1px;border-radius:%2px;} QPushButton:hover,QPushButton:pressed{background:#EAE8E8;}").arg(px(16)).arg(px(14)));
                go->setLayoutDirection(Qt::RightToLeft);
                go->setIcon(settingIcon(m_root+"/icon/filemanager/forward.svg"));
                connect(go,&QPushButton::clicked,this,[this]{ openBackground(true); }); box->addWidget(go);
            } else {
                m_preview=new DesktopPreview; m_preview->setFixedHeight(px(152));
                m_preview->folder=settingIcon(m_root+"/icon/filemanager/folder.svg");
                m_preview->image=wallpaper(m_saved); m_preview->values=m_saved; box->addWidget(m_preview);
                auto *current=label("",14); current->setObjectName("CurrentBackground"); box->addWidget(current);
                auto *preset=new SettingCombo(desktopScale()); preset->setObjectName("BackgroundPreset");
                preset->setAccessibleName("Built-in backgrounds"); preset->setEnabled(!m_readOnly);
                preset->setProperty("preferenceEditor",true);
                preset->addItems(choices["wallpaper"]); preset->setPlaceholderText("Choose preset");
                preset->setCurrentIndex(preset->findText(m_saved["wallpaper"].toString()));
                row("Built-in backgrounds")->addWidget(preset);
                connect(preset,&QComboBox::activated,this,[this,preset](int i){
                    stopVideo(m_pending);
                    applyBackground(preset->itemText(i),{});
                });
                for (bool video:{false,true}) {
                    auto *pick=new QPushButton(video?"Choose video...":"Choose image...");
                    pick->setObjectName(video?"ChooseVideo":"ChooseImage");
#if !defined(MOBIUS_SETTING_MULTIMEDIA) || defined(__XOS__)
                    pick->setEnabled(!m_readOnly && !video);
#else
                    pick->setEnabled(!m_readOnly);
#endif
                    pick->setProperty("preferenceEditor",true);
                    pick->setFixedSize(px(174),px(34)); pick->setCursor(Qt::PointingHandCursor);
                    row(video?"Video background":"Picture background")->addWidget(pick);
                    connect(pick,&QPushButton::clicked,this,[this,video]{
#ifdef __XOS__
                        if (!video) emit backgroundPickerRequested(false);
#else
                        const QString path=QFileDialog::getOpenFileName(this,video?"Choose video":"Choose image",{},
                            video?"Videos (*.mp4 *.webm *.mov *.mkv *.avi *.m4v);;All files (*)":"Images (*.png *.jpg *.jpeg *.bmp *.webp *.gif *.svg);;All files (*)");
                        if (!path.isEmpty()) chooseBackground(path,video);
#endif
                    });
                }
                note("Videos loop without sound when a media backend is available.");
                info("Special background","Unavailable");
                note("No third-party background provider is connected.");
            }
        } else if (id=="desktop") {
            select("Icon size","icons"); note("Icon size is shown in the preview only.");
        } else if (id=="dock") {
            select("While maximized","autoHide",{"Always visible","Auto-hide"});
        } else if (id=="status" || id=="time") {
            select("Clock","hour24",{"12 hour","24 hour"}); select("Seconds","seconds",{"Hide","Show"});
            select("Date","showDate",{"Hide","Show"}); select("Weekday","weekday",{"Hide","Show"});
            if (id=="time") {
                select("Date format","date"); info("Local time zone",QTimeZone::systemTimeZoneId());
                note("These preferences change the status bar only. The system clock is unchanged.");
            }
        } else if (id=="file") {
            select("Default view","list",{"Icons","List"}); select("Sort by","sort");
            select("File extensions","extensions",{"Hide","Show"});
        } else if (id=="display") {
            info("Desktop canvas",QString("%1 × %2").arg(parentWidget()->width()).arg(parentWidget()->height()));
            info("Qt platform",QGuiApplication::platformName()); info("UI scale",QString::number(qRound(desktopScale()*100))+"%");
            note("Canvas size is independent of the physical display resolution.");
        } else if (id=="about") {
            info("Application","Mobius"); info("Qt runtime",qVersion()); info("Build architecture",QSysInfo::buildCpuArchitecture());
            note("XOS build and Mobius version information is unavailable.");
        }
        auto *status=label(m_status.value(id).isEmpty()?part.detail:m_status.value(id),14);
        // A parentless label shown here becomes a real top-level window and
        // takes the activation intended for the shell. Parent it first.
        status->setObjectName("Status_"+id);
        box->addWidget(status);
        status->setVisible(!status->text().isEmpty());
        requests.append(id);
    }
    stack->addStretch(); m_scroll->setWidget(body); body->setAutoFillBackground(false);
    m_scroll->verticalScrollBar()->setValue(0);
    if (m_backgroundPage) updateBackgroundLabel(m_mediaError);
    if (!blank) {
        auto *warning=label(m_warning,14,true);
        warning->setObjectName("PreferencesWarning");
        warning->setStyleSheet("color:#903b22;");
        stack->insertWidget(1,warning);
        warning->setVisible(!m_warning.isEmpty());
    }
    for (const auto &id:requests) emit pageRequested(id);
}

void SettingWindow::layoutShell()
{
    if (!m_scroll) return;
    const qreal s=desktopScale(); const auto px=[s](int n){return qRound(n*s);};
    setMinimumSize(parentWidget()?qMin(px(760),parentWidget()->width()-8):px(760),px(400));
    const int split=px(250);
    QFont f=font(); f.setPixelSize(px(16)); m_title->setFont(f); m_search->setFont(f);
    f.setPixelSize(px(14)); m_scroll->setFont(f);
    m_icon->setGeometry(px(20),px(16),px(32),px(32)); m_title->setGeometry(px(62),px(16),px(110),px(32));
    m_search->setGeometry(split+px(16),px(16),width()-split-px(316),px(36));
    const int userHeight=2*px(40);
    m_navigation->setGeometry(px(12),px(64),split-px(12),height()-px(76));
    m_user->setGeometry(px(6),px(6),m_navigation->width()-px(12),userHeight);
    m_sidebar->setGeometry(px(6),px(8)+userHeight,m_navigation->width()-px(12),m_navigation->height()-px(14)-userHeight);
    static_cast<ShellNavigation::Sidebar*>(m_sidebar)->setScale(s);
    moveSelection(false);
    m_scroll->setGeometry(split+px(16),px(64),width()-split-px(28),height()-px(76));
    if (!qFuzzyCompare(m_scale,s)) {
        m_navigation->setStyleSheet(QString("QFrame#SettingNavigation{background:#F7F7F7;border-radius:%1px;}").arg(px(14)));
        m_selection->setStyleSheet(QString("background:#EAE8E8;border-radius:%1px;").arg(px(8)));
        m_user->setIconSize(QSize(px(52),px(52)));
        m_user->setStyleSheet(QString("QPushButton{background:transparent;color:#585858;border:0;border-radius:%1px;text-align:left;padding-left:%2px;font-size:%3px;font-weight:600;} QPushButton:hover:!checked{background:rgba(0,0,0,8);}").arg(px(8)).arg(px(10)).arg(px(18)));
        m_scale=s; m_icon->setPixmap(settingIcon(m_root+"/icon/setting.svg").pixmap(m_icon->size(),devicePixelRatioF()));
        showPage();
    }
}

void SettingWindow::moveSelection(bool animate)
{
    m_selectionMotion.stop();
    QRect target;
    if (m_user->isChecked()) target=m_user->geometry();
    else if (auto *item=m_sidebar->currentItem()) {
        auto *viewport=m_sidebar->viewport();
        target=m_sidebar->visualItemRect(item).adjusted(0,1,0,-1).intersected(viewport->rect());
        target.translate(viewport->mapTo(m_navigation,QPoint()));
    }
    if (target.isEmpty()) { m_selection->hide(); return; }
    const bool slide=animate && m_selection->isVisible() && target!=m_selection->geometry();
    m_selection->show();
    if (!slide) { m_selection->setGeometry(target); return; }
    m_selectionMotion.setStartValue(m_selection->geometry());
    m_selectionMotion.setEndValue(target);
    m_selectionMotion.start();
}

void SettingWindow::resizeEvent(QResizeEvent *event)
{
    if (m_slide) m_slide->cancel();
    WindowEdge::resizeEvent(event); layoutShell();
}

void SettingWindow::openBackground(bool open)
{
    const auto from=m_scroll->grab();
    if (open) m_parentScroll=m_scroll->verticalScrollBar()->value();
    m_backgroundPage=open;
    showPage();
    if (!open) m_scroll->verticalScrollBar()->setValue(m_parentScroll);
    m_slide->start(from,m_scroll->grab(),open);
}

void SettingWindow::updateBackgroundLabel(const QString &error)
{
    m_mediaError=error;
    if (!m_backgroundPage) return;
    const auto source=m_saved["wallpaper"];
    if (auto *preset=m_scroll->findChild<QComboBox *>("BackgroundPreset"))
        preset->setCurrentIndex(preset->findText(source.toString()));
    if (auto *label=m_scroll->findChild<QLabel *>("CurrentBackground")) {
        const auto media=source.toObject();
        const QString name=source.isString()?source.toString():
            (media["type"]=="video"?"Video: ":"Picture: ")+QFileInfo(media["path"].toString()).fileName();
        label->setText(error.isEmpty()?"Current: "+name:error);
        label->setToolTip(media["path"].toString());
    }
}

void SettingWindow::stopVideo(QMediaPlayer *&player)
{
#if defined(MOBIUS_SETTING_MULTIMEDIA) && !defined(__XOS__)
    if (!player) return;
    auto *old=player; player=nullptr;
    old->stop(); old->deleteLater();
#else
    Q_UNUSED(player);
#endif
}

void SettingWindow::applyBackground(const QJsonValue &source,const QPixmap &image)
{
    const auto previous=m_media;
    m_media=image;
    // Loading a saved image (including the first frame of a video) is not an
    // explicit preference change. A legacy file must survive that first paint.
    if (m_saved.value("wallpaper")!=source && !save("wallpaper",source)) {
        m_media=previous; stopVideo(m_pending);
        updateBackgroundLabel("Could not save the background."); return;
    }
    stopVideo(m_player);
    m_player=m_pending; m_pending=nullptr;
    updateBackgroundLabel();
    // Reselecting the same path can still produce a different image on disk.
    if (m_preview) { m_preview->image=wallpaper(m_saved); m_preview->update(); }
    emit videoFrameReady(wallpaper(m_saved));
}

void SettingWindow::chooseBackground(const QString &path,bool video)
{
    if (m_readOnly || path.isEmpty()) return;
    stopVideo(m_pending);
    const QFileInfo file(path);
    if (!file.isFile() || !file.isReadable()) {
        updateBackgroundLabel("Background file unavailable. Choose another file."); return;
    }
    const QJsonObject source{{"type",video?"video":"image"},{"path",file.absoluteFilePath()}};
    if (!video) {
        QImageReader reader(path); reader.setAutoTransform(true);
        const auto image=QPixmap::fromImage(reader.read());
        if (image.isNull()) { updateBackgroundLabel("Cannot open this image."); return; }
        applyBackground(source,image); return;
    }
#if !defined(MOBIUS_SETTING_MULTIMEDIA) || defined(__XOS__)
    Q_UNUSED(video);
    updateBackgroundLabel("Video backgrounds are unavailable in this build. Choose an image.");
    return;
#else
    // No audio output is attached. Keep the old source live until a valid frame arrives.
    auto *player=new QMediaPlayer(this); m_pending=player;
    auto *sink=new QVideoSink(player);
    player->setVideoSink(sink); player->setLoops(QMediaPlayer::Infinite);
    updateBackgroundLabel("Opening video...");
    const auto fail=[this,player]{
        if (player==m_pending) stopVideo(m_pending);
        else if (player==m_player) stopVideo(m_player);
        else return;
        updateBackgroundLabel("Cannot play this video. Choose another file.");
    };
    connect(player,&QMediaPlayer::errorOccurred,this,fail,Qt::QueuedConnection);
    QTimer::singleShot(10000,player,[this,player,fail]{if (m_pending==player) fail();});
    connect(sink,&QVideoSink::videoFrameChanged,this,[this,player,source](const QVideoFrame &frame){
        if ((player!=m_pending && player!=m_player) || !frame.isValid()) return;
        const auto image=QPixmap::fromImage(frame.toImage());
        if (image.isNull()) return;
        if (player==m_pending) { applyBackground(source,image); return; }
        m_media=image;
        if (m_preview && isVisible()) { m_preview->image=image; m_preview->update(); }
        emit videoFrameReady(image);
    },Qt::QueuedConnection);
    player->setSource(QUrl::fromLocalFile(file.absoluteFilePath()));
    player->play();
#endif
}
