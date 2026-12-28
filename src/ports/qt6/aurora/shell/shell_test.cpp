// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "background.h"
#include "docker.h"
#include "windowedge.h"
#include "applicationbrowser.h"
#include "application_manager.h"
#include "settingwindow.h"
#include "filewindow.h"
#include "fileworkspace.h"
#include <QListWidget>
#include <QLabel>
#include <QGuiApplication>
#include <QComboBox>
#include <QImage>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QApplication>
#include <QDir>
#include <QFontDatabase>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QToolButton>
#include <QtTest/QTest>
#include <cstdio>
#include <cstdlib>

static void require(bool condition, const char *message) {
    if (!condition) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
}
// Showing an unparented child consumes the launch activation and the
// desktop role before the actual shell window exists.
class startup_observer final : public QObject {
public:
    bool transient_window = false;
    bool eventFilter(QObject *object, QEvent *event) override {
        if (event->type() == QEvent::Show) {
            auto *widget = qobject_cast<QWidget *>(object);
            if (widget && widget->isWindow()) transient_window = true;
        }
        return false;
    }
};

int main(int argc, char **argv) {
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    if (argc > 2) require(QFontDatabase::addApplicationFont(QString::fromLocal8Bit(argv[2])) >= 0, "font load");
    app.setStyle(QStringLiteral("Fusion"));
    app.setFont(QFont(QStringLiteral("DejaVu Sans"), 10));
    const QString output = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral(".");
    QDir().mkpath(output);
    QTemporaryDir profile;
    require(profile.isValid(), "test profile");
    app.setApplicationName(QFileInfo(profile.path()).fileName());
    startup_observer startup;
    app.installEventFilter(&startup);
    Background desktop;
    app.removeEventFilter(&startup);
    require(!startup.transient_window, "only the desktop may consume initial window activation");
    desktop.show();
    QTest::qWait(100);
    auto *dock = desktop.findChild<Docker *>();
    auto *manager = desktop.findChild<ApplicationManager *>();
    auto *example = dock->findChild<QToolButton *>("examplewindow");
    auto *notesButton = dock->findChild<QToolButton *>("notes");
    auto *muti = dock->findChild<QToolButton *>("muti");
    require(dock && manager && example && notesButton && muti, "shell composition");
    require(desktop.findChild<QWidget *>("Desktop"), "desktop layer");
    require(dock->findChildren<QToolButton *>().size() == 7, "Dock includes two samples");
    require(manager->applicationIds().size() == 4, "application registry includes Setting");
    auto *settingButton = dock->findChild<QToolButton *>("setting");
    require(settingButton, "Setting Dock entry");
    QTest::mouseClick(settingButton, Qt::LeftButton);
    QTest::qWait(520);
    auto *settings = manager->settingsWindow();
    require(settings && settings->isVisible(), "Dock launches SettingWindow");
    require(settings->grab().save(output + "/setting-window.png"), "Setting screenshot");
    auto *settingsSidebar = settings->findChild<QListWidget *>("SettingSidebar");
    require(settingsSidebar && settingsSidebar->count() == 13, "Setting categories are available");
    settingsSidebar->setCurrentRow(1);
    QCoreApplication::processEvents();
    auto *statusPage = settings->findChild<QLabel *>("Status_display");
    require(statusPage && statusPage->text().contains(QGuiApplication::platformName()),
            "Setting display page receives platform status");
    settings->minimizeAnimated();
    QTest::qWait(420);
    require(settings->state() == WindowEdge::State::Minimized, "Setting participates in WindowEdge lifecycle");
    require(desktop.grab().save(output + "/desktop.png"), "desktop screenshot");
    QTest::mouseClick(example, Qt::LeftButton);
    QTest::qWait(500);
    auto *window = desktop.findChild<WindowEdge *>("Window_examplewindow");
    require(window, "counter window created");
    require(window->isVisible() && window->state() == WindowEdge::State::Running, "launch");
    require(desktop.grab().save(output + "/window.png"), "window screenshot");
    QTest::mouseClick(example, Qt::LeftButton);
    QTest::qWait(400);
    require(!window->isVisible() && window->state() == WindowEdge::State::Minimized, "minimize");
    require(dock->applicationState("examplewindow") == Docker::ApplicationState::Minimized, "Dock marker");
    QTest::mouseClick(example, Qt::LeftButton);
    QTest::qWait(500);
    require(window->isVisible(), "restore");
    window->minimizeAnimated();
    QTest::qWait(50);
    window->openAnimated(dock->applicationIconGeometry("examplewindow"));
    QTest::qWait(500);
    require(window->isVisible() && window->state() == WindowEdge::State::Running, "reverse minimize");
    const auto drag = [window](QPoint local, QPoint delta) {
        const QPoint global = window->mapToGlobal(local);
        QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(window, &press);
        QMouseEvent move(QEvent::MouseMove, local + delta, global + delta, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(window, &move);
        QMouseEvent release(QEvent::MouseButtonRelease, window->mapFromGlobal(global + delta), global + delta,
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(window, &release);
    };
    const QRect initial = window->geometry();
    drag(QPoint(window->width()/2, 1), QPoint(12, 10));
    require(window->size() == initial.size(), "top edge never resizes");
    require(window->pos() == initial.topLeft() + QPoint(12, 10), "title drag");
    auto *minimize = window->findChild<QPushButton *>("MinimizeButton");
    require(minimize, "window controls available for offscreen recovery");
    const qreal dragScale = desktop.height() / 768.0;
    const int scaleDrag = qMax(1, qRound(48.0 * dragScale));
    const int titleHeight = qRound(40.0 * dragScale);
    const int visibleTitleHeight = qRound(16.0 * dragScale);
    auto *status = desktop.findChild<QWidget *>("Status");
    require(status, "status area available for title-bar recovery test");
    const int handleX = minimize->x() - scaleDrag / 2;
    const int handleY = minimize->y() + minimize->height() + 1;
    drag(QPoint(window->width()/2, 1), QPoint(-window->x() - window->width() - 50,
                                               status->height() - titleHeight + visibleTitleHeight - window->y() - 50));
    require(window->x() < 0 && window->x() + window->width() > 0 &&
            window->y() < status->height() && window->y() + titleHeight > status->height(),
            "title drag allows partial offscreen placement");
    const int topHandleY = titleHeight - visibleTitleHeight / 2;
    const QPoint topLeftOffscreen = window->pos();
    drag(QPoint(handleX, topHandleY), QPoint(20, 20));
    require(window->pos() == topLeftOffscreen + QPoint(20, 20), "offscreen title bar can be dragged back");
    drag(QPoint(handleX, handleY), QPoint(desktop.width() + 100 - window->x(),
                                          desktop.height() + 100 - window->y()));
    require(window->x() + window->width() > desktop.width() &&
            window->y() + window->height() > desktop.height(),
            "title drag allows right and bottom overflow");
    drag(QPoint(scaleDrag/2, 2), QPoint(20 - window->x(), 40 - window->y()));
    require(window->x() == 20 && window->y() == 40, "offscreen window can be dragged back");
    const int oldWidth = window->width();
    drag(QPoint(window->width()-1, window->height()/2), QPoint(20, 0));
    require(window->width() == oldWidth+20, "right resize");
    drag(QPoint(0, window->height()/2), QPoint(-10, 0));
    require(window->width() == oldWidth+30, "left resize");
    const int oldHeight = window->height();
    drag(QPoint(window->width()/2, window->height()-1), QPoint(0, 15));
    require(window->height() == oldHeight+15, "bottom resize");
    auto *max = window->findChild<QPushButton *>("MaximizeButton");
    QTest::mouseClick(max, Qt::LeftButton);
    QTest::qWait(800);
    require(window->isMaximized() && window->width() == desktop.width(), "maximize");
    require(dock->y() >= desktop.height(), "maximized Dock autohide");
    settingsSidebar->setCurrentRow(0);
    const auto choose = [settings](const char *key, int index) {
        auto *combo = settings->findChild<QComboBox *>(key);
        require(combo && index < combo->count(), key);
        combo->setCurrentIndex(index);
        emit combo->activated(index);
    };
    choose("autoHide", 0);
    require(!dock->autoHideEnabled(), "Setting disables Dock auto-hide while maximized");
    choose("autoHide", 1);
    require(dock->autoHideEnabled(), "Setting restores Dock auto-hide");
    choose("seconds", 1);
    auto *clockLabel = desktop.findChild<QLabel *>("StatusClock");
    require(clockLabel && clockLabel->text().count(':') == 2, "Setting updates clock immediately");
    QTest::mouseClick(max, Qt::LeftButton);
    QTest::qWait(500);
    require(!window->isMaximized() && dock->y() < desktop.height(), "unmaximize reveals Dock");
    QTest::mouseClick(muti, Qt::LeftButton);
    QTest::qWait(600);
    auto *browser = desktop.findChild<ApplicationBrowser *>();
    auto *search = browser->findChild<QLineEdit *>("ApplicationSearch");
    require(browser->isVisible() && !search->hasFocus(), "menu opens without search focus");
    browser->dismiss();
    QTest::qWait(50);
    browser->open();
    QTest::qWait(600);
    require(browser->isVisible(), "reverse browser close");
    require(browser->findChildren<QToolButton *>(QRegularExpression("^app_")).size() == 5, "catalog groups");
    require(desktop.grab().save(output + "/browser.png"), "browser screenshot");
    QTest::mouseClick(search, Qt::LeftButton);
    QTest::keyClicks(search, "EXAMPLE");
    require(browser->findChildren<QToolButton *>(QRegularExpression("^app_")).size() == 1, "case-insensitive search");
    auto *tile = browser->findChild<QToolButton *>("app_examplewindow");
    QTest::mouseClick(tile, Qt::LeftButton);
    require(browser->isVisible(), "launch waits for closing animation");
    QTest::qWait(500);
    require(!browser->isVisible() && window->isVisible(), "menu launch completed");
    QTest::mouseClick(window->findChild<QPushButton *>("CloseButton"), Qt::LeftButton);
    require(window->state() == WindowEdge::State::Closed, "close state");
    require(dock->applicationState("examplewindow") == Docker::ApplicationState::Closed, "closed marker");
    QTest::mouseClick(notesButton, Qt::LeftButton);
    QTest::qWait(500);
    auto *notes = desktop.findChild<WindowEdge *>("Window_notes");
    require(notes && notes->isVisible(), "notes launch");
    auto *entry = notes->findChild<QLineEdit *>();
    auto *editor = notes->findChild<QPlainTextEdit *>();
    require(entry && editor, "notes controls");
    entry->setText(QStringLiteral("hello"));
    QTest::keyClick(entry, Qt::Key_Return);
    require(editor->toPlainText().contains(QStringLiteral("hello")), "notes interaction");

    QTest::mouseClick(muti, Qt::LeftButton);
    QTest::qWait(600);
    search->clear();
    auto *settingTile = browser->findChild<QToolButton *>("app_setting");
    require(settingTile, "Setting in application browser");
    QTest::mouseClick(settingTile, Qt::LeftButton);
    QTest::qWait(900);
    require(settings->isVisible() && desktop.findChildren<SettingWindow *>().size()==1,
            "application browser restores the existing Setting window");
    settingsSidebar->setCurrentRow(0);QCoreApplication::processEvents();
    auto *icons=settings->findChild<QComboBox *>("icons");
    require(icons,"desktop icon setting control");
    const int large=icons->findText("Large");
    require(large>=0,"large icon preference option");
    auto *desktopFiles=desktop.findChild<FileSurface *>("Desktop");
    const auto originalSize=desktopFiles->iconSize();
    icons->setCurrentIndex(large);
    require(QMetaObject::invokeMethod(icons,"activated",Qt::DirectConnection,Q_ARG(int,large)),
            "commit desktop icon preference");
    require(settings->preferences().value("icons").toString()=="Large" &&
            desktopFiles->iconSize()==originalSize,"Setting icon size affects only the preview");

    QTemporaryDir wallpaperDir;require(wallpaperDir.isValid(),"temporary wallpaper directory");
    QImage wallpaperImage(12,12,QImage::Format_RGB32);wallpaperImage.fill(QColor("#27a956"));
    const QString wallpaperPath=wallpaperDir.filePath("setting-wallpaper.png");
    require(wallpaperImage.save(wallpaperPath),"temporary wallpaper fixture");
    settings->chooseBackground(wallpaperPath,false);
    require(settings->preferences().value("wallpaper").toObject().value("path")==wallpaperPath &&
            settings->wallpaper(settings->preferences()).toImage().pixelColor(2,2)==QColor("#27a956"),
            "Setting wallpaper API commits and previews the selected image");

    QTest::mouseClick(dock->findChild<QToolButton *>("file"),Qt::LeftButton);QTest::qWait(450);
    auto *fileWindow=static_cast<FileWindow *>(manager->window("file"));
    settingsSidebar->setCurrentRow(4);QCoreApplication::processEvents();
    auto *list=settings->findChild<QComboBox *>("list");
    require(fileWindow&&list&&list->findText("List")>=0,"File view setting control and live File window");
    const int listIndex=list->findText("List");list->setCurrentIndex(listIndex);
    require(QMetaObject::invokeMethod(list,"activated",Qt::DirectConnection,Q_ARG(int,listIndex)),
            "commit File list preference");
    require(settings->preferences().value("list").toBool()&&fileWindow->listViewEnabled(),
            "Setting API updates File list view");
    manager->openDirectory(fileWindow->currentPath(), true);
    for (auto *file : desktop.findChildren<FileWindow *>())
        require(file->listViewEnabled(), "additional File windows inherit preferences");
    SettingWindow restored(":/aurora/setting/basicconfig.json", &desktop);
    require(restored.preferences() == settings->preferences(), "reload committed preferences");
    QFile::remove(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)+"/preferences.json");
    std::puts("PASS: GUI-Desktop Setting port, local preference persistence and Mobius adapters");
    std::puts("PASS: composition, scale, launch/minimize/restore/close, maximize/autohide, catalog/search/deferred launch");
}
