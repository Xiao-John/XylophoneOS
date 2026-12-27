// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <QGuiApplication>
#include <QScreen>
#include <QJsonObject>
#include <QJsonArray>
#include <QFile>

// The display dimensions come from Interactium's negotiated QPA screen.
// This catalog describes the design's launchers, not installed executable files.
// Mobius owns File and two built-in sample launchers; other catalog entries are reserved.
inline QJsonObject auroraSystemConfiguration()
{
    const QSize size = QGuiApplication::primaryScreen()->geometry().size();
#ifdef XOS_RESIDENT_SHELL
    const QJsonArray dock{"file", "setting", "Aurora Notes", "Qt Demo", "trash"};
    const QJsonArray apps{"file", "setting", "examplewindow", "notes", "Aurora Notes", "Qt Demo", "Log out"};
#else
    const QJsonArray dock{"file", "setting", "browser", "examplewindow", "notes", "trash"};
    const QJsonArray apps{"examplewindow", "notes", "file", "setting", "browser"};
#endif
    return {{"background", QJsonObject{{"width", size.width()}, {"height", size.height()},
                                      {"image", ":/aurora/wallpaper.bmp"}}},
            {"docker", QJsonObject{
                {"frontapps", dock}, {"allapps", apps},
                {"icon", QJsonObject{{"file", "icon/file.svg"}, {"setting", "icon/setting.svg"},
                                     {"Aurora Notes", "icon/aurora_notes.svg"}, {"Qt Demo", "icon/qt_demo.svg"},
                                     {"trash", "icon/trash.svg"},
                                     {"examplewindow", "icon/unknown/unknown_E.svg"},
                                     {"notes", "icon/unknown/unknown_N.svg"}}}}}};
}

inline QString auroraIconPath(const QString &name, const QString &configured)
{
    QString path = QStringLiteral(":/aurora/") + configured;
    if (configured.isEmpty() || !QFile::exists(path))
        path = QStringLiteral(":/aurora/icon/unknown/unknown_%1.svg").arg(name.left(1).toUpper());
    return path;
}
