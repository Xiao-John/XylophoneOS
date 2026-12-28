// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "application_manager.h"
#include "background.h"
#include "docker.h"
#include "settingwindow.h"
#include "../session_appearance.hpp"
#include "../style.hpp"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>
#include <cstdio>
#include <cstdlib>

namespace {
void require(bool condition, const char *message) {
    if (!condition) { std::fprintf(stderr, "FAIL %s\n", message); std::exit(1); }
}

QByteArray read(const QString& name) {
    QFile file(name);
    require(file.open(QIODevice::ReadOnly), "read preferences");
    return file.readAll();
}
void seed(const QString& name, const QByteArray& data) {
    QFile file(name);
    require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(data) == data.size(),
            "seed a fresh preference file");
}

void app_theme(QApplication& app) {
    aurora::initialize(app);
    QFont original = app.font();
    original.setPixelSize(16);
    app.setFont(original);
    int calls = 0;
    {
        QLineEdit field;
        field.setText("note");
        field.setSelection(1,2);
        new aurora::session_appearance(&field, [&](bool day) {
            ++calls;
            require(day == (calls == 1), "appearance callback");
        });
        for (auto value : {QVariant(false), QVariant(2), QVariant(QString("1")), QVariant(0)})
            app.setProperty("xosAppearanceScheme", value);
        require(!calls, "reject unexpected property values");
        app.setProperty("xosAppearanceScheme", 1);
        require(calls == 1 && aurora::preferences().scheme == aurora::Scheme::daybreak &&
                app.palette().color(QPalette::Text).lightness() < 90, "light palette");
        app.setProperty("xosAppearanceScheme", 1);
        app.setProperty("xosAppearanceScheme", 0);
        require(calls == 2 && aurora::preferences().scheme == aurora::Scheme::midnight &&
                app.palette().color(QPalette::Text).lightness() > 160, "dark palette");
        require(app.font().pixelSize() == 16 && field.selectedText() == "ot", "preserve font and selection");
    }
    app.setProperty("xosAppearanceScheme", 1);
    require(calls == 2, "observer removed with owner");
}
}

int main(int argc, char **argv) {
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc,argv);
    QTemporaryDir profile;
    require(profile.isValid(), "temporary profile");
    app.setApplicationName(QFileInfo(profile.path()).fileName());
    app.setStyle("Fusion");
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    const auto file = dir + "/preferences.json";
    require(QDir().mkpath(dir), "temporary preferences folder");
    const QByteArray old = R"({"version":1,"wallpaper":"Ocean","icons":"Large","seconds":true})";
    seed(file, old);
    {
        Background desktop;
        desktop.show();
        desktop.publish_appearance();
        auto *dock = desktop.findChild<Docker *>();
        auto *settings = desktop.findChild<ApplicationManager *>()->settingsWindow();
        require(dock && settings && read(file) == old && settings->preferences()["scheme"] == "Midnight",
                "opening a v1 profile is read only");
        require(!settings->findChild<QWidget *>("SettingSidebar"), "defer hidden settings controls");
        QTest::mouseClick(dock->findChild<QToolButton *>("setting"),Qt::LeftButton);
        QTest::qWait(600);
        auto *day = settings->findChild<QPushButton *>("Scheme_Daybreak");
        auto *night = settings->findChild<QPushButton *>("Scheme_Midnight");
        require(day && night && day->isVisible() && !day->isChecked() && night->isChecked(),
                "scheme controls");
        require(desktop.rect().contains(settings->geometry()),"settings fits current desktop");
        QSignalSpy saved(settings,&SettingWindow::preferencesSaved);
        QSignalSpy preview(settings,&SettingWindow::previewChanged);
        const auto wallpaper = [&desktop] {
            // The Settings window may cover any part of the desktop on a
            // small screen. Sample the desktop paint pass without children.
            QImage layer(desktop.size(),QImage::Format_RGB32);
            layer.fill(Qt::transparent);
            desktop.render(&layer,{},QRegion(),QWidget::DrawWindowBackground);
            return layer.pixelColor(5,100).lightness();
        };
        const int before = wallpaper();
        const auto dark = desktop.grab().toImage();
        day->setFocus();
        QTest::keyClick(day,Qt::Key_Space);
        QTest::qWait(50);
        const auto data = QJsonDocument::fromJson(read(file)).object();
        require(data["version"] == 2 && data["scheme"] == "Daybreak" && data["wallpaper"] == "Ocean" &&
                data["icons"] == "Large" && data["seconds"].toBool(), "v1 migration preserves old settings");
        require(saved.count() == 1 && preview.count() == 1 && day->isChecked() && !night->isChecked(),
                "one keyboard save");
        const auto light = desktop.grab().toImage();
        if (argc > 1) {
            const auto output = QString::fromLocal8Bit(argv[1]);
            require(dark.save(output+"/night.png") && light.save(output+"/day.png"), "capture preview");
        }
        require(wallpaper() > before, "desktop reacts to new scheme");
        QTest::mouseClick(day,Qt::LeftButton);
        require(day->isChecked() && saved.count() == 1, "repeated selection is stable");
        SettingWindow reloaded(":/aurora/setting/basicconfig.json", &desktop);
        require(reloaded.preferences() == settings->preferences(), "read committed preferences");
        require(QFile::remove(file) && QDir().mkdir(file), "force commit failure");
        QTest::mouseClick(night,Qt::LeftButton);
        require(day->isChecked() && !night->isChecked() && saved.count() == 1 && preview.count() == 1 &&
                settings->findChild<QLabel *>("PreferencesWarning")->isVisible(), "retain committed value");
        require(QDir().rmdir(file), "remove directory fixture");
        QTest::mouseClick(night,Qt::LeftButton);
        require(night->isChecked() && !day->isChecked() && saved.count() == 2 && preview.count() == 2 &&
                !settings->findChild<QLabel *>("PreferencesWarning")->isVisible(), "save after retry");
        require(QFile::remove(file), "remove committed test settings");
    }
    const auto picture=profile.filePath("wallpaper.png");
    QImage wallpaper(8,8,QImage::Format_RGB32);
    wallpaper.fill(QColor("#216082"));
    require(wallpaper.save(picture),"seed wallpaper");
    const auto media = QJsonDocument(QJsonObject{{"version",1},
        {"wallpaper",QJsonObject{{"type","image"},{"path",picture}}}}).toJson();
    seed(file,media);
    {
        Background desktop;
        desktop.show();
        QCoreApplication::processEvents();
    }
    require(read(file)==media && QFile::remove(file),"loading a saved image must not migrate v1");
    const QList<QByteArray> damaged = {"{}", R"({"version":4})", R"({"version":1,"icons":"Bad"})",
                                      R"({"version":4,"version":1})", QByteArray(4097,' ')};
    for (const auto& bytes : damaged) {
        seed(file,bytes);
        {
            Background desktop;
            desktop.show();
            auto *settings = desktop.findChild<ApplicationManager *>()->settingsWindow();
            settings->openAnimated({});
            auto *day = settings->findChild<QPushButton *>("Scheme_Daybreak");
            require(day && !day->isEnabled(), "disable writing on bad input");
            day->click();
            require(settings->preferences()["scheme"] == "Midnight" &&
                    !settings->findChild<QLabel *>("PreferencesWarning")->text().isEmpty(), "read-only defaults");
        }
        require(read(file) == bytes && QFile::remove(file), "preserve invalid profile bytes");
    }
    QDir().rmdir(dir);
    app_theme(app);
    std::puts("PASS scheme controls, v1 migration, v2 reload, failed save, retry, invalid input and live palettes");
}
