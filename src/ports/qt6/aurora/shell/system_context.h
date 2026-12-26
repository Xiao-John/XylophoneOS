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
    return {{"background", QJsonObject{{"width", size.width()}, {"height", size.height()},
                                      {"image", ":/aurora/wallpaper.bmp"}}},
            {"docker", QJsonObject{
                {"frontapps", QJsonArray{"file", "setting", "browser", "examplewindow", "notes", "trash"}},
                {"allapps", QJsonArray{"examplewindow", "notes", "file", "setting", "browser"}},
                {"icon", QJsonObject{{"file", "icon/file.svg"}, {"setting", "icon/setting.svg"},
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
