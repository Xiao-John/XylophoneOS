// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

namespace {
void passed(const char* group) {
    check(open_handles == 0, "leaked a handle");
    std::printf("PASS %s\n", group);
}

selection find_file(const folder& parent, const QString& name) {
    listing entries;
    check(scan(parent, entries).isEmpty(), "scan for file");
    for (const auto& file : entries.items)
        if (!file.directory && file.name == name) return {entries.current, file.name, file.inode};
    check(false, "file absent");
    return {};
}

QByteArray read_back(const folder& parent, const QString& name) {
    QByteArray bytes;
    check(read_selected(find_file(parent, name), bytes).isEmpty(), "read back");
    return bytes;
}

void no_temporary_files(const folder& parent) {
    listing entries;
    check(scan(parent, entries).isEmpty(), "scan after publication");
    for (const auto& file : entries.items)
        check(!file.name.endsWith(".TMP", Qt::CaseInsensitive), "unexpected temporary file");
}

void first_login(client& files) {
    editor window({});
    window.resize(640, 434);
    window.activateWindow();
    QTest::qWait(100);
    auto* feedback = window.findChild<QLabel*>("picker_feedback");
    auto* accept = window.findChild<QPushButton*>("picker_accept");
    auto* browse = window.findChild<QPushButton*>("browse");
    auto* refresh = window.findChild<QPushButton*>("picker_refresh");
    auto* rows = window.findChild<QListWidget*>("picker_rows");
    auto* save_as = window.findChild<QPushButton*>("save_as");
    auto* cancel = window.findChild<QPushButton*>("picker_cancel");
    auto* name = window.findChild<QLineEdit*>("picker_name");
    check(browse && refresh && accept && rows && feedback && save_as && cancel && name, "first login controls");
    QTest::mouseClick(save_as, Qt::LeftButton);
    QCoreApplication::processEvents();
    QTest::keyClicks(name, "draft.txt");
    check(feedback->isVisible() && feedback->text().contains("Home is not ready") &&
          !accept->isEnabled(), "editing the filename preserves the folder error");
    QTest::mouseClick(cancel, Qt::LeftButton);
    QTest::mouseClick(browse, Qt::LeftButton);
    QCoreApplication::processEvents();
    check(feedback->isVisible() && feedback->text().contains("Home is not ready") &&
          !accept->isEnabled() && !rows->count(), "explain missing folder");
    check(!files.mkdir(users_root.toUtf8().constData()) && !files.mkdir(home.toUtf8().constData()), "home mkdir");
    QTest::mouseClick(refresh, Qt::LeftButton);
    QCoreApplication::processEvents();
    check(feedback->text().contains("empty") && !accept->isEnabled() && !rows->count(), "retry empty home");
    create(files, home + "/first.txt", "first login");
    QTest::mouseClick(refresh, Qt::LeftButton);
    QCoreApplication::processEvents();
    check(rows->count() == 1 && rows->item(0)->text() == "first.txt" && accept->isEnabled(),
          "refresh sees first file");
}

void storage_tests(client& files, const folder& root) {
    for (const auto& name : {"", ".", "..", "../x", "a/b", "a\\b", "a:", "A*B", "x ", "x.", "\n"}) {
        selection bad{root, name};
        check(!valid_selection(bad) && !save_copy(bad, "unsafe").saved, "name restriction");
    }
    selection too_long{root, QString(127, QChar(0x00e9))};
    check(!valid_selection(too_long), "UTF-8 byte bound");
    selection nul{root, QString::fromUtf8("X\0Y", 3)};
    check(!valid_selection(nul), "embedded NUL");
    for (const auto& path : {QStringLiteral("/"), home + "X", home + "/..", home + "//foo"})
        check(!valid_folder(path), "folder boundary");
    check(valid_name(QStringLiteral("Notes α.txt")), "UTF-8 leaf");
    passed("workspace_and_utf8_bounds");

    const auto sub = root.path + "/Samples";
    check(!files.mkdir(sub.toUtf8().constData()), "samples");
    listing contents;
    check(scan({sub}, contents).isEmpty() && contents.items.isEmpty(), "empty folder");
    const auto samples = contents.current;
    for (int i = 0; i < 33; ++i)
        create(files, sub + QStringLiteral("/sample_%1").arg(i), QByteArray::number(i));
    check(scan(samples, contents).isEmpty() && contents.items.size() == 33, "multiple list pages");
    lost_reply = op::list;
    check(!scan(samples, contents).isEmpty() && contents.items.size() == 33, "ignore partial scan");
    lost_reply = op::close;
    check(!scan(samples, contents).isEmpty(), "surface directory close failure");
    passed("directory_paging_and_io_errors");

    auto before = find_file(samples, "sample_6");
    create(files, before.path(), "6");
    QByteArray unchanged = "original";
    check(!read_selected(before, unchanged).isEmpty() && unchanged == "original", "stale file identity");
    check(!rebind(before, "wrong") && rebind(before, "6"), "verify replacement before rebinding");
    read_fault_after = 0;
    check(!read_selected(before, unchanged).isEmpty() && unchanged == "original", "partial read rejected");
    lost_reply = op::close;
    check(!read_selected(before, unchanged).isEmpty() && unchanged == "original", "file close rejected");
    check(!files.rename(sub.toUtf8().constData(), (root.path + "/Archive").toUtf8().constData()) &&
          !files.mkdir(sub.toUtf8().constData()), "replace folder by name");
    selection stale{samples, "child.txt"};
    check(!scan(samples, contents).isEmpty() && !read_selected(before, unchanged).isEmpty() &&
          !save_copy(stale, "wrong").saved, "stale folder after rename");
    passed("file_and_parent_identity");

    selection empty{root, "empty.txt"};
    check(save_copy(empty, "").saved && empty.inode && read_back(root, empty.name).isEmpty(),
          "publish empty file");
    selection maximum{root, "Café full.txt"};
    QByteArray bytes(xos_editor::limit, 'x');
    bytes.replace(3797, 4, "test");
    check(save_copy(maximum, bytes).saved && read_back(root, maximum.name) == bytes, "1 MiB copy");
    selection oversized{root, "oversized.txt"};
    bytes += '!';
    check(!save_copy(oversized, bytes).saved && !oversized.inode, "refuse oversized save");
    create(files, oversized.path(), bytes);
    const auto large = find_file(root, oversized.name);
    check(!read_selected(large, unchanged).isEmpty() && unchanged == "original", "refuse oversized read");
    passed("empty_multichunk_and_oversize");

    selection collision{root, "EMPTY.TXT"};
    const auto start = publications;
    const auto conflict = save_copy(collision, "first");
    check(!conflict.saved && !conflict.unknown && publications == start &&
          read_back(root, "empty.txt").isEmpty(), "case insensitive conflict");
    intercept_name = true;
    selection raced{root, "race.txt"};
    const auto denied = save_copy(raced, "ours");
    check(!denied.saved && !denied.unknown && !intercept_name && publications == start + 1 &&
          read_back(root, "race.txt") == "other", "op45 rejects name created during staging");
    no_temporary_files(root);
    passed("no_replace_and_competing_creation");

    selection full{root, "full.txt"};
    write_calls = 0;
    write_fail_nth = 2;
    const auto failed = save_copy(full, QByteArray(6000, 'q'));
    check(!failed.saved && !failed.unknown && write_fail_nth == -1, "short staging write");
    xos::u32 size = 0, version = 0;
    check(files.stat(full.path().toUtf8().constData(), size, version) == i64(status::not_found),
          "failure never publishes a partial copy");
    lost_reply = op::sync;
    check(!save_copy(full, "flush").saved && !full.inode, "staging sync failure");
    no_temporary_files(root);
    passed("staging_failure_cleanup");

    selection unclear{root, "unknown.txt"};
    lost_reply = op::rename_noreplace;
    const auto result = save_copy(unclear, "committed");
    check(!result.saved && result.unknown && !unclear.inode && read_back(root, unclear.name) == "committed",
          "publisher reply lost after move");
    selection unsynced{root, "unsynced.txt"};
    lose_final_sync = true;
    const auto published = save_copy(unsynced, "pending sync");
    check(!published.saved && published.unknown && !unsynced.inode && !lose_final_sync &&
          read_back(root, unsynced.name) == "pending sync", "final sync lost after publication");
    no_temporary_files(root);
    passed("commit_outcome_unknown");

    listing previous;
    check(scan({sub}, previous).isEmpty(), "replacement directory");
    for (int i = 0; i <= max_entries; ++i)
        create(files, sub + QStringLiteral("/n%1").arg(i), "");
    check(!scan({sub}, previous).isEmpty() && previous.items.isEmpty(), "bounded listing");
    passed("folder_limit");
}

void ui_tests(client& files, const folder& root) {
    const auto docs = root.path + "/Documents";
    check(!files.mkdir(docs.toUtf8().constData()), "create Documents");
    const QByteArray note = "\xef\xbb\xbf" "Café λ\r\nnext";
    create(files, docs + "/input.txt", note);
    create(files, docs + "/invalid.txt", QByteArray("a\0b", 3));
    create(files, docs + "/other.txt", "other");
    listing docs_files;
    check(scan({docs}, docs_files).isEmpty(), "documents folder");
    const auto& documents = docs_files.current;
    editor window({});
    window.resize(640, 434);
    window.activateWindow();
    QTest::qWait(100);
    auto events = [] { QCoreApplication::processEvents(); QCoreApplication::processEvents(); };
    auto* path = window.findChild<QLineEdit*>("path");
    auto* document = window.findChild<QPlainTextEdit*>("document");
    auto* rows = window.findChild<QListWidget*>("picker_rows");
    auto* name = window.findChild<QLineEdit*>("picker_name");
    auto* feedback = window.findChild<QLabel*>("picker_feedback");
    check(path && document && rows && name && feedback, "editor controls");
    auto click = [&](QWidget* widget) {
        check(widget && widget->isVisible() && widget->isEnabled(), "button available");
        QTest::mouseClick(widget, Qt::LeftButton);
        events();
    };
    auto button = [&](const char* id) { click(window.findChild<QPushButton*>(id)); };
    auto select = [&](const QString& value) {
        const auto matches = rows->findItems(value, Qt::MatchExactly);
        check(matches.size() == 1, "expected picker row");
        rows->scrollToItem(matches.front());
        events();
        QTest::mouseClick(rows->viewport(), Qt::LeftButton, {}, rows->visualItemRect(matches.front()).center());
        events();
    };
    auto fill = [&](const char* value) {
        name->setFocus();
        name->selectAll();
        QTest::keyClicks(name, value);
        events();
    };
    auto confirm = [&](const QString& label) {
        for (auto* child : window.findChildren<QPushButton*>()) {
            if (child->isVisible() && child->text() == label) {
                click(child);
                return;
            }
        }
        check(false, "missing confirmation");
    };
    auto key = [&](Qt::Key code, Qt::KeyboardModifiers modifiers = {}) {
        check(qApp->focusWidget(), "no focused widget");
        QTest::keyClick(qApp->focusWidget(), code, modifiers);
        events();
    };
    auto switch_focus = [&](QWidget* original) {
        check(window.isActiveWindow() && original->hasFocus(), "picker focus before switching");
        QWidget peer;
        QLineEdit field(&peer);
        peer.show();
        peer.activateWindow();
        check(QTest::qWaitForWindowActive(&peer, 2000) && field.hasFocus() && !original->hasFocus(),
              "second window holds input focus");
#ifdef XOS_SESSION_APPEARANCE
        const int next_scheme = aurora::preferences().scheme == aurora::Scheme::midnight ? 1 : 0;
        const auto initial_text = document->toPlainText();
        const auto dirty = document->document()->isModified();
        qApp->setProperty("xosAppearanceScheme", next_scheme);
        events();
        check(int(aurora::preferences().scheme) == next_scheme && document->toPlainText() == initial_text &&
              document->document()->isModified() == dirty, "live appearance change while inactive");
#endif
        window.activateWindow();
        check(QTest::qWaitForWindowActive(&window, 2000) && original->hasFocus(),
              "picker regains input focus");
    };
    auto picture = [&](const char* filename) {
        events();
        check(window.grab().save(filename), "save host screenshot");
        check(window.width() == 640 && window.height() == 434, "picker enlarged the minimum window");
    };
    picture("editor.png");
    button("browse");
    check(rows->isVisible() && !path->isVisible() && !name->isVisible(), "inline picker");
    select("Documents");
    button("picker_accept");
    picture("browser.png");
    button("picker_up");
    select("Documents");
    key(Qt::Key_Return);
    check(rows->count() == 3, "open directory by keyboard");
    button("picker_cancel");
    check(document->hasFocus() && path->text().isEmpty(), "return to editor after cancel");
    key(Qt::Key_O, Qt::ControlModifier | Qt::ShiftModifier);
    select("input.txt");
    auto* selected = rows->currentItem();
    switch_focus(rows);
    check(rows->currentItem() == selected && selected && selected->isSelected() &&
          selected->text() == "input.txt", "current file survives focus changes");
    button("picker_accept");
    check(path->text() == docs + "/input.txt" && document->toPlainText() == QStringLiteral("Café λ\nnext"),
          "open selected UTF-8 with BOM and CRLF");
    key(Qt::Key_X);
    const auto edited = document->toPlainText();
    check(document->document()->isModified() && edited.startsWith('x'), "edit note");
    passed("browse_navigate_cancel_open");

    button("browse");
    select("other.txt");
    button("picker_accept");
    confirm("Cancel");
    check(document->toPlainText() == edited && path->text() == docs + "/input.txt" &&
          document->document()->isModified(), "guard cancellation");
    button("save_as");
    key(Qt::Key_Escape);
    check(document->hasFocus() && document->toPlainText() == edited, "Esc cancels picker");
    key(Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
    check(name->hasFocus() && name->selectedText() == "input.txt", "save as prefill");
    const auto save_hint = feedback->text();
    const auto document_cursor = document->textCursor();
    name->setSelection(1, 3);
    const auto cursor = name->cursorPosition();
    switch_focus(name);
    check(name->cursorPosition() == cursor && name->selectionStart() == 1 && name->selectedText() == "npu" &&
          document->textCursor().position() == document_cursor.position() &&
          document->textCursor().anchor() == document_cursor.anchor(),
          "filename selection and document cursor survive switching");
    key(Qt::Key_Return);
    check(feedback->text().contains("already in use") && rows->isVisible(), "visible save conflict");
    switch_focus(name);
    check(name->selectedText() == "input.txt" && feedback->text().contains("already in use"),
          "conflict and correction selection survive focus changes");
    fill("bad/name");
    check(feedback->text() == save_hint, "editing the filename dismisses the old conflict");
    key(Qt::Key_Return);
    check(feedback->text().contains("filename") && rows->isVisible(), "invalid name stays editable");
    select("other.txt");
    check(name->text() == "other.txt" && feedback->text() == save_hint, "new selection clears invalid name");
    fill("saved.txt");
    picture("save_as.png");
    button("picker_accept");
    check(document->hasFocus() && !document->document()->isModified() && path->text() == docs + "/saved.txt",
          "saved copy becomes current");
    check(read_back(documents, "input.txt") == note &&
          read_back(documents, "saved.txt") == QByteArray("\xef\xbb\xbf" "xCafé λ\r\nnext"),
          "original unchanged and encoding preserved");
    key(Qt::Key_Y);
    button("browse");
    select("other.txt");
    button("picker_accept");
    lost_reply = op::sync;
    confirm("Save and continue");
    check(document->document()->isModified() && document->toPlainText().startsWith("xy") &&
          path->text() == docs + "/saved.txt" && read_back(documents, "other.txt") == "other" &&
          read_back(documents, "saved.txt") == QByteArray("\xef\xbb\xbf" "xCafé λ\r\nnext"),
          "failed save keeps buffer, original and next document");
    confirm("Cancel");
    document->undo();
    events();
    check(!document->document()->isModified() && document->toPlainText() == edited, "undo to saved state");
    passed("dirty_guard_and_save_as");

    button("browse");
    select("invalid.txt");
    button("picker_accept");
    check(path->text() == docs + "/saved.txt" && document->toPlainText() == edited, "invalid text keeps note");
    button("browse");
    select("other.txt");
    create(files, docs + "/other.txt", "replaced");
    button("picker_accept");
    check(path->text() == docs + "/saved.txt" && document->toPlainText() == edited, "stale row refused");
    button("browse");
    button("picker_refresh");
    select("other.txt");
    button("picker_accept");
    check(document->toPlainText() == "replaced", "refresh sees replacement");
    key(Qt::Key_O, Qt::ControlModifier);
    check(path->hasFocus() && path->selectedText() == docs + "/other.txt", "legacy Ctrl+O");
    document->setFocus();
    key(Qt::Key_Y);
    create(files, docs + "/other.txt", "replaced");
    const int commits = publications;
    key(Qt::Key_S, Qt::ControlModifier);
    check(document->document()->isModified() && read_back(documents, "other.txt") == "replaced",
          "Ctrl+S detects replacement with identical bytes");
    passed("stale_selection_and_save_recheck");

    button("save_as");
    fill("unclear.txt");
    lost_reply = op::rename_noreplace;
    key(Qt::Key_Return);
    check(document->hasFocus() && document->document()->isModified() && path->text() == docs + "/other.txt",
          "unknown publication keeps original buffer");
    button("save_as");
    key(Qt::Key_S, Qt::ControlModifier);
    check(publications == commits + 1 && !rows->isVisible() && read_back(documents, "unclear.txt") == "yreplaced",
          "unknown outcome blocks retries");
    no_temporary_files(documents);
    passed("unknown_copy_blocks_replay");
}
}
