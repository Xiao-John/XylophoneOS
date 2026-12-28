// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "safe_file.hpp"
#include "../aurora/aurora.hpp"
#include "../aurora/style.hpp"
#ifdef XOS_SESSION_APPEARANCE
#include "../aurora/session_appearance.hpp"
#endif
#ifdef XOS_RESIDENT_APP
#include "../aurora/resident_window.hpp"
#include "file_picker.hpp"
#include <utility>
#endif
#include "../aurora/ssg.hpp"
#include "../aurora/ssg_pipe_provider.hpp"
#include <QtCore/QJsonDocument>
#include <memory>
#include <QtWidgets/QApplication>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QLabel>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QStyleFactory>
#include <QtGui/QCloseEvent>
#include <QtGui/QShortcut>
#include <QtGui/QScreen>
#include <QtGui/QTextDocument>
#include <QtGui/QTextBlock>
#include <QtGui/QSyntaxHighlighter>
#include <QtGui/QKeyEvent>
#include <QtWidgets/QScrollBar>
#include <QtCore/QTimer>
#include <QtCore/QtPlugin>
#ifdef XOS_SSG_TEST_CONTROLS
#include <QtCore/QCryptographicHash>
#endif
#include <xos/thread_core.hpp>
#include <cstdio>
Q_IMPORT_PLUGIN(QXosIntegrationPlugin)
class note_highlight final : public QSyntaxHighlighter {
    bool light_page = false;
    void highlightBlock(const QString &line) override {
        QTextCharFormat f;
        if(currentBlock().blockNumber()==0 && !line.isEmpty()) {f.setForeground(light_page?QColor(17,40,68):QColor(235,239,250));f.setProperty(QTextFormat::FontPixelSize,22);f.setFontWeight(QFont::DemiBold);setFormat(0,line.size(),f);}
        if(line.startsWith('#')) {f.setForeground(light_page?QColor(84,64,154):QColor(183,169,241));f.setProperty(QTextFormat::FontPixelSize,16);f.setFontWeight(QFont::Medium);setFormat(0,line.size(),f);}
    }
public:explicit note_highlight(QTextDocument *doc):QSyntaxHighlighter(doc){}
    void set_light_page(bool value) { light_page=value; rehighlight(); }
};
class editor final : public aurora::canvas {
    std::unique_ptr<aurora::qt_scene> scene;
    std::unique_ptr<aurora::pipe_provider> pipe_provider;
    quint64 previous_scene=0;
    QString previous_epoch;
    void dump_scene(){if(!scene)return;const auto snapshot=scene->snapshot(false,"document");
        std::printf("SSG_NOTES_SNAPSHOT %s\n",QJsonDocument(snapshot).toJson(QJsonDocument::Compact).constData());
        std::printf("SSG_NOTES_DIFF %s\n",QJsonDocument(scene->diff(previous_scene,previous_epoch)).toJson(QJsonDocument::Compact).constData());
        previous_scene=snapshot["sceneVersion"].toString().toULongLong();previous_epoch=snapshot["sourceEpoch"].toString();}
    QLineEdit *path;
    QPlainTextEdit *text;
    QLabel *status,*fileTitle,*sideFile,*position;
    QWidget *confirmation;
#ifdef XOS_RESIDENT_APP
    aurora::resident_window *resident = nullptr;
    xos_editor::picker::file_picker* picker = nullptr;
    xos_editor::picker::selection loaded_file, pending_file;
    QWidget *document_toolbar, *document_paper;
    QPushButton *browse, *save_as;
#endif
    QPushButton *saveButton,*exitButton,*discardButton,*cancelButton;
    QByteArray original;
    QString loadedPath;
    bool loading=false, bom=false, crlf=false, uncertain=false;
    enum class Pending { None, Open, Quit } pending=Pending::None;
    QByteArray encode() const {
        auto bytes=text->toPlainText().toUtf8();
        if(crlf) bytes.replace("\n","\r\n");
        if(bom) bytes.prepend("\xef\xbb\xbf");
        return bytes;
    }
    void logPoint(const char *name,QWidget *w) {const auto p=w->mapToGlobal(w->rect().center());std::printf("EDITOR_POINT %s=%d,%d\n",name,p.x(),p.y());}
    void fileLabel(const QString &file) {
        const auto name=file.section('/',-1);
        sideFile->setText(sideFile->fontMetrics().elidedText(name,Qt::ElideMiddle,140));
        fileTitle->setText(fileTitle->fontMetrics().elidedText("LOCAL / "+name.toUpper(),Qt::ElideMiddle,460));
    }
    void message(const QString &s) {status->setText(s);std::printf("EDITOR_STATUS %s\n",s.toUtf8().constData());}
#ifdef XOS_RESIDENT_APP
    void show_picker(bool saving) {
        if (pending != Pending::None || picker->isVisible()) return;
        if (saving && uncertain) {
            message("Save blocked: prior commit outcome unknown; recover first");
            return;
        }
        document_toolbar->hide();
        document_paper->hide();
        browse->setEnabled(false);
        save_as->setEnabled(false);
        picker->begin(saving, loadedPath.section('/', -1));
    }
    void hide_picker() {
        picker->hide();
        document_toolbar->show();
        document_paper->show();
        browse->setEnabled(true);
        save_as->setEnabled(true);
        text->setFocus();
    }
    void cancel_picker() {
        hide_picker();
        std::printf("EDITOR_PICKER_CANCEL\n");
    }
    void accept_file(xos_editor::picker::selection chosen) {
        if (!picker->saving()) {
            hide_picker();
            pending_file = std::move(chosen);
            request(Pending::Open);
            return;
        }
        const auto bytes = encode();
        const auto result = xos_editor::picker::save_copy(chosen, bytes);
        if (!result.saved && !result.unknown) {
            picker->show_error(result.message);
            return;
        }
        hide_picker();
        uncertain = result.unknown;
        message(result.message);
        if (!result.saved) return;
        loaded_file = std::move(chosen);
        loadedPath = loaded_file.path();
        path->setText(loadedPath);
        fileLabel(loadedPath);
        original = bytes;
        text->document()->setModified(false);
        std::printf("EDITOR_SAVE_AS_OK bytes=%lld\n", (long long)bytes.size());
    }
#endif
    void openFile() {
        QByteArray bytes;QString error;
        QString source = path->text();
#ifdef XOS_RESIDENT_APP
        const auto selected = std::exchange(pending_file, {});
        if (selected.inode) {
            source = selected.path();
            error = xos_editor::picker::read_selected(selected, bytes);
            if (!error.isEmpty()) { message("Open failed: " + error); return; }
        } else
#endif
        if(!xos_editor::read(source,bytes,error)) {message("Open failed: "+error);return;}
        auto payload=bytes;const bool hasBom=payload.startsWith("\xef\xbb\xbf");
        if(hasBom) payload.remove(0,3);
        const auto decoded=QString::fromUtf8(payload);
        if(decoded.toUtf8()!=payload || payload.contains('\0')) {message("Open refused: requires valid UTF-8 text without NUL");return;}
        auto normalized=decoded;normalized.replace("\r\n","\n");
        if(normalized.contains('\r')) {message("Open refused: mixed/bare CR newline format");return;}
        const bool windows=payload.contains("\r\n");
        if(windows && payload.count('\n')!=payload.count("\r\n")){message("Open refused: mixed newline format");return;}
        // QTextDocument normalizes some Unicode separators; reject loss before loading.
        QTextDocument check;check.setPlainText(normalized);
        if(check.toPlainText()!=normalized){message("Open refused: unsupported Unicode paragraph separators");return;}
#ifdef XOS_RESIDENT_APP
        loaded_file = selected;
        if (selected.inode) path->setText(source);
#endif
        fileLabel(source);
        loading=true;bom=hasBom;crlf=windows;original=bytes;loadedPath=source;
        text->setPlainText(normalized);text->document()->setModified(false);loading=false;uncertain=false;
        message(QString("Opened %1 bytes; UTF-8%2%3").arg(bytes.size()).arg(bom?" BOM":"").arg(crlf?" CRLF":" LF"));
        std::printf("EDITOR_OPEN_OK bytes=%lld\n",(long long)bytes.size());text->setFocus();
    }
    bool saveFile(const QString &target) {
        if(uncertain){message("Save blocked: prior commit outcome unknown; recover first");return false;}
        const auto bytes=encode();
        // Detect changes since load before replacing an existing file. This is a
        // consumer check, not a filesystem CAS or a concurrent-writer guarantee.
        if(target==loadedPath) {
            QByteArray current;QString error;
            bool ok = false;
#ifdef XOS_RESIDENT_APP
            if (loaded_file.inode) ok = xos_editor::picker::read_selected(loaded_file, current).isEmpty();
            else
#endif
            ok = xos_editor::read(loadedPath, current, error);
            if(!ok || current!=original){message("Save refused: file changed or cannot be read; keep buffer");return false;}
        }
        const auto result=xos_editor::save(target,bytes);
#ifdef XOS_RESIDENT_APP
        if (result.saved && loaded_file.inode) {
            if (target != loadedPath) loaded_file = {};
            else if (!xos_editor::picker::rebind(loaded_file, bytes)) {
                uncertain = true;
                message("Save outcome unknown. Check the file before retrying.");
                return false;
            }
        }
#endif
        uncertain=result.unknown;message(result.message);
        if(result.saved){fileLabel(target);original=bytes;loadedPath=target;text->document()->setModified(false);}
        return result.saved;
    }
    void request(Pending action) {
#ifdef XOS_RESIDENT_APP
        if (picker->isVisible()) cancel_picker();
        if (action != Pending::Open) pending_file = {};
#endif
        if(text->document()->isModified() || uncertain) {
            pending=action;confirmation->show();
            QTimer::singleShot(0,this,[this]{logPoint("discard",discardButton);logPoint("cancel",cancelButton);});message("Unsaved changes: Save and continue, Discard, or Cancel");
            std::printf("EDITOR_UNSAVED_GUARD\n");
        } else perform(action);
    }
    void perform(Pending action) {
        confirmation->hide();pending=Pending::None;
        if(action==Pending::Open) openFile();
        else if(action==Pending::Quit){
            text->document()->setModified(false);
#ifdef XOS_RESIDENT_APP
            if(resident) resident->finish_close();
#endif
            QApplication::quit();
        }
    }
protected:
    bool eventFilter(QObject *o,QEvent *e) override {
        if(o==text && e->type()==QEvent::KeyPress) {const auto *key=static_cast<QKeyEvent*>(e);
            std::printf("EDITOR_KEY key=%d latency_ns=%llu\n",key->key(),(unsigned long long)(xos::thread::clock()-xos::u64(key->timestamp())*1000000));}
        return aurora::canvas::eventFilter(o,e);
    }
    void closeEvent(QCloseEvent *event) override {event->ignore();request(Pending::Quit);}
public:
    explicit editor(QString initial,bool ssg_probe=false,QString pipe_instance={},bool pipe_text=false) {
        setWindowTitle("Xylophone Notes — Aurora Glass");
        setStyleSheet("QLabel { color: #becce2; background: transparent; } QLineEdit { background: rgba(9,20,40,120); color: #e0eafa; border: 1px solid rgba(180,207,243,35); border-radius: 10px; padding: 6px 10px; selection-background-color: #536eb7; } QLineEdit:focus { border-color: #8abddf; } QPlainTextEdit { color: #dce4f3; background: transparent; border: 0; selection-background-color: #4a5e9d; selection-color: #ffffff; } QScrollBar:vertical { background: transparent; width: 7px; margin: 6px 0; } QScrollBar::handle:vertical { background: #52627e; border-radius: 3px; min-height: 28px; } QScrollBar::handle:vertical:hover { background: #8299bf; } QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical { height: 0px; } QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical { background: transparent; } QScrollBar:horizontal { background: transparent; height: 7px; } QScrollBar::handle:horizontal { background: #52627e; min-width: 28px; border-radius: 3px; } QScrollBar::add-line:horizontal,QScrollBar::sub-line:horizontal { width: 0; }");
        auto *shell=new QHBoxLayout(this);shell->setContentsMargins(32,32,32,32);shell->setSpacing(32);
        auto *sidebar=new QWidget(this);sidebar->setFixedWidth(156);auto *nav=new QVBoxLayout(sidebar);nav->setContentsMargins(0,0,0,0);nav->setSpacing(14);
        nav->addWidget(new aurora::brand);
#ifndef XOS_RESIDENT_APP
        nav->addSpacing(14);
#endif
        auto caption=[&](QString title){auto *l=new QLabel(title);l->setStyleSheet("color: #9caecb; font-size: 10px; letter-spacing: 1px; padding: 5px 8px;");return l;};
        nav->addWidget(caption("WORKSPACE"));auto *current=new aurora::button("Current note",true);current->setFixedHeight(42);nav->addWidget(current);
#ifdef XOS_RESIDENT_APP
        current->setFixedHeight(34);
        browse = new aurora::button("Browse…");
        save_as = new aurora::button("Save as…");
        browse->setObjectName("browse");
        save_as->setObjectName("save_as");
        nav->addWidget(browse);
        nav->addWidget(save_as);
#endif
        nav->addSpacing(6);nav->addWidget(caption("LOCAL FILE"));sideFile=new QLabel("Untitled");sideFile->setTextFormat(Qt::PlainText);sideFile->setStyleSheet("color: #d4e1f4; font-size: 12px; padding: 0 8px;");sideFile->setWordWrap(true);nav->addWidget(sideFile);
        auto *local=new QLabel("UTF-8 document");local->setStyleSheet("color: #8fa9c6; font-size: 10px; padding: 0 8px;");nav->addWidget(local);
#ifndef XOS_RESIDENT_APP
        nav->addSpacing(12);
#endif
        nav->addWidget(caption("QUICK KEYS"));auto *keys=new QLabel("Save                 Ctrl S\n\nOpen path       Ctrl O\n\nExit                      Esc");keys->setStyleSheet("font-size: 11px; color: #b3c3dc; padding: 0 8px;");nav->addWidget(keys);nav->addStretch();
#ifdef XOS_RESIDENT_APP
        keys->setText("Save               Ctrl S\nOpen path      Ctrl O\nBrowse   Ctrl Shift O\nSave as   Ctrl Shift S");
        nav->setSpacing(4);
#else
        nav->addWidget(caption("AURORA GLASS"));
        auto *motto=new QLabel("A little more imagination.");motto->setStyleSheet("color: #8fa9c6; font-size: 10px; padding: 0 8px;");nav->addWidget(motto);
#endif
        shell->addWidget(sidebar);
        auto *column=new QVBoxLayout;column->setContentsMargins(0,0,0,0);column->setSpacing(18);shell->addLayout(column,1);
        auto *toolbar=new aurora::panel(this,20);toolbar->setFixedHeight(54);auto *top=new QHBoxLayout(toolbar);top->setContentsMargins(10,8,10,8);top->setSpacing(8);
        path=new QLineEdit(initial);path->setObjectName("path");path->setMinimumWidth(100);path->setContextMenuPolicy(Qt::NoContextMenu);path->setPlaceholderText("/path/to/note.txt");path->setStyleSheet("font-size: 12px;");
        auto *open=new aurora::button("Open");open->setFixedWidth(54);auto *save=new aurora::button("Save",true);save->setFixedWidth(70);auto *quit=new aurora::button("Exit");quit->setFixedWidth(44);
        saveButton=save;exitButton=quit;top->addWidget(path,1);top->addWidget(open);top->addWidget(save);top->addWidget(quit);column->addWidget(toolbar);
        auto *paper=new aurora::panel(this,28,true);auto *body=new QVBoxLayout(paper);body->setContentsMargins(22,20,18,15);body->setSpacing(12);column->addWidget(paper,1);
        fileTitle=new QLabel("NEW DOCUMENT");fileTitle->setTextFormat(Qt::PlainText);fileTitle->setStyleSheet("color: #94a8c7; font-size: 10px; letter-spacing: 1px;");body->addWidget(fileTitle);
        text=new QPlainTextEdit; text->setObjectName("document");text->setContextMenuPolicy(Qt::NoContextMenu);text->setFrameShape(QFrame::NoFrame);text->setCursorWidth(1);text->setLineWrapMode(QPlainTextEdit::NoWrap);
        // Qt records the root frame's margin change as an undoable edit.
        // Establish the empty document baseline before loading any user data.
        text->document()->setDocumentMargin(0);
        text->document()->clearUndoRedoStacks();
        text->document()->setModified(false);
        [[maybe_unused]] auto *highlight=new note_highlight(text->document());body->addWidget(text,1);
#ifdef XOS_RESIDENT_APP
        document_toolbar = toolbar;
        document_paper = paper;
        picker = new xos_editor::picker::file_picker(this,
            [this](auto file) { accept_file(std::move(file)); }, [this] { cancel_picker(); });
        column->addWidget(picker, 1);
        connect(current, &QPushButton::clicked, this, [this] {
            if (picker->isVisible()) cancel_picker();
            else text->setFocus();
        });
        connect(browse, &QPushButton::clicked, this, [this] { show_picker(false); });
        connect(save_as, &QPushButton::clicked, this, [this] { show_picker(true); });
#else
        connect(current,&QPushButton::clicked,text,[this]{text->setFocus();});
#endif
        confirmation=new QWidget(this);auto *confirm=new QHBoxLayout(confirmation);confirm->setContentsMargins(0,0,0,0);confirm->setSpacing(6);
        auto *keep=new aurora::button("Save and continue",true);auto *discard=new aurora::button("Discard");auto *cancel=new aurora::button("Cancel");
        discardButton=discard;cancelButton=cancel;confirm->addWidget(keep);confirm->addWidget(discard);confirm->addWidget(cancel);body->addWidget(confirmation);confirmation->hide();
        position=new QLabel("Ln 1, Col 1 · UTF-8");position->setStyleSheet("color: #8fa6c7; font-size: 10px;");body->addWidget(position);
        status=new QLabel("New document · Local files only");status->setTextFormat(Qt::PlainText);status->setStyleSheet("color: #a8c7c6; font-size: 10px;");status->setWordWrap(true);body->addWidget(status);
#ifdef XOS_SESSION_APPEARANCE
        new aurora::session_appearance(this,[this,paper,highlight,discard,cancel](bool daybreak){
            paper->set_light_page(daybreak);
            discard->set_light_page(daybreak);
            cancel->set_light_page(daybreak);
            fileTitle->setStyleSheet(QString("color:%1;font-size:10px;letter-spacing:1px;")
                .arg(daybreak?"#365575":"#94a8c7"));
            position->setStyleSheet(QString("color:%1;font-size:10px;").arg(daybreak?"#3b587b":"#8fa6c7"));
            status->setStyleSheet(QString("color:%1;font-size:10px;").arg(daybreak?"#245963":"#a8c7c6"));
            text->setStyleSheet(daybreak ? "QPlainTextEdit{color:#152d48;selection-background-color:#345aa2;}" : "");
            const QSignalBlocker block(text);
            highlight->set_light_page(daybreak);
            std::printf("EDITOR_APPEARANCE scheme=%d modified=%d\n",int(daybreak),int(text->document()->isModified()));
        });
#endif
        connect(text,&QPlainTextEdit::cursorPositionChanged,this,[this]{const auto c=text->textCursor();position->setText(QString("Ln %1, Col %2  ·  %3 characters  ·  UTF-8%4").arg(c.blockNumber()+1).arg(c.positionInBlock()+1).arg(text->document()->characterCount()-1).arg(crlf?" CRLF":" LF"));});
        auto open_path = [this] {
#ifdef XOS_RESIDENT_APP
            pending_file = {};
#endif
            request(Pending::Open);
        };
        connect(open,&QPushButton::clicked,this,open_path);
        connect(save,&QPushButton::clicked,this,[this]{saveFile(path->text());});
        connect(quit,&QPushButton::clicked,this,[this]{request(Pending::Quit);});
        connect(keep,&QPushButton::clicked,this,[this]{
            // During Open, the path field names the next document, not the save target.
            const auto target=pending==Pending::Open?loadedPath:path->text();
            if(pending==Pending::Open && target.isEmpty()){message("Cancel and save the new document before opening another path");return;}
            if(saveFile(target))perform(pending);
        });
        connect(discard,&QPushButton::clicked,this,[this]{perform(pending);});
        connect(cancel,&QPushButton::clicked,this,[this]{
#ifdef XOS_RESIDENT_APP
            pending_file = {};
            if(resident && pending==Pending::Quit) resident->finish_close(true);
#endif
            pending=Pending::None;confirmation->hide();text->setFocus();
            if (uncertain) message("Save outcome unknown. Recover the file before saving again.");
            else if (text->document()->isModified()) message("Modified — not saved");
            else message("Editing resumed");
        });
        auto shortcut=[this](QKeySequence seq,auto callback){auto *s=new QShortcut(seq,this);connect(s,&QShortcut::activated,this,callback);};
#ifdef XOS_RESIDENT_APP
        shortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O), [this] { show_picker(false); });
        shortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S), [this] { show_picker(true); });
#endif
        shortcut(QKeySequence(Qt::CTRL|Qt::Key_S),[this]{if (path->isVisible()) saveFile(path->text());});
        shortcut(QKeySequence(Qt::CTRL|Qt::Key_O),[this]{if (path->isVisible()) { path->setFocus();path->selectAll(); }});
        shortcut(QKeySequence(Qt::Key_Escape),[this]{
#ifdef XOS_RESIDENT_APP
            if (picker->isVisible()) { cancel_picker(); return; }
#endif
            request(Pending::Quit);
        });
        connect(path,&QLineEdit::returnPressed,this,open_path);
        connect(text,&QPlainTextEdit::textChanged,this,[this]{
            // IME preedit and layout changes can repaint a clean document.
            // Report changes only once Qt has recorded an actual edit.
            if (loading || !text->document()->isModified()) return;
            if (!uncertain && pending==Pending::None) message("Modified — not saved");
            std::printf("EDITOR_CHANGE characters=%d\n",text->document()->characterCount()-1);
        });
        connect(text,&QPlainTextEdit::selectionChanged,this,[this]{std::printf("EDITOR_SELECTION start=%d end=%d\n",text->textCursor().selectionStart(),text->textCursor().selectionEnd());});
        if(ssg_probe){scene=std::make_unique<aurora::qt_scene>(this);scene->host_allow_observation(true);
            shortcut(QKeySequence(Qt::CTRL|Qt::Key_I),[this]{dump_scene();});}
        const auto screen = QApplication::primaryScreen()->geometry();
        const bool windowed = qApp->arguments().contains("--windowed");
        setGeometry(windowed ? screen.adjusted(screen.width()/7, 20, -12, -screen.height()/6) : screen);
        // Explicit session-only observation can keep this real document and
        // widget tree alive without taking the single exclusive surface.
        bool hidden_session=!pipe_instance.isEmpty() && qApp->arguments().contains("--ssg-session-hidden");
#ifdef XOS_SSG_TEST_CONTROLS
        // The current display has one exclusive surface. This separate test
        // executable may keep the actual Notes widget tree hidden for IPC
        // qualification; it receives no display input in that mode.
        hidden_session=hidden_session || (!pipe_instance.isEmpty() && qApp->arguments().contains("--ssg-hidden-test"));
#endif
#ifdef XOS_RESIDENT_APP
        if(windowed && !hidden_session) {
            qApp->setProperty("xosCompositorCursor", true);
            // Keep space for the title, the resize grip and the inline save
            // prompt. A long path must not widen the window behind the Dock.
            shell->setContentsMargins(32, 38, 32, 24);
            column->setSpacing(12);
            fileTitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            resident = new aurora::resident_window(*this, "xos.notes", "editor", QSize(640, 434));
        }
#endif
        if(hidden_session) std::printf("SSG_NOTES_SESSION_HIDDEN no_surface=1 no_input=1\n");
        else if(windowed) show();
        else showFullScreen();
        if(!initial.isEmpty()) openFile();text->setFocus();
        if(!pipe_instance.isEmpty()){
            if(!scene)scene=std::make_unique<aurora::qt_scene>(this);
            scene->host_allow_observation(pipe_text);
            pipe_provider=std::make_unique<aurora::pipe_provider>(*scene,pipe_instance);
            pipe_provider->start();
            std::printf("SSG_PROVIDER_READY pid=%llu instance=%s text=%d\n",(unsigned long long)xos::sdk::pid(),pipe_instance.toUtf8().constData(),int(pipe_text));
        }
#ifdef XOS_SSG_TEST_CONTROLS
        // Present only in the separately compiled synthetic-test executable.
        // These owner-side shortcuts are not exposed through the consumer pipe.
        auto diagnostic=[this]{const auto value=text->toPlainText();
            const auto digest=QCryptographicHash::hash(value.toUtf8(),QCryptographicHash::Sha256).toHex();
            std::printf("SSG_TEST_OWNER_DOCUMENT units=%d sha256=%s\n",value.size(),digest.constData());};
        connect(text->document(),&QTextDocument::contentsChanged,this,diagnostic);
        shortcut(QKeySequence(Qt::CTRL|Qt::Key_6),[this]{if(scene){scene->host_allow_observation(false);std::printf("SSG_TEST_OWNER_REVOKED\n");}});
        shortcut(QKeySequence(Qt::CTRL|Qt::Key_7),[this]{text->setProperty("xos_ssg_protected",true);std::printf("SSG_TEST_OWNER_DOCUMENT_PROTECTED\n");});
        shortcut(QKeySequence(Qt::CTRL|Qt::Key_8),[paper]{paper->setProperty("xos_ssg_protected",true);std::printf("SSG_TEST_OWNER_ANCESTOR_PROTECTED\n");});
        // A hidden session can finish before the timer fires; the visible
        // fixture retains its original single delayed diagnostic.
        if(qApp->arguments().contains("--ssg-session-hidden") || qApp->arguments().contains("--ssg-hidden-test"))diagnostic();
        else QTimer::singleShot(300,this,diagnostic);
#endif
        auto *sampler=new QTimer(this);sampler->setInterval(1000);
        connect(sampler,&QTimer::timeout,this,[this]{xos::thread_stats stats{};
            xos::sdk::syscall(xos::sys_thread_stats,reinterpret_cast<xos::u64>(&stats));
            std::printf("EDITOR_SAMPLE pages=%u threads=%u scroll=%d cursor=%d\n",stats.process_user_pages,stats.threads,text->verticalScrollBar()->value(),text->textCursor().position());
        });sampler->start();
        QTimer::singleShot(250,this,[this,ssg_probe]{logPoint("save",saveButton);logPoint("exit",exitButton);logPoint("document",text->viewport());logPoint("path",path);
#ifdef XOS_RESIDENT_APP
            logPoint("browse", browse);
            logPoint("save_as", save_as);
#endif
            if(scene && ssg_probe){std::printf("SSG_NOTES_TREE %s\n",QJsonDocument(scene->snapshot()).toJson(QJsonDocument::Compact).constData());dump_scene();}
            std::printf("QT_EDITOR_READY viewport=%dx%d\n",text->viewport()->width(),text->viewport()->height());});
    }
};
static void ipc_qt_message(QtMsgType,const QMessageLogContext &,const QString &message){
    std::printf("QT_MESSAGE %s\n",message.toUtf8().constData());
}
int main(int argc,char **argv) {
    QString instance;bool text_scope=false,probe=false;QString initial;
    for(int i=1;i<argc;++i){const QByteArray arg(argv[i]);
        if(arg=="--ssg-ipc-provider" && i+1<argc)instance=QString::fromLatin1(argv[++i]);
        else if(arg=="--ssg-ipc-text")text_scope=true;
        else if(arg=="--ssg-probe")probe=true;
        else if(!arg.startsWith('-') && initial.isEmpty())initial=QString::fromUtf8(arg);
    }
    if(!instance.isEmpty()){
        if(instance.size()!=32 || xos::sdk::syscall(xos::sys_process_stdio,0,0)!=0 ||
           xos::sdk::syscall(xos::sys_process_stdio,0,2)!=0){std::printf("SSG_PROVIDER_BAD_WIRING\n");return 2;}
        for(const auto c:instance)if(!((c>='0' && c<='9') || (c>='a' && c<='f')))return 2;
        qInstallMessageHandler(ipc_qt_message);
    }
    QApplication app(argc,argv);aurora::initialize(app);
    QFont font(QStringLiteral("DejaVu Sans"));font.setPixelSize(16);app.setFont(font);
    editor window(initial,probe,instance,text_scope);

    if(!instance.isEmpty() && (app.arguments().contains("--ssg-session-hidden")
#ifdef XOS_SSG_TEST_CONTROLS
        || app.arguments().contains("--ssg-hidden-test")
#endif
        ))app.setQuitOnLastWindowClosed(false);
    return app.exec();
}
