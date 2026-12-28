// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "pinyin_context.hpp"
#include <QtCore/QFile>
#include <QtGui/QRawFont>
#include <QtGui/QFontDatabase>
#include <QtGui/QInputMethodEvent>
#include <QtGui/QShortcut>
#include <QtGui/QTextLayout>
#include <QtTest/QTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QVBoxLayout>
#include <qpa/qplatformfontdatabase.h>
#include <qpa/qwindowsysteminterface.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace {
void check(bool condition, const char *message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL %s\n", message);
        std::exit(1);
    }
    std::printf("PASS %s\n", message);
}

class editor final : public QPlainTextEdit {
public:
    QString preedit;
    QString last_commit;
    int commits = 0;

    void inputMethodEvent(QInputMethodEvent *event) override {
        preedit = event->preeditString();
        if (!event->commitString().isEmpty()) {
            last_commit = event->commitString();
            ++commits;
        }
        QPlainTextEdit::inputMethodEvent(event);
    }
};

void fonts() {
    const QString family = QStringLiteral("Mobius Han");
    const int id = QFontDatabase::addApplicationFont(QStringLiteral(":/xos/mobius_hans.ttf"));
    check(id >= 0 && QFontDatabase::applicationFontFamilies(id).contains(family),
          "font resource and renamed family");
    QFont font(family);
    font.setPixelSize(18);
    QRawFont face = QRawFont::fromFont(font);
    const auto ids = face.glyphIndexesForString(QStringLiteral("拼音中文，世界！你好西安"));
    check(face.isValid() && face.familyName() == family && ids.size() == 12 &&
          std::all_of(ids.cbegin(), ids.cend(), [&face](quint32 glyph) {
              return glyph && !face.alphaMapForGlyph(glyph).isNull();
          }), "Chinese glyph indices and nonempty raster");
    QFile repertoire(QStringLiteral("repertoire.txt"));
    check(repertoire.open(QIODevice::ReadOnly), "prepared character list");
    const auto codes = QString::fromUtf8(repertoire.readAll());
    const auto glyphs = face.glyphIndexesForString(codes);
    check(codes.size() == 17266 && glyphs.size() == codes.size() &&
          std::all_of(glyphs.cbegin(), glyphs.cend(), [](quint32 glyph) { return glyph != 0; }),
          "direct glyph coverage of dictionary, full GB 2312, ASCII and punctuation");
    const auto os2 = face.fontTable("OS/2");
    const auto supported = QPlatformFontDatabase::writingSystemsFromOS2Table(os2.data(), os2.size());
    check(supported.supported(QFontDatabase::SimplifiedChinese),
          "Qt FreeType metadata advertises simplified Chinese");
    // Host platforms have their own fallback order. Prefer the tested font
    // here after validating what the XOS platform database reads from OS/2.
    QFontDatabase::addApplicationFallbackFontFamily(QChar::Script_Han, family);
    const QFont primary = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    QTextLayout layout(QStringLiteral("A你好中文世"), primary);
    layout.beginLayout();
    layout.createLine().setLineWidth(300);
    layout.endLayout();
    int secondary = 0, ordinary = 0;
    for (const auto &run : layout.glyphRuns()) {
        const auto indices = run.glyphIndexes();
        if (indices.contains(0)) continue;
        if (run.rawFont().familyName() == family) secondary += int(indices.size());
        else ordinary += int(indices.size());
    }
    QFontDatabase::removeApplicationFallbackFontFamily(QChar::Script_Han, family);
    check(secondary == 5 && ordinary == 1, "mixed-script Qt layout selects five Han fallback glyphs");
    check(QFile::exists(QStringLiteral(":/xos/notices/pinyinime_notice.txt")) &&
          QFile::exists(QStringLiteral(":/xos/notices/noto_sans_sc_ofl.txt")), "runtime notices");
}

void type(QWidget *widget, const char *latin) {
    QTest::keyClicks(widget, QString::fromLatin1(latin));
}

void toggle(QWidget *widget) {
    using wsi = QWindowSystemInterface;
    for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease})
        wsi::handleKeyEvent<wsi::SynchronousDelivery>(widget->window()->windowHandle(), type,
                                                       Qt::Key_Space, Qt::ControlModifier);
}

void test_widgets(mobius::input::pinyin_context &context) {
    QWidget window;
    window.resize(552, 276);
    QVBoxLayout layout(&window);
    editor edit;
    QLineEdit line;
    QLineEdit password;
    password.setEchoMode(QLineEdit::Password);
    layout.addWidget(&edit);
    layout.addWidget(&line);
    layout.addWidget(&password);
    QShortcut escape(Qt::Key_Escape, &window);
    QShortcut save(QKeySequence(Qt::CTRL | Qt::Key_S), &window);
    int escapes = 0, saves = 0;
    QObject::connect(&escape, &QShortcut::activated, [&]{ ++escapes; });
    QObject::connect(&save, &QShortcut::activated, [&]{ ++saves; });
    window.show();
    window.activateWindow();
    edit.setFocus();
    QApplication::processEvents();
    check(QApplication::focusWidget() == &edit, "active plain text editor");
    type(&edit, "hello");
    check(edit.toPlainText() == QStringLiteral("hello"), "Latin mode at startup");
    edit.clear();

    toggle(&edit);
    type(&edit, "nihao");
    auto *panel = window.findChild<QWidget *>(QStringLiteral("mobius_pinyin_candidates"));
    check(panel && panel->isVisible() && !panel->isWindow() && panel->focusPolicy() == Qt::NoFocus &&
          QApplication::focusWidget() == &edit, "candidate child retains focus");
    check(edit.preedit == QStringLiteral("nihao") && edit.toPlainText().isEmpty() && !edit.commits &&
          !edit.document()->isModified(), "preedit leaves document and modification flag intact");
    auto caret = QApplication::inputMethod()->cursorRectangle().toAlignedRect();
    auto aligned = [&] {
        return window.rect().contains(panel->geometry()) && !panel->geometry().intersects(caret) &&
               (qAbs(panel->y() - caret.bottom()) <= 5 || qAbs(panel->geometry().bottom() - caret.top()) <= 5);
    };
    check(aligned(), "candidate bar near caret and inside owner");
    check(window.grab().save(QStringLiteral("preedit.png")), "capture preedit");
    QTest::keyClick(&edit, Qt::Key_Escape);
    check(edit.preedit.isEmpty() && edit.toPlainText().isEmpty() && !panel->isVisible() && !escapes,
          "Escape cancels composition before application shortcut");
    QTest::keyClick(&edit, Qt::Key_Escape);
    check(escapes == 1, "idle Escape reaches application");
    type(&edit, "ni");
    QTest::mouseClick(edit.viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(4, 6));
    check(!panel->isVisible() && edit.preedit.isEmpty() && edit.toPlainText().isEmpty(),
          "pointer outside candidates cancels composition");
    type(&edit, "n");
    QTest::keyClick(&edit, Qt::Key_Backspace);
    check(!panel->isVisible() && edit.preedit.isEmpty() && edit.toPlainText().isEmpty(),
          "erase last letter cancels composition");
    type(&edit, "nihaoshijie");
    QTest::keyClick(&edit, Qt::Key_Space);
    check(edit.toPlainText() == QStringLiteral("你好世界") && edit.commits == 1 && !panel->isVisible(),
          "sentence conversion commits once");
    edit.undo();
    check(edit.toPlainText().isEmpty(), "single undo for one composition");
    type(&edit, "nihao");
    QTest::keyClick(&edit, Qt::Key_2);
    check(edit.preedit == QStringLiteral("你hao") && edit.toPlainText().isEmpty(),
          "partial candidate retains remaining syllable");
    QTest::keyClick(&edit, Qt::Key_1);
    check(edit.toPlainText() == QStringLiteral("你好"), "remaining syllable and prefix committed together");
    edit.selectAll();
    type(&edit, "zhongwen");
    QTest::keyClick(&edit, Qt::Key_Escape);
    check(edit.toPlainText() == QStringLiteral("你好") && edit.textCursor().hasSelection(),
          "cancel leaves selected text untouched");
    type(&edit, "zhongwen");
    QTest::keyClick(&edit, Qt::Key_1);
    check(edit.toPlainText() == QStringLiteral("中文"), "selected text replaced only on commit");
    type(&edit, "xi'an");
    QTest::keyClick(&edit, Qt::Key_Space);
    check(edit.toPlainText() == QStringLiteral("中文西安"), "apostrophe separates two syllables");
    type(&edit, "shijie");
    QTest::keyClick(&edit, Qt::Key_Down);
    QTest::keyClick(&edit, Qt::Key_Space);
    check(edit.last_commit == QStringLiteral("师姐"), "select alternate word with arrow and space");
    type(&edit, "ni");
    QTest::keyClick(&edit, Qt::Key_PageDown);
    QTest::keyClick(&edit, Qt::Key_2);
    check(edit.last_commit == QStringLiteral("妮"), "page two second candidate");
    type(&edit, "ni");
    QTest::keyClick(&edit, Qt::Key_Equal);
    QTest::keyClick(&edit, Qt::Key_Minus);
    QTest::mouseClick(panel, Qt::LeftButton, Qt::NoModifier, QPoint(26, 38));
    check(edit.last_commit == QStringLiteral("你") && QApplication::focusWidget() == &edit,
          "mouse selection after paging back");
    type(&edit, "shurufaz");
    QTest::keyClick(&edit, Qt::Key_Backspace);
    context.commit();
    check(edit.last_commit == QStringLiteral("输入法"), "editing then explicit Qt commit");
    type(&edit, "v");
    QTest::keyClick(&edit, Qt::Key_Return);
    check(edit.last_commit == QStringLiteral("v"), "literal input when no candidate exists");
    const auto text = edit.toPlainText();
    for (const char c : {'a', 'z'}) {
        const auto repeats = QString(33, QLatin1Char(c));
        QTest::keyClicks(&edit, repeats);
        check(edit.preedit == repeats.left(32) && edit.toPlainText() == text,
              c == 'a' ? "32-key bound on vowels" : "32-key bound on initials");
        context.reset();
    }
    type(&edit, "shijie");
    QTest::keyClick(&edit, Qt::Key_S, Qt::ControlModifier);
    check(edit.preedit.isEmpty() && edit.toPlainText() == text && saves == 1,
          "save shortcut cancels unfinished text");
    type(&edit, "ni");
    line.setFocus();
    QApplication::processEvents();
    check(!panel->isVisible() && edit.preedit.isEmpty() && edit.toPlainText() == text && line.text().isEmpty(),
          "focus change clears pending text");
    type(&line, "nihao");
    check(line.text().isEmpty() && panel->isVisible(), "line editor composition");
    QTest::keyClick(&line, Qt::Key_Space);
    check(line.text() == QStringLiteral("你好"), "line editor commit");
    line.selectAll();
    type(&line, "shijie");
    context.reset();
    check(line.text() == QStringLiteral("你好") && line.hasSelectedText(), "line selection survives reset");
    password.setFocus();
    type(&password, "ni");
    check(password.text() == QStringLiteral("ni") && !panel->isVisible(), "password stays direct");
    line.setFocus();
    line.clear();
    line.setInputMethodHints(Qt::ImhSensitiveData);
    type(&line, "shi");
    check(line.text() == QStringLiteral("shi") && !panel->isVisible(), "sensitive field stays direct");
    line.setInputMethodHints(Qt::ImhNoPredictiveText);
    line.clear();
    type(&line, "shi");
    check(line.text() == QStringLiteral("shi") && !panel->isVisible(), "prediction opt-out stays direct");
    line.setInputMethodHints(Qt::ImhNone);
    line.setReadOnly(true);
    type(&line, "ni");
    check(line.text() == QStringLiteral("shi") && !panel->isVisible(), "read-only field has no candidates");
    line.setReadOnly(false);
    line.setText(QStringLiteral("abcdefghijklmnopqrstuvwxyz0123456789"));
    line.end(false);
    type(&line, "shijie");
    window.resize(276, 216);
    QApplication::processEvents();
    caret = QApplication::inputMethod()->cursorRectangle().toAlignedRect();
    check(aligned() && panel->y() < caret.top(), "narrow lower-right candidate placement after resize");
    context.reset();
    toggle(&line);
    line.clear();
    type(&line, "abc");
    check(line.text() == QStringLiteral("abc"), "return to Latin mode");
    QKeyEvent first(QEvent::KeyPress, Qt::Key_Space, Qt::ControlModifier);
    QKeyEvent repeated(QEvent::KeyPress, Qt::Key_Space, Qt::ControlModifier, QString(), true);
    QKeyEvent released(QEvent::KeyRelease, Qt::Key_Space, Qt::ControlModifier);
    for (auto *event : {&first, &repeated, &released}) QApplication::sendEvent(&line, event);
    type(&line, "ni");
    check(panel->isVisible() && line.text() == QStringLiteral("abc"), "held toggle changes language once");
    context.reset();
    auto *temporary = new QLineEdit(&window);
    temporary->show();
    temporary->setFocus();
    type(temporary, "ni");
    check(panel->isVisible() && temporary->text().isEmpty(), "transient editor composition");
    delete temporary;
    QApplication::processEvents();
    check(!panel->isVisible(), "destroyed focus releases pending composition");
    edit.setFocus();
    type(&edit, "shijie");
    window.hide();
    QApplication::processEvents();
    check(edit.preedit.isEmpty() && edit.toPlainText() == text && !panel->isVisible(),
          "hide cancels composition without commit");
}
} // namespace

int main(int argc, char **argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    QApplication application(argc, argv);
    std::printf("HOST Qt %s\n", qVersion());
    fonts();
    mobius::input::pinyin_context context;
    QObject::connect(&application, &QGuiApplication::focusObjectChanged, &context,
                     &mobius::input::pinyin_context::setFocusObject);
    QObject::connect(QApplication::inputMethod(), &QInputMethod::cursorRectangleChanged,
                     [&]{ context.update(Qt::ImCursorRectangle); });
    test_widgets(context);
    std::printf("PASS Mobius PinyinIME host\n");
}
