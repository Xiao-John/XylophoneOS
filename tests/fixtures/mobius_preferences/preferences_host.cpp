// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <QCoreApplication>
#include <QDir>
#include <QTemporaryDir>
#include "mock_files.hpp"
#include "../../../src/ports/qt6/editor/safe_file.hpp"

// Compile the product's Files path in both versions, with host Qt Core.
#define __XOS__ 1
#include "../../../src/ports/qt6/aurora/shell/preferences_codec.h"
#undef __XOS__

namespace {
using namespace fixture;
using namespace mobius::preferences;
static_assert(byte_limit == 4096);
#ifdef XOS_SESSION_APPEARANCE
static_assert(current_version == 2);
#else
static_assert(current_version == 1);
#endif

const QByteArray legacy = R"({"version":1,"icons":"Small","hour24":false,"sort":"Time"})";
const QByteArray modern = R"({"version":2,"scheme":"Daybreak","icons":"Large","list":true})";
const QList<op> one_read = {op::open, op::read_at, op::close};
const QList<op> two_reads = {op::open, op::read_at, op::read_at, op::close};
const QList<op> probe = {op::stat, op::open, op::close};
const QList<op> staged = {op::replace_begin, op::replace_chunk, op::replace_chunk, op::sync};

QJsonObject defaults() {
    QJsonObject data{{"wallpaper","Original"}, {"icons","Medium"}, {"autoHide",true},
                     {"weekday",true}, {"showDate",true}, {"hour24",true}, {"seconds",false},
                     {"date","yyyy/M/d"}, {"list",false}, {"sort","Name"}, {"extensions",true}};
    if constexpr (current_version == 2) data["scheme"] = "Midnight";
    return data;
}

void passed(const char* group) { std::printf("PASS %s\n", group); }

void rejected(const settings& data, const char* message) {
    check(!data.legacy && data.values == defaults() && data.error.contains(message) &&
          data.error.contains("Read only"), "failure must return defaults and a read-only diagnostic");
}

QJsonObject sized(qsizetype size) {
    auto data = defaults();
    QString path = QStringLiteral("/景色.png");
    data["wallpaper"] = QJsonObject{{"type", "image"}, {"path", path}};
    path += QString(size - encode(data).size(), 'a');
    data["wallpaper"] = QJsonObject{{"type", "image"}, {"path", path}};
    return data;
}

void format_tests() {
    const auto old = decode(legacy, defaults());
    check(old.error.isEmpty() && old.legacy == (current_version == 2) &&
          old.values["icons"] == "Small" && old.values["hour24"] == false &&
          old.values["sort"] == "Time" && old.values["weekday"] == true, "decode v1 plus missing defaults");
    if constexpr (current_version == 2) check(old.values["scheme"] == "Midnight", "v1 default scheme");
    else check(!old.values.contains("scheme"), "v1 has no theme field");
    const auto latest = decode(modern, defaults());
    if constexpr (current_version == 2) {
        check(latest.error.isEmpty() && !latest.legacy && latest.values["scheme"] == "Daybreak" &&
              latest.values["icons"] == "Large" && latest.values["list"] == true, "v2 controls");
    } else rejected(latest, "newer");
    for (auto key = choices.constBegin(); key != choices.constEnd(); ++key) {
        if (!defaults().contains(key.key())) continue;
        for (const auto& value : key.value()) {
            auto expected = defaults();
            expected[key.key()] = value;
            const auto roundtrip = decode(encode(expected), defaults());
            check(roundtrip.error.isEmpty() && !roundtrip.legacy && roundtrip.values == expected, "choice round trip");
        }
    }
    for (const auto& key : defaults().keys()) {
        if (!defaults()[key].isBool()) continue;
        auto expected = defaults();
        expected[key] = !expected.value(key).toBool();
        check(decode(encode(expected), defaults()).values == expected, "boolean round trip");
        expected[key] = 1;
        rejected(decode(encode(expected), defaults()), "Invalid");
    }
    passed("versions_and_choices");

    for (const auto& type : {"image", "video"}) {
        auto expected = defaults();
        expected["wallpaper"] = QJsonObject{{"type", type}, {"path", QStringLiteral("/壁纸/海:山 1E+0-🌙.png")}};
        check(decode(encode(expected), defaults()).values == expected, "absolute media path round trip");
    }
    const auto escaped = decode(R"({"ver\u0073ion":1,"wallpaper":{"type":"image","path":"\/a:\"b\\c\uD83C\uDF19"}})",
                                defaults());
    check(escaped.error.isEmpty() && escaped.values["wallpaper"].toObject()["path"] ==
          QStringLiteral("/a:\"b\\c🌙"), "quoted colon and paired surrogate");
    passed("media_and_escapes");

    const QList<QByteArray> invalid = {
        "", "[]", "null", "{", "{}", "{\"version\":1}x", R"({"version":"1"})", R"({"version":true})",
        R"({"version":0})", R"({"version":-1})", R"({"version":+1})", R"({"version":01})",
        R"({"version":1.5})", R"({"version":1.})", R"({"version":1.e0})", R"({"version":.1e1})",
        R"({"version":1.0})", R"({"version":1e0})", R"({"version":1E+0})", R"({"version":10e-1})",
        R"({"version":1.0000000000000000000000000000000001})", R"({"version":1,"other":1})",
        R"({"version":1,"scheme":"Daybreak"})", R"({"version":1,"icons":false})",
        R"({"version":1,"icons":"medium"})", R"({"version":1,"sort":"Version"})",
        R"({"version":1,"date":"arbitrary"})", R"({"version":1,"wallpaper":"Red"})",
        R"({"version":1,"wallpaper":[]})", R"({"version":1,"wallpaper":{"type":"image"}})",
        R"({"version":1,"wallpaper":{"type":"image","path":"/a","extra":0}})",
        R"({"version":1,"wallpaper":{"type":"audio","path":"/a"}})",
        R"({"version":1,"wallpaper":{"type":"image","path":"relative"}})",
        R"({"version":1,"wallpaper":{"type":"image","path":":/resource"}})",
        R"({"version":1,"wallpaper":{"type":"image","path":"/a\u0000b"}})",
        R"({"version":1,"wallpaper":{"type":"image","path":"/a\q"}})",
        R"({"version":1,"wallpaper":{"type":"image","path":"/a\u00xz"}})",
        R"({"version":1,"wallpaper":{"type":"image","path":"/a\uD800"}})",
        R"({"version":1,"wallpaper":{"type":"image","path":"/a\uDC00"}})",
        R"({"version":3,"version":1})", R"({"version":3,"ver\u0073ion":1})",
        R"({"version":1,"wallpaper":{"type":"image","path":"/a","path":"/b"}})",
        R"({"version":1,"icons":"Large","icons":"Small"})",
        QByteArray("{\"version\":1,\"wallpaper\":{\"type\":\"image\",\"path\":\"/\xff\"}}"),
        QByteArray("{\"version\":1,\"wallpaper\":{\"type\":\"image\",\"path\":\"/a\nb\"}}"),
        legacy + QByteArray(1, '\0')
    };
    for (const auto& bytes : invalid) rejected(decode(bytes, defaults()), "Invalid");
    if constexpr (current_version == 2) {
        for (const auto& bytes : {R"({"version":2})", R"({"version":2,"scheme":"Unknown"})",
                                 R"({"version":2,"scheme":null})",
                                 R"({"version":2,"scheme":"Daybreak","scheme":"Midnight"})"})
            rejected(decode(bytes, defaults()), "Invalid");
    }
    passed("strict_format_and_duplicate_keys");

    const auto exact = sized(4096);
    const auto full = encode(exact);
    check(full.size() == 4096 && decode(full, defaults()).values == exact, "4096 UTF-8 bytes accepted");
    check(encode(sized(4097)).isEmpty(), "4097 UTF-8 bytes cannot be encoded");
    rejected(decode(full + ' ', defaults()), "4 KiB");
    passed("encoded_size_boundary");
}

void load_tests() {
    files.reset();
    const auto fresh = load(files.path, defaults());
    files.expect({op::open});
    check(fresh.error.isEmpty() && !fresh.legacy && fresh.values == defaults() &&
          !QFileInfo::exists(files.path), "missing settings allow initialization without implicit writes");
    files.reset(QByteArray(""));
    rejected(load(files.path, defaults()), "Invalid");
    files.expect({op::open, op::close});
    for (const auto& path : {QString("relative"), QString("/") + QString(85, QChar(0x6c49)),
                             files.path + QChar::Null + "suffix"}) {
        files.reset(legacy);
        rejected(load(path, defaults()), "Cannot read");
        const auto save = xos_editor::save(path, legacy);
        check(!save.saved && !save.unknown && !files.sessions, "reject invalid paths before contacting Files");
        files.expect({});
    }
    const auto original_path = files.path;
    files.path += QString(file::max_name - 1 - files.path.toUtf8().size(), 'x');
    files.reset(legacy);
    check(load(files.path, defaults()).error.isEmpty(), "255-byte UTF-8 path accepted");
    files.expect(one_read);
    files.reset();
    files.path = original_path;
    passed("missing_empty_and_paths");

    for (const auto& bytes : {modern, QByteArray("{\"version\":99}"), QByteArray("{\"version\":1,\"icons\":5}")}) {
        files.reset(bytes);
        const auto data = load(files.path, defaults());
        files.expect(one_read);
        if (bytes == modern && current_version == 2)
            check(data.error.isEmpty() && data.values["scheme"] == "Daybreak", "load v2");
        else rejected(data, bytes.startsWith("{\"version\":1,") ? "Invalid" : "newer");
        check(files.disk() == bytes, "loading must not replace preferences");
    }
    passed("newer_format_read_only");

    const auto bytes = encode(sized(4096));
    files.reset(bytes, fault::switch_after_pin);
    const auto stable = load(files.path, defaults());
    files.expect(two_reads);
    check(stable.error.isEmpty() && stable.values == sized(4096) && files.read_pos == 4096 &&
          files.disk() != bytes, "only one pinned version across the chunk boundary");
    for (auto mode : {fault::none, fault::huge_length}) {
        files.reset(bytes + ' ', mode);
        rejected(load(files.path, defaults()), "4 KiB");
        files.expect(two_reads);
        check(files.read_pos == 4097, "bounded sentinel byte for oversized input");
    }
    passed("pinned_snapshot_and_size_boundary");

    for (auto mode : {fault::no_session, fault::pin_denied, fault::pin_busy, fault::read_failed,
                      fault::short_first, fault::short_second, fault::bad_length, fault::close_failed}) {
        files.reset(bytes, mode);
        rejected(load(files.path, defaults()), "Cannot read");
        if (mode == fault::no_session) files.expect({});
        else if (mode == fault::pin_denied || mode == fault::pin_busy) files.expect({op::open});
        else if (mode == fault::short_second || mode == fault::close_failed) files.expect(two_reads);
        else files.expect(one_read);
        check(files.disk() == bytes, "pin failure never writes defaults");
    }
    passed("pin_errors_and_short_reads");
}

void save_tests() {
    files.reset(legacy);
    const auto before = load(files.path, defaults());
    files.expect(one_read);
    check(before.error.isEmpty() && files.disk() == legacy, "no migration on read");
    auto next = before.values;
    next["weekday"] = false;
    const auto bytes = encode(next);
    check(QJsonDocument::fromJson(bytes).object()["version"] == current_version, "save current version");
    files.reset(legacy);
    const auto saved = xos_editor::save(files.path, bytes);
    const auto write = probe + QList<op>{op::replace_begin, op::replace_chunk, op::sync, op::replace_commit, op::sync};
    files.expect(write);
    check(saved.saved && !saved.unknown && files.disk() == bytes, "explicit save persists preferences");
    const auto after = load(files.path, defaults());
    files.expect(write + one_read);
    check(after.error.isEmpty() && !after.legacy && after.values == next, "reopen committed preferences");
    const auto full = encode(sized(4096));
    files.reset();
    const auto created = xos_editor::save(files.path, full);
    files.expect(QList<op>{op::stat} + staged + QList<op>{op::replace_commit, op::sync});
    check(created.saved && !created.unknown && files.disk() == full, "create and verify 4096-byte file");
    passed("explicit_save_and_reopen");

    for (auto mode : {fault::no_session, fault::stat_denied, fault::write_denied, fault::close_failed,
                      fault::no_space, fault::first_chunk, fault::second_chunk, fault::staging_sync}) {
        files.reset(legacy, mode);
        const auto failed = xos_editor::save(files.path, full);
        check(!failed.saved && !failed.unknown && !failed.message.isEmpty() &&
              files.disk() == legacy && !files.published, "pre-commit failure must preserve prior bytes");
        if (mode == fault::no_session) files.expect({});
        else if (mode == fault::stat_denied) files.expect({op::stat});
        else if (mode == fault::write_denied) files.expect({op::stat, op::open});
        else if (mode == fault::close_failed) files.expect(probe);
        else if (mode == fault::no_space) files.expect(probe + QList<op>{op::replace_begin});
        else {
            const auto count = mode == fault::first_chunk ? 2 : mode == fault::second_chunk ? 3 : 4;
            files.expect(probe + staged.mid(0, count) + QList<op>{op::replace_abort});
        }
    }
    passed("save_probe_and_staging_failures");

    for (auto mode : {fault::commit_failed, fault::commit_lost, fault::final_sync,
                      fault::missing_readback, fault::changed_readback}) {
        files.reset(legacy, mode);
        const auto failed = xos_editor::save(files.path, full);
        check(!failed.saved && failed.unknown && !failed.message.isEmpty(), "indeterminate save");
        auto sequence = probe + staged + QList<op>{op::replace_commit};
        if (mode != fault::commit_lost && mode != fault::commit_failed) sequence.append(op::sync);
        files.expect(sequence);
        check(files.published == (mode != fault::commit_failed), "simulated disk state");
        if (mode == fault::missing_readback) check(!QFileInfo::exists(files.path), "missing after commit");
        else if (mode == fault::changed_readback)
            check(files.disk().size() == full.size() && files.disk() != full, "same-size readback mismatch");
        else check(files.disk() == (files.published ? full : legacy), "uncertain result must not retry");
    }
    passed("unknown_commit_sync_and_readback");
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir directory(QDir::current().filePath("preferences_XXXXXX"));
    check(directory.isValid(), "create private directory");
    files.path = directory.filePath("preferences.json");
    check(files.path.toUtf8().size() < xos::file::max_name, "use a shorter output path");
    format_tests();
    load_tests();
    save_tests();
    std::printf("PASS preferences v%d Qt %s\n", current_version, qVersion());
}
