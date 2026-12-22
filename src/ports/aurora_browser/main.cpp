// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "view.hpp"
#include "../qt6/aurora/aurora.hpp"
#include "../qt6/aurora/style.hpp"
#include "../qt6/aurora/ssg_pipe_provider.hpp"
#include <memory>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QLabel>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QVBoxLayout>
#include <QtGui/QShortcut>
#include <QtCore/QtPlugin>
#include <QtGui/QScreen>
#include <cstdio>
#include <cstdlib>
#include <xos/thread_core.hpp>
#include <QtCore/QJsonDocument>
Q_IMPORT_PLUGIN(QXosIntegrationPlugin)
class Browser final:public aurora::canvas {
    browser::HtmlView *view;
    xos::u64 service_pid_=0;
    QString pipe_instance;bool pipe_text=false;
    std::unique_ptr<aurora::pipe_provider> pipe_provider;
#ifdef XOS_SSG_TEST_ORACLE
    quint64 oracle_capture=0;
    void log_test_structure_oracle(const char *phase){
        if(!pipe_text)return;
        auto reference=view->test_structure_reference();
        reference["phase"]=QString::fromLatin1(phase);
        reference["sourceInstance"]=pipe_instance;
        reference["providerPid"]=QString::number(xos::sdk::pid());
        const auto payload=QJsonDocument(reference).toJson(QJsonDocument::Compact);
        const auto encoded=payload.toBase64();const auto capture=++oracle_capture;
        std::printf("SSG_ORACLE_BEGIN %llu %lld %lld\n",(unsigned long long)capture,
                    (long long)payload.size(),(long long)encoded.size());
        for(qsizetype offset=0;offset<encoded.size();offset+=192)
            std::printf("SSG_ORACLE_PART %llu %lld %s\n",(unsigned long long)capture,
                        (long long)offset,encoded.mid(offset,192).constData());
        std::printf("SSG_ORACLE_END %llu\n",(unsigned long long)capture);
        std::fflush(stdout);
    }
#endif
    quint64 previous_scene=0;
    QString previous_epoch;
    void dump_scene(){
        // The legacy local probe must not expand a prewired consumer's scope.
        if(!pipe_instance.isEmpty() && !pipe_text){std::printf("SSG_BROWSER_PROBE DENIED\n");return;}
        view->allow_scene_observation(true);const auto snapshot=view->scene_snapshot("content");
        std::printf("SSG_BROWSER_SNAPSHOT %s\n",QJsonDocument(snapshot).toJson(QJsonDocument::Compact).constData());
        std::printf("SSG_BROWSER_DIFF %s\n",QJsonDocument(view->scene_diff(previous_scene,previous_epoch)).toJson(QJsonDocument::Compact).constData());
        previous_scene=snapshot["sceneVersion"].toString().toULongLong();previous_epoch=snapshot["sourceEpoch"].toString();}
    QLineEdit *address;
    QLabel *status,*title;
    aurora::button *back,*forward;
    QStringList history;int index=-1;
    struct Tab{QStringList history;int index=-1,scroll=0;};
    Tab states[4];int active=0;QTabBar *tabbar;bool switching=false;
    void switchTab(int target){if(switching||target==active||target<0||target>3)return;
        const int previous=active;const auto old_history=history;const int old_index=index;
        states[active]={history,index,view->verticalScrollBar()->value()};
        active=target;history=states[active].history;index=states[active].index;
        const bool loaded=index<0?navigate("file:/web/start.html"):navigate(browser::display_location(history[index]),false);
        if(!loaded){active=previous;history=old_history;index=old_index;switching=true;tabbar->setCurrentIndex(previous);switching=false;updateButtons();return;}
        if(states[active].index>=0)view->verticalScrollBar()->setValue(states[active].scroll);
        std::printf("BROWSER_TAB active=%d history=%d\n",active,int(history.size()));}

    QStringList bookmarks;
    QWidget *bookmarkRow;
    void message(QString text){status->setText(text);std::printf("BROWSER_STATUS %s\n",text.toUtf8().constData());}
    void updateButtons(){back->setEnabled(index>0);forward->setEnabled(index+1<history.size());}
    bool navigate(QString url,bool record=true){
        QString path=browser::resolve_location(url,view->current().isEmpty()?QStringLiteral("/web/start.html"):view->current());
        if(path.isEmpty()||(browser::remote(path)&&!service_pid_)){
            message(service_pid_?"Blocked: use local /web pages or numeric IPv4 HTTP":"Blocked: local /web pages only; HTTP needs --network-service-pid");
            if(view->current().size())address->setText(browser::display_location(view->current()));return false;}
        QString error, candidate_title;message(browser::remote(path)?"Loading network page...":"Loading local page...");
        auto *candidate=new browser::HtmlView(this,service_pid_);
        candidate->resize(view->size());
        candidate->titleChanged=[&candidate_title](QString text){candidate_title=text;};
        if(!candidate->load(path,error)){delete candidate;if(view->current().size())address->setText(browser::display_location(view->current()));message("Page error: "+error);return false;}
        path=candidate->current();
        if(!pipe_instance.isEmpty())candidate->allow_scene_observation(pipe_text);
        candidate->navigate=[this](QString target){navigate(target);};
        candidate->titleChanged=[this](QString text){title->setText(text+" · ClarkE");};
        candidate->setObjectName("page");
        auto *old=view;view=candidate;
        auto *item=layout()->replaceWidget(old,view);delete item;old->navigate={};old->titleChanged={};old->hide();view->show();old->deleteLater();
        title->setText(candidate_title+" · ClarkE");address->setText(browser::display_location(path));
        if(record){while(history.size()>index+1)history.removeLast();history.append(path);if(history.size()>16)history.removeFirst();index=history.size()-1;}
        tabbar->setTabText(active,title->text().section(" ·",0,0).left(19));updateButtons();
        if (browser::secure_location(path)) {
            message("HTTPS page · liteHTML 0.9 · JavaScript off · verified TLS");
        } else {
            message(browser::remote(path)?"HTTP page · liteHTML 0.9 · JavaScript off · plain HTTP":"Local page · liteHTML 0.9 · JavaScript off");
        }
        view->setFocus();
        QTimer::singleShot(100,this,[this]{view->log_anchor_point();xos::thread_stats stats{};xos::sdk::syscall(xos::sys_thread_stats,reinterpret_cast<xos::u64>(&stats));std::printf("BROWSER_SAMPLE pages=%u threads=%u tab=%d scroll=%d\n",stats.process_user_pages,stats.threads,active,view->verticalScrollBar()->value());});
        return true;
    }
    void travel(int delta){const int target=index+delta;if(target<0||target>=history.size())return;if(navigate(browser::display_location(history[target]),false))index=target;updateButtons();}
    void point(const char *name,QWidget *w){auto p=w->mapToGlobal(w->rect().center());std::printf("BROWSER_POINT %s=%d,%d\n",name,p.x(),p.y());}
public:
    Browser(QString initial={},QString instance={},bool text_scope=false,xos::u64 service_pid=0):service_pid_(service_pid),pipe_instance(std::move(instance)),pipe_text(text_scope){setWindowTitle("ClarkE");resize(800,600);
        auto *layout=new QVBoxLayout(this);layout->setContentsMargins(32,30,32,26);layout->setSpacing(10);
        auto *tabs=new QHBoxLayout;title=new QLabel("ClarkE / Start");title->setStyleSheet("color:#eef5ff;font-size:16px;font-weight:600;");tabs->addWidget(title,1);
        auto *newTab=new QLabel(service_pid_?"CONTROLLED NETWORK":"LOCAL PREVIEW");newTab->setStyleSheet("color:#91cfdc;font-size:11px;");tabs->addWidget(newTab);
        auto *exit=new aurora::button("Close");exit->setFixedSize(64,34);tabs->addWidget(exit);connect(exit,&QPushButton::clicked,qApp,&QApplication::quit);layout->addLayout(tabs);
        auto *tabrow=new QHBoxLayout;tabbar=new QTabBar;tabbar->setExpanding(false);tabbar->setDrawBase(false);tabbar->setStyleSheet("QTabBar::tab { background:#233751; color:#b9cfe7; padding:7px 17px; margin-right:5px; border:1px solid #456381; border-radius:10px; } QTabBar::tab:selected { background:#46617e; color:white; }");tabbar->addTab("Start");tabrow->addWidget(tabbar);auto *add=new aurora::button("+");add->setFixedSize(32,30);tabrow->addWidget(add);tabrow->addStretch();layout->addLayout(tabrow);
        connect(tabbar,&QTabBar::currentChanged,this,[this](int target){switchTab(target);});connect(add,&QPushButton::clicked,this,[this]{if(tabbar->count()>=4){message("Tab limit: 4");return;}switching=true;int n=tabbar->addTab("New page");switching=false;tabbar->setCurrentIndex(n);});
        auto *toolbar=new aurora::panel(this,23);auto *tools=new QHBoxLayout(toolbar);tools->setContentsMargins(10,8,10,8);tools->setSpacing(7);
        back=new aurora::button("‹");forward=new aurora::button("›");auto *reload=new aurora::button("↻");auto *home=new aurora::button("Home");
        for(auto *button:{back,forward,reload}){button->setFixedSize(36,34);tools->addWidget(button);}home->setFixedWidth(58);tools->addWidget(home);
        address=new QLineEdit;address->setMinimumHeight(34);address->setPlaceholderText(service_pid_?"file:/web/start.html or http://10.0.2.2/":"file:/web/start.html");tools->addWidget(address,1);auto *go=new aurora::button("Go",true);go->setFixedWidth(45);tools->addWidget(go);layout->addWidget(toolbar);
        bookmarkRow=new QWidget;auto *marks=new QHBoxLayout(bookmarkRow);marks->setContentsMargins(0,0,0,0);marks->setSpacing(8);
        for(const auto &entry:{qMakePair(QString("Start"),QString("/web/start.html")),qMakePair(QString("Reading"),QString("/web/reading.html")),qMakePair(QString("CSS garden"),QString("/web/garden.html"))}){auto *button=new aurora::button(entry.first);button->setMinimumHeight(28);marks->addWidget(button);connect(button,&QPushButton::clicked,this,[this,entry]{navigate(browser::display_location(entry.second));});}
        auto *sessionRow=new QWidget;auto *sessionMarks=new QHBoxLayout(sessionRow);sessionMarks->setContentsMargins(0,0,0,0);sessionMarks->setSpacing(8);sessionMarks->addStretch();sessionRow->hide();auto *bookmark=new aurora::button("+ Bookmark");marks->addWidget(bookmark);marks->addStretch();connect(bookmark,&QPushButton::clicked,this,[this,sessionMarks,sessionRow]{if(index<0||bookmarks.contains(history[index]))return;if(bookmarks.size()>=4){message("Session bookmark limit: 4");return;}auto path=history[index];bookmarks.append(path);auto *button=new aurora::button(path.section('/',-1).left(10));button->setFixedWidth(116);sessionMarks->insertWidget(sessionMarks->count()-1,button);sessionRow->show();std::printf("BROWSER_BOOKMARK_ADDED path=%s count=%lld\n",path.toUtf8().constData(),(long long)bookmarks.size());connect(button,&QPushButton::clicked,this,[this,path]{navigate(browser::display_location(path));});message("Bookmark added for this session");});layout->addWidget(bookmarkRow);layout->addWidget(sessionRow);
        view=new browser::HtmlView(this,service_pid_);view->setObjectName("page");layout->addWidget(view,1);
        status=new QLabel;status->setStyleSheet("color:#c0d0e5;font-size:10px;");status->setMinimumHeight(20);layout->addWidget(status);
        connect(back,&QPushButton::clicked,this,[this]{travel(-1);});connect(forward,&QPushButton::clicked,this,[this]{travel(1);});connect(reload,&QPushButton::clicked,this,[this]{if(index>=0)navigate(browser::display_location(history[index]),false);});connect(home,&QPushButton::clicked,this,[this]{navigate("file:/web/start.html");});connect(go,&QPushButton::clicked,this,[this]{navigate(address->text());});connect(address,&QLineEdit::returnPressed,this,[this]{navigate(address->text());});
        view->navigate=[this](QString path){navigate(path);};view->titleChanged=[this](QString text){title->setText(text+" · ClarkE");};
        auto *newTabKey=new QShortcut(QKeySequence("Ctrl+T"),this);connect(newTabKey,&QShortcut::activated,add,&QPushButton::click);auto *cycleTab=new QShortcut(QKeySequence("Ctrl+Tab"),this);connect(cycleTab,&QShortcut::activated,this,[this]{tabbar->setCurrentIndex((active+1)%tabbar->count());});
        auto *focus=new QShortcut(QKeySequence("Ctrl+L"),this);connect(focus,&QShortcut::activated,this,[this]{address->setFocus();address->selectAll();});
        auto *previous=new QShortcut(QKeySequence("Alt+Left"),this);connect(previous,&QShortcut::activated,this,[this]{travel(-1);});auto *next=new QShortcut(QKeySequence("Alt+Right"),this);connect(next,&QShortcut::activated,this,[this]{travel(1);});auto *refresh=new QShortcut(QKeySequence("Ctrl+R"),this);connect(refresh,&QShortcut::activated,this,[this]{if(index>=0)navigate(browser::display_location(history[index]),false);});auto *quit=new QShortcut(QKeySequence(Qt::Key_Escape),this);connect(quit,&QShortcut::activated,qApp,&QApplication::quit);
        if(qApp->arguments().contains("--ssg-probe")){
            auto *ssg=new QShortcut(QKeySequence(Qt::CTRL|Qt::Key_I),this);
            connect(ssg,&QShortcut::activated,this,[this]{dump_scene();});
        }
#ifdef XOS_SSG_TEST_ORACLE
        // Owner-side control in the separately built synthetic test Browser.
        // Disable its diagnostic oracle along with observation to avoid leaking
        // document content after the owner revokes access.
        auto *revoke=new QShortcut(QKeySequence(Qt::CTRL|Qt::Key_9),this);
        connect(revoke,&QShortcut::activated,this,[this]{view->allow_scene_observation(false);pipe_text=false;std::printf("SSG_TEST_BROWSER_REVOKED\n");});
#endif
        QTimer::singleShot(0,this,[this,bookmark,initial]{
            navigate(initial.isEmpty()?QStringLiteral("/web/start.html"):initial);
            if(!pipe_instance.isEmpty()){
                pipe_provider=std::make_unique<aurora::pipe_provider>(pipe_instance,
                    [this](bool visible,const QString &role,unsigned limit){return view->scene_snapshot(role,visible,limit);},
                    [this](quint64 version,const QString &epoch){return view->scene_diff(version,epoch);},
                    [this](const QJsonObject &request){
#ifdef XOS_SSG_TEST_ORACLE
                        if(request.value("op")=="snapshot_begin")log_test_structure_oracle("before");
#endif
                        auto result=view->scene_page(request);
#ifdef XOS_SSG_TEST_ORACLE
                        if(result.value("status")=="OK" && result.value("complete").toBool())
                            log_test_structure_oracle("after");
#endif
                        return result;
                    });
                pipe_provider->start();
                std::printf("SSG_PROVIDER_READY pid=%llu instance=%s text=%d kind=browser\n",(unsigned long long)xos::sdk::pid(),pipe_instance.toUtf8().constData(),int(pipe_text));
            }
            point("address",address);point("back",back);point("forward",forward);point("page",view);point("tabs",tabbar);point("bookmark",bookmark);std::printf("BROWSER_READY engine=litehtml-0.9 local_only=%u javascript=0 network_service=%llu\n",service_pid_?0u:1u,static_cast<unsigned long long>(service_pid_));});
    }
};
static void ipc_qt_message(QtMsgType,const QMessageLogContext &,const QString &message){std::printf("QT_MESSAGE %s\n",message.toUtf8().constData());}
static bool parse_service_pid(const char* value, xos::u64& parsed) {
    if (!value || !*value) return false;
    xos::u64 pid = 0;
    for (; *value; ++value) {
        if (*value < '0' || *value > '9') return false;
        const auto digit = static_cast<xos::u64>(*value - '0');
        if (pid > (~xos::u64{0} - digit) / 10) return false;
        pid = pid * 10 + digit;
    }
    parsed = pid;
    return pid != 0;
}

int main(int argc,char **argv){
    QString instance,initial;bool text_scope=false;xos::u64 service_pid=0;
    bool use_shell_network = false;
    for(int i=1;i<argc;++i){const QByteArray arg(argv[i]);
        if(arg=="--ssg-ipc-provider" && i+1<argc)instance=QString::fromLatin1(argv[++i]);
        else if(arg=="--ssg-ipc-text")text_scope=true;
        else if (arg == "--network") {
            if (use_shell_network || service_pid) return 2;
            use_shell_network = true;
        } else if (arg == "--network-service-pid") {
            if (use_shell_network || service_pid || i + 1 >= argc || !parse_service_pid(argv[++i], service_pid))
                return 2;
        } else if(!arg.startsWith('-') && initial.isEmpty())initial=QString::fromUtf8(arg);
    }
    if (use_shell_network && !parse_service_pid(std::getenv(xos::net2::service_pid_variable), service_pid)) {
        std::fputs("ClarkE: network binding unavailable in this shell\n", stderr);
        return 2;
    }
    if(!instance.isEmpty()){
        if(instance.size()!=32 || xos::sdk::syscall(xos::sys_process_stdio,0,0)!=0 || xos::sdk::syscall(xos::sys_process_stdio,0,2)!=0)return 2;
        for(const auto c:instance)if(!((c>='0' && c<='9') || (c>='a' && c<='f')))return 2;
        qInstallMessageHandler(ipc_qt_message);
    }
    QApplication app(argc,argv);app.setApplicationName(QStringLiteral("ClarkE"));aurora::initialize(app);
#ifdef XOS_SSG_TEST_ORACLE
    const bool hidden=app.arguments().contains("--ssg-hidden-test");
    if(hidden)app.setQuitOnLastWindowClosed(false);
#else
    const bool hidden=false;
#endif
    Browser browser(initial,instance,text_scope,service_pid);
    if(!hidden)browser.show();
    else std::printf("SSG_TEST_BROWSER_HIDDEN no_surface=1 no_input=1\n");
    return app.exec();
}
