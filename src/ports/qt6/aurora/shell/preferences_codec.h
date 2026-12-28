// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#ifdef __XOS__
#include <xos/file_client.hpp>
#else
#include <QFile>
#endif

namespace mobius::preferences {
inline constexpr qsizetype byte_limit = 4096;
#ifdef XOS_SESSION_APPEARANCE
inline constexpr int current_version = 2;
#else
inline constexpr int current_version = 1;
#endif
inline const QHash<QString, QStringList> choices = {
    {"wallpaper", {"Original", "Mist", "Ocean", "Dusk"}}, {"icons", {"Small", "Medium", "Large"}},
    {"date", {"yyyy/M/d", "dd/MM/yyyy", "MM/dd/yyyy"}}, {"sort", {"Name", "Size", "Time"}},
    {"scheme", {"Midnight", "Daybreak"}}
};

inline bool valid_media(const QJsonObject& media) {
    const QString path = media["path"].toString();
    return media.size() == 2 && (media["type"] == "image" || media["type"] == "video") &&
           path.isValidUtf16() && !path.contains(QChar::Null) && QFileInfo(path).isAbsolute() &&
           !path.startsWith(':');
}

// Qt keeps the last value of duplicate keys and accepts some non-JSON escapes.
// The only nested object allowed here is wallpaper. A discarded key anywhere
// therefore leaves an extra colon outside a string, including escaped key names.
inline bool valid_members(const QByteArray& bytes, const QJsonObject& data) {
    if (!bytes.isValidUtf8()) return false;
    qsizetype members = 0;
    bool inside = false;
    for (qsizetype i = 0; i < bytes.size(); ++i) {
        const char c = bytes.at(i);
        if (c == '"') { inside = !inside; continue; }
        if (!inside) {
            if (c == ':') ++members;
            // This format has a single number, an unsigned integral version.
            // Do not coerce fractions or exponent notation through a double.
            if (c == '.' || c == '+' || c == '-') return false;
            if (c >= '0' && c <= '9') {
                const auto start = i;
                while (i + 1 < bytes.size() && bytes.at(i + 1) >= '0' && bytes.at(i + 1) <= '9') ++i;
                if (i > start && c == '0') return false;
                if (i + 1 < bytes.size() && (bytes.at(i + 1) == 'e' || bytes.at(i + 1) == 'E')) return false;
            }
            continue;
        }
        if (static_cast<unsigned char>(c) < 0x20) return false;
        if (c != '\\') continue;
        if (++i == bytes.size()) return false;
        switch (bytes.at(i)) {
        case '"': case '/': case '\\': case 'b': case 'f': case 'n': case 'r': case 't': break;
        case 'u':
            for (int j = 0; j < 4; ++j) {
                if (++i == bytes.size()) return false;
                const auto digit = bytes.at(i);
                if (!((digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f') ||
                      (digit >= 'A' && digit <= 'F'))) return false;
            }
            break;
        default: return false;
        }
    }
    return !inside && members == data.size() + data["wallpaper"].toObject().size();
}

struct settings {
    QJsonObject values;
    QString error;
    bool legacy = false;
};

inline settings decode(const QByteArray& bytes, const QJsonObject& defaults) {
    if (bytes.size() > byte_limit) return {defaults, "Preferences exceed 4 KiB. Read only."};
    const auto invalid = [&] { return settings{defaults, "Invalid preferences. Read only."}; };
    const auto document = QJsonDocument::fromJson(bytes);
    if (!document.isObject()) return invalid();
    const auto data = document.object();
    if (!valid_members(bytes, data)) return invalid();
    const auto version = data["version"].toInt(-1);
    if (version > current_version) return {defaults, "Preferences use a newer format. Read only."};
    if (version < 1 || (version == 2) != data.contains("scheme")) return invalid();

    auto next = defaults;
    for (auto it = data.constBegin(); it != data.constEnd(); ++it) {
        const auto key = it.key();
        if (key == "version") continue;
        if (!defaults.contains(key)) return invalid();
        const auto value = it.value();
        if (key == "wallpaper" && value.isObject()) {
            if (!valid_media(value.toObject())) return invalid();
        } else if (defaults[key].isBool()) {
            if (!value.isBool()) return invalid();
        } else if (!choices.value(key).contains(value.toString())) return invalid();
        next[key] = value;
    }
    return {next, {}, version < current_version};
}

inline settings load(const QString& path, const QJsonObject& defaults) {
    const auto failed = [&] { return settings{defaults, "Cannot read preferences. Read only."}; };
#ifdef __XOS__
    using namespace xos;
    file::client files{};
    const auto name = path.toUtf8();
    if (!path.startsWith('/') || name.contains('\0') || name.size() >= file::max_name ||
        !files.init()) return failed();
    u32 handle = 0, length = 0, version = 0;
    const auto rc = files.open(name.constData(), file::read_only | file::open_pin, handle, length, version);
    if (rc == i64(file::status::not_found)) return {defaults, {}};
    if (rc) return failed();
    QByteArray bytes(qMin(qsizetype(length), byte_limit + 1), Qt::Uninitialized);
    u32 pos = 0;
    while (pos < u32(bytes.size())) {
        const auto n = qMin(u32(bytes.size()) - pos, file::response_data_size);
        if (files.read_at(handle, bytes.data() + pos, n, pos) != n) break;
        pos += n;
    }
    if (files.close(handle) || pos != u32(bytes.size())) return failed();
#else
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (!file.exists() && !QFileInfo(path).isSymLink()) return {defaults, {}};
        return failed();
    }
    const auto bytes = file.read(byte_limit + 1);
    if (file.error() != QFileDevice::NoError) return failed();
#endif
    return decode(bytes, defaults);
}

inline QByteArray encode(QJsonObject data) {
    data["version"] = current_version;
    const auto bytes = QJsonDocument(data).toJson(QJsonDocument::Compact);
    return bytes.size() <= byte_limit ? bytes : QByteArray{};
}
} // namespace mobius::preferences
