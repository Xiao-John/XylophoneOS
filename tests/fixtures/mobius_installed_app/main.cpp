// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <QtCore/QtPlugin>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>
#include <cstdio>
#include <cstring>
#include "resident_window.hpp"

Q_IMPORT_PLUGIN(QXosIntegrationPlugin)

int main(int argc, char** argv) {
    constexpr int revision = PALETTE_REVISION;
    const char* collection = revision == 1 ? "Sea glass" : "Night sky";
    if (argc != 4 || std::strcmp(argv[0], "/usr/bin/palette.elf") ||
        std::strcmp(argv[1], "--collection") || std::strcmp(argv[2], collection) ||
        std::strcmp(argv[3], "$HOME; *")) return 2;
    std::printf("PALETTE_ARGV_OK revision=%d argc=%d\n", revision, argc);
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    app.setFont(QFont("DejaVu Sans", 11));
    QWidget window;
    window.setWindowTitle(QString("Palette  ·  %1").arg(QString::fromUtf8(collection)));
    window.setGeometry(212, 128, 376, 288);
    window.setStyleSheet("QWidget{background:#f0f4fb;color:#222f46;}"
                         "QPushButton{background:#17365e;color:white;border:0;border-radius:8px;padding:10px;}"
                         "QPushButton:pressed{background:#0b2442;}");
    auto* layout = new QVBoxLayout(&window);
    layout->setContentsMargins(22, 49, 22, 20);
    layout->setSpacing(14);
    auto* swatch = new QLabel;
    swatch->setAlignment(Qt::AlignCenter);
    layout->addWidget(swatch, 1);
    auto* button = new QPushButton("Next color");
    layout->addWidget(button);
    constexpr const char* colors[][3]{{"#0f766e", "#1c6484", "#176645"},
                                     {"#4c43a3", "#813b82", "#294681"}};
    int current = 0;
    auto show = [&] {
        const auto color = QString::fromLatin1(colors[revision - 1][current]);
        swatch->setStyleSheet(QString("background:%1;color:white;font-size:24px;"
                                      "font-weight:600;border-radius:12px;").arg(color));
        swatch->setText(color.toUpper());
        std::printf("PALETTE_COLOR revision=%d value=%s\n", revision, qPrintable(color));
    };
    QObject::connect(button, &QPushButton::clicked, &window, [&] {
        current = (current + 1) % 3;
        show();
    });
    show();
    new aurora::resident_window(window, "friends.palette", "palette", {310, 220});
    window.show();
    QTimer::singleShot(0, &window, [&] {
        const auto at = button->mapToGlobal(button->rect().center());
        std::printf("PALETTE_NEXT xy=%d,%d\n", at.x(), at.y());
    });
    return app.exec();
}
