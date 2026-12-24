// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "session_client.hpp"
#include "../qt6/aurora/desktop.hpp"
#include "../qt6/aurora/style.hpp"
#include <QtWidgets/QLabel>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QCheckBox>
#include <QtGui/QScreen>
#include <QtGui/QShortcut>
#include <QtGui/QIcon>
#include <QtCore/QtPlugin>
#include <QtCore/QStringList>
#include <xos/sdk.hpp>
#include <xos/thread_core.hpp>
#include <cstdlib>
#include <functional>
Q_IMPORT_PLUGIN(QXosIntegrationPlugin)
namespace {
namespace session = mobius::session;
constexpr const char* app_ids[] = {"xos.notes", "xos.clarke", "xos.studio", "friends.qt_demo"};
constexpr const char* app_names[] = {"Notes", "Browser", "SDK Studio", "Qt Demo"};

QString app_name(const char* id) {
    for (int i = 0; i < 4; ++i)
        if (session::same_text(app_ids[i], id)) return QString::fromLatin1(app_names[i]);
    return QString::fromLatin1(id);
}
QString failure(session::error result) {
    using session::error;
    switch (result) {
    case error::invalid: return "Invalid session request";
    case error::unsupported: return "Session operation unavailable";
    case error::denied: return "Permission denied";
    case error::not_found: return "Application or request not found";
    case error::busy: return "Session busy";
    case error::resources: return "Session capacity reached";
    case error::timeout: return "Request expired";
    case error::closed: return "Session disconnected";
    case error::unknown_outcome: return "Launch outcome unknown";
    default: return "Application launch failed";
    }
}
class desktop final : public aurora::desktop_surface {
    aurora::glass_panel *bar, *dock, *card;
    QStackedWidget *pages;
    QLabel *toast, *heading, *subtitle;
    QList<QPushButton*> controls;
    QList<QPair<QPushButton*,int>> dock_icons;
    QCheckBox *contrast, *opaque, *motion, *glass;
    QElapsedTimer elapsed;
    int page=0;
    bool session_mode=false;
    session::client* runtime;
    QTimer session_timer;
    QString requested_app;
    QLabel* running_apps = nullptr;
    bool refresh_running = false;
    bool reconciling = false;
    QIcon dock_icon(int kind) {
        QPixmap image(16,16);image.fill(Qt::transparent);QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(aurora::tokens().text,1.4,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        if(kind==0){ // Home
            QPainterPath home;home.moveTo(2,7);home.lineTo(8,2);home.lineTo(14,7);
            home.moveTo(4,6);home.lineTo(4,13);home.lineTo(12,13);home.lineTo(12,6);
            home.moveTo(7,13);home.lineTo(7,9);home.lineTo(9,9);home.lineTo(9,13);p.drawPath(home);
        } else if(kind==1){ // Apps
            for(int y:{3,9})for(int x:{3,9})p.drawRoundedRect(QRectF(x,y,4,4),.8,.8);
        } else if(kind==2){ // Studio
            p.drawRoundedRect(QRectF(2.5,3,11,10),1.5,1.5);p.drawLine(QPointF(5,10),QPointF(11,5));
        } else if(kind==3){ // Settings
            p.drawLine(QPointF(3,5),QPointF(13,5));p.drawLine(QPointF(3,11),QPointF(13,11));
            p.setBrush(aurora::tokens().text);p.drawEllipse(QPointF(6,5),1.3,1.3);p.drawEllipse(QPointF(10,11),1.3,1.3);
        } else if(kind==4){ // Quality
            QPainterPath star;star.moveTo(8,2);star.lineTo(9.5,6.5);star.lineTo(14,8);star.lineTo(9.5,9.5);
            star.lineTo(8,14);star.lineTo(6.5,9.5);star.lineTo(2,8);star.lineTo(6.5,6.5);star.closeSubpath();p.drawPath(star);
        } else {p.drawLine(QPointF(3,8),QPointF(13,8));} // Hide
        return QIcon(image);
    }
    void refresh_dock_icons(){for(const auto &entry:dock_icons)entry.first->setIcon(dock_icon(entry.second));}
    QPushButton *button(QString name,QBoxLayout *layout,std::function<void()> action,bool accent=false) {
        auto *b=new QPushButton(name);b->setMinimumHeight(aurora::tokens().control_height);
        b->setProperty("auroraAccent",accent);b->setAccessibleName(name);b->setToolTip(QString());
        controls.append(b);layout->addWidget(b);connect(b,&QPushButton::clicked,this,[this,name,action]{
            const auto start=elapsed.elapsed();action();std::printf("DESKTOP_ACTION name=%s elapsed_ms=%lld\n",name.toUtf8().constData(),(long long)(elapsed.elapsed()-start));
        });return b;
    }
    QLabel *label(QString text,QVBoxLayout *l,int size=15) {
        auto *w=new QLabel(text);w->setWordWrap(true);auto f=w->font();f.setPixelSize(size);w->setFont(f);l->addWidget(w);return w;
    }
    QVBoxLayout *new_page() {auto *w=new QWidget;auto *l=new QVBoxLayout(w);l->setContentsMargins(24,20,24,20);l->setSpacing(12);pages->addWidget(w);return l;}
    void notify(const QString &text) {toast->setText(text);toast->show();toast->raise();std::printf("DESKTOP_NOTICE %s\n",text.toUtf8().constData());}
    void points() {
        for(auto *b:controls)if(b->isVisible()){const auto pos=b->mapTo(this,b->rect().center());std::printf("DESKTOP_POINT name=%s xy=%d,%d\n",b->text().toUtf8().constData(),pos.x(),pos.y());}
        for(auto *b:{contrast,opaque,motion,glass})if(b->isVisible()){const auto pos=b->mapTo(this,QPoint(10,b->height()/2));std::printf("DESKTOP_POINT name=%s xy=%d,%d\n",b->text().toUtf8().constData(),pos.x(),pos.y());}
    }
    void select(int index) {
        page = index;
        card->show();
        pages->setCurrentIndex(index);
        if (runtime && index == 1) refresh_running = true;
        std::printf("DESKTOP_PAGE index=%d\n", index);
        QTimer::singleShot(50, this, [this]{ points(); });
    }
    void apply() {
        auto prefs=aurora::preferences();prefs.high_contrast=contrast->isChecked();
        prefs.reduce_transparency=opaque->isChecked();prefs.reduce_motion=motion->isChecked();prefs.glass_enabled=glass->isChecked();
        aurora::set_preferences(prefs);refresh_dock_icons();arrange();
        notify("Appearance updated for this desktop session");
        std::printf("DESKTOP_THEME_JSON %s\n",aurora::theme_json().constData());
        QTimer::singleShot(50,this,[this]{points();});
    }
    void scheme(aurora::Scheme value) {auto p=aurora::preferences();p.scheme=value;aurora::set_preferences(p);apply();}
    void poll_session() {
        if (refresh_running && page == 1 && !runtime->busy() &&
            runtime->request(session::operation::list_running))
            refresh_running = false;
        session::response reply{};
        session::u64 reconcile = 0;
        const auto result = runtime->poll(reply, reconcile);
        if (!result) return;
        if (result < 0) {
            if (reconcile) {
                reconciling = runtime->request(session::operation::query_request, nullptr, reconcile);
                if (reconciling) notify(requested_app + ": checking launch outcome");
                else notify(requested_app + (runtime->connected() ? ": launch outcome unknown" :
                                                                   ": launch outcome unknown (disconnected)"));
            } else if (reconciling) {
                reconciling = false;
                notify(requested_app + ": launch outcome unknown (" + failure(session::error(result)) + ")");
            } else {
                notify(failure(session::error(result)));
            }
            if (!runtime->connected()) {
                session_timer.stop();
                qApp->exit(1);
            }
            return;
        }
        if (reply.action == session::operation::running_snapshot) {
            if (reply.result != session::error::ok) {
                running_apps->setText(failure(reply.result));
                return;
            }
            QStringList names;
            for (session::u32 i = 0; i < reply.count; ++i)
                names.append(app_name(reply.records[i].app_id));
            const QString summary = QStringLiteral("Running apps: ") +
                (names.isEmpty() ? QStringLiteral("None") : names.join(QStringLiteral(", ")));
            running_apps->setText(summary);
            if (running_apps->isVisible()) {
                const auto pos = running_apps->mapToGlobal(QPoint(0, 0));
                for (session::u32 i = 0; i < reply.count; ++i) {
                    const auto& record = reply.records[i];
                    std::printf("DESKTOP_RUNNING_APP index=%u id=%s pid=%llu generation=%llu\n", i,
                                record.app_id, static_cast<unsigned long long>(record.pid),
                                static_cast<unsigned long long>(record.generation));
                }
                std::printf("DESKTOP_RUNNING count=%u rect=%d,%d,%d,%d text=%s\n", reply.count,
                            pos.x(), pos.y(), running_apps->width(), running_apps->height(),
                            summary.toUtf8().constData());
            }
            return;
        }
        refresh_running = true;
        const bool event = reply.action == session::operation::application_event;
        const bool query = reply.action == session::operation::request_result;
        if (!event) reconciling = false;
        if (reply.result != session::error::ok) {
            if (query && !reply.count)
                notify(requested_app + ": no confirmed launch (" + failure(reply.result) + ")");
            else
                notify(requested_app + ": " + failure(reply.result));
            return;
        }
        const auto& app = reply.records[0];
        const QString name = app_name(app.app_id);
        switch (app.phase) {
        case session::state::running: notify(name + " is running"); break;
        case session::state::starting: notify(name + " is starting"); break;
        case session::state::exited:
            if (app.outcome == session::u32(xos::process_outcome::faulted)) notify(name + " crashed");
            else if (app.outcome == session::u32(xos::process_outcome::killed)) notify(name + " was stopped");
            else notify(name + QString(" exited (code %1)").arg(qlonglong(app.exit_code)));
            break;
        case session::state::failed: notify(name + ": launch failed"); break;
        default: break;
        }
    }
    void launch(int id) {
        if (runtime) {
            if (runtime->busy()) { notify("Waiting for the previous launch request"); return; }
            if (!runtime->request(session::operation::launch, app_ids[id - 1])) {
                notify(runtime->connected() ? "Unable to submit launch request" : "Session disconnected");
                return;
            }
            requested_app = QString::fromLatin1(app_names[id - 1]);
            notify("Opening " + requested_app);
            return;
        }
        if(!session_mode){notify("Preview mode. Start the desktop session to open apps.");return;}
        const auto p=aurora::preferences();const int bits=(p.scheme==aurora::Scheme::daybreak?1:0)|(p.high_contrast?2:0)|(p.reduce_transparency?4:0)|(p.reduce_motion?8:0)|(int(p.quality)<<4)|(p.glass_enabled?0:64);
        // A normal process exit, interpreted only by our unprivileged session parent.
        std::printf("DESKTOP_HANDOFF app=%d preferences=%d\n",id,bits);qApp->exit(16+bits*8+id);
    }
    void arrange() {
        const bool day=aurora::preferences().scheme==aurora::Scheme::daybreak;
        bar->setGeometry(20,16,width()-40,48);
        dock->setGeometry(day?QRect(20,88,140,height()-108):QRect(90,height()-70,width()-180,50));
        auto *layout=qobject_cast<QBoxLayout*>(dock->layout());layout->setDirection(day?QBoxLayout::TopToBottom:QBoxLayout::LeftToRight);
        heading->setGeometry(day?188:42,day?84:88,width()-(day?215:84),44);
        subtitle->setGeometry(day?190:44,day?131:137,width()-(day?215:88),26);
        card->setGeometry(day?QRect(184,176,width()-208,height()-204):QRect(40,182,width()-80,height()-270));
        pages->setGeometry(0,0,card->width(),card->height());toast->setGeometry(width()-326,74,300,44);
        const auto t=aurora::tokens();auto f=heading->font();f.setPixelSize(day?28:32);f.setBold(true);heading->setFont(f);
        heading->setText(day?"Daybreak Atelier":"A little space to create.");
        subtitle->setText(day?"Quiet light. Clear focus. Your Xylophone desktop.":"MIDNIGHT CURRENT   /   Xylophone Aurora Glass");
        update();
    }
protected:
    void resizeEvent(QResizeEvent *e) override {desktop_surface::resizeEvent(e);if(bar)arrange();}
public:
    desktop(int bits,const QString &last,bool session_mode_enabled,session::client* client)
        :bar(nullptr),dock(nullptr),card(nullptr),runtime(client) {
        session_mode=session_mode_enabled;elapsed.start();auto p=aurora::preferences();p.scheme=bits&1?aurora::Scheme::daybreak:aurora::Scheme::midnight;
        p.high_contrast=bits&2;p.reduce_transparency=bits&4;p.reduce_motion=bits&8;p.quality=aurora::Quality((bits>>4)&3);p.glass_enabled=!(bits&64);aurora::set_preferences(p);
        bar=new aurora::glass_panel(this);auto *top=new QHBoxLayout(bar);top->setContentsMargins(18,6,12,6);
        auto *brand=new QLabel("X Y L O P H O N E");auto font=brand->font();font.setBold(true);brand->setFont(font);top->addWidget(brand);top->addStretch();
        top->addWidget(new QLabel(runtime ? "Mobius  /  Desktop session" : "Mobius  /  Single-app session"));button("Exit",top,[]{qApp->quit();});
        heading=new QLabel(this);subtitle=new QLabel(this);
        dock=new aurora::glass_panel(this);auto *nav=new QBoxLayout(QBoxLayout::LeftToRight,dock);nav->setContentsMargins(10,6,10,6);nav->setSpacing(8);
        auto dock_button=[&](const QString &name,int icon,std::function<void()> action){
            auto *b=button(name,nav,action);b->setIconSize(QSize(16,16));dock_icons.append(qMakePair(b,icon));b->setIcon(dock_icon(icon));
        };
        dock_button("Home",0,[this]{select(0);});dock_button("Apps",1,[this]{select(1);});
        dock_button("Studio",2,[this]{select(2);});dock_button("Settings",3,[this]{select(3);});
        dock_button("Quality",4,[this]{select(5);});
        dock_button("Hide",5,[this]{card->hide();notify("Panel hidden. Home restores it.");});
        card=new aurora::glass_panel(this);pages=new QStackedWidget(card);
        auto *home=new_page();label("YOUR WORKSPACE",home,12);label("Make room for the next idea.",home,24);
        label("A native desktop built around calm materials, clear controls and your own applications.",home);
        home->addStretch();auto *quick=new QHBoxLayout;home->addLayout(quick);
        button("Notes",quick,[this]{launch(1);},true);button("Browser",quick,[this]{launch(2);});button("Explore components",quick,[this]{select(2);});
        label(runtime ? "Open up to three apps in this session." : "Apps open one at a time. Closing an app returns to this desktop.",home,12);
        auto *apps=new_page();label("APPLICATIONS",apps,12);label("Your tools, within reach.",apps,24);
        if (runtime) running_apps = label("Loading running apps…", apps);
        else label("Choose an app. When it closes, return to your workspace.", apps);
        auto *tiles=new QHBoxLayout;apps->addLayout(tiles);button("Aurora Notes",tiles,[this]{launch(1);},true);
        button("Xylophone Browser",tiles,[this]{launch(2);});button("SDK Studio",tiles,[this]{launch(3);});
        if (runtime) button("Qt Demo",apps,[this]{launch(4);});
        apps->addStretch();label("LocalPilot: platform support in progress.",apps,12);
        auto *studio=new_page();label("NATIVE COMPONENT STUDIO",studio,12);
        auto *field=new QLineEdit;field->setPlaceholderText("A standard Qt text field. Try typing here.");field->setMinimumHeight(36);studio->addWidget(field);
        auto *row=new QHBoxLayout;studio->addLayout(row);button("Primary action",row,[this]{notify("Native button activated");},true);
        button("Menu",row,[this]{select(4);});auto *disabled=button("Unavailable",row,[]{});disabled->setEnabled(false);
        auto *editor=new QPlainTextEdit("A real Qt text editor.\nShared palette, shared focus states.\nTab moves focus; Escape returns home.");editor->setAccessibleName("Studio document");studio->addWidget(editor);
        connect(editor,&QPlainTextEdit::textChanged,this,[editor]{std::printf("DESKTOP_EDIT hex=%s\n",editor->toPlainText().toUtf8().toHex().constData());});
        auto *settings=new_page();label("APPEARANCE",settings,12);
        auto *themes=new QHBoxLayout;settings->addLayout(themes);button("Midnight Current",themes,[this]{scheme(aurora::Scheme::midnight);});button("Daybreak Atelier",themes,[this]{scheme(aurora::Scheme::daybreak);});
        contrast=new QCheckBox("Increase contrast");opaque=new QCheckBox("Reduce transparency");motion=new QCheckBox("Reduce motion");
        contrast->setChecked(p.high_contrast);opaque->setChecked(p.reduce_transparency);motion->setChecked(p.reduce_motion);
        for(auto *check:{contrast,opaque,motion}){settings->addWidget(check);connect(check,&QCheckBox::toggled,this,[this]{apply();});}
        auto *wall=new QHBoxLayout;settings->addLayout(wall);button("Tidal wallpaper",wall,[this]{set_wallpaper(0);notify("Tidal wallpaper selected");});button("Ribbon wallpaper",wall,[this]{set_wallpaper(1);notify("Ribbon wallpaper selected");});
        label("These appearance preferences apply to this desktop session.",settings,12);
        auto *menu=new_page();label("STUDIO MENU",menu,12);label("In-surface menu",menu,24);
        label("Keyboard-accessible child controls. Native popup windows await the window protocol.",menu);
        button("Send notification",menu,[this]{notify("Hello from the native component menu");});
        button("Back to Studio",menu,[this]{select(2);});menu->addStretch();
        auto *quality=new_page();label("MATERIAL QUALITY",quality,12);
        label("Choose the cost of light.",quality,24);
        auto *levels=new QHBoxLayout;quality->addLayout(levels);
        for(int i=0;i<4;++i){const QString names[]={"High","Balanced","Low","Safe"};button(names[i],levels,[this,i]{auto p=aurora::preferences();p.quality=aurora::Quality(i);aurora::set_preferences(p);notify("Quality updated. Effects may lower to stay responsive.");});}
        glass=new QCheckBox("Enable glass effects");glass->setChecked(p.glass_enabled);quality->addWidget(glass);
        connect(glass,&QCheckBox::toggled,this,[this]{apply();});
        label("High: fine blur. Balanced: cached soft glass. Low: coarse blur. Safe: opaque native controls, no backdrop blur.",quality);
        label("Disabling glass selects an ordinary opaque theme. Cache budget or slow generation can lower the effective quality.",quality,12);
        quality->addStretch();
        toast=new QLabel(this);toast->setWordWrap(true);toast->setMargin(10);toast->setAutoFillBackground(true);toast->hide();
        auto shortcut=[this](const QKeySequence &key,auto action){auto *s=new QShortcut(key,this);connect(s,&QShortcut::activated,this,action);};
        shortcut(QKeySequence(Qt::CTRL|Qt::Key_Comma),[this]{select(3);});
        shortcut(QKeySequence(Qt::CTRL|Qt::Key_L),[this]{select(1);});
        shortcut(QKeySequence(Qt::CTRL|Qt::Key_D),[this]{scheme(aurora::preferences().scheme==aurora::Scheme::midnight?aurora::Scheme::daybreak:aurora::Scheme::midnight);});
        shortcut(QKeySequence(Qt::Key_Escape),[this]{if(page!=0 || !card->isVisible())select(0);else qApp->quit();});
        shortcut(QKeySequence(Qt::CTRL|Qt::Key_Q),[]{qApp->quit();});
        if (runtime) {
            connect(&session_timer,&QTimer::timeout,this,[this]{poll_session();});
            session_timer.start(100);
        }
        if(!last.isEmpty())notify(last);
        QTimer::singleShot(250,this,[this]{
            std::printf("DESKTOP_READY width=%d height=%d theme=%s\n",width(),height(),aurora::theme_json().constData());
            points();
            xos::thread_stats s{};xos::sdk::syscall(xos::sys_thread_stats,reinterpret_cast<xos::u64>(&s));
            std::printf("DESKTOP_SAMPLE pages=%u threads=%u startup_ms=%lld\n",s.process_user_pages,s.threads,(long long)elapsed.elapsed());
        });
    }
};
}
int main(int argc,char **argv) {
    const bool mu1 = argc > 1 && xos::sdk::equal(argv[argc - 1], "--mu1");
    session::client runtime;
    if (mu1) {
        const auto result = runtime.open();
        if (result) {
            std::printf("MU1_DESKTOP_HELLO_FAILED error=%lld\n", static_cast<long long>(result));
            return 1;
        }
        argv[--argc] = nullptr;
    }
    QApplication app(argc,argv);app.setApplicationName(QStringLiteral("Mobius"));aurora::initialize(app);
    desktop window(argc>1?std::atoi(argv[1]):16,argc>2?QString::fromUtf8(argv[2]):QString(),
                   argc>2,mu1 ? &runtime : nullptr);
    window.setGeometry(app.primaryScreen()->geometry());window.showFullScreen();return app.exec();
}
