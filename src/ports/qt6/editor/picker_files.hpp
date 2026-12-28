// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include "safe_file.hpp"
#include <QtCore/QList>
#include <QtCore/QRandomGenerator>
#include <algorithm>

namespace xos_editor::picker {

using xos::i64;
using xos::u32;
using xos::file::client;
using xos::file::status;

// This is the same work-disk home that Mobius Files presents. The UI grants
// no additional access. Each operation goes through this process's Files session.
inline const QString users_root = QStringLiteral("/Users");
inline const QString home = users_root + QStringLiteral("/Developer");
inline constexpr int max_entries = 256;

struct folder {
    QString path = home;
    u32 inode = 0;
};

struct selection {
    folder parent;
    QString name;
    u32 inode = 0;
    QString path() const { return parent.path + '/' + name; }
};

struct item {
    QString name;
    u32 inode;
    bool directory;
};

struct listing {
    folder current;
    QList<item> items;
};

inline bool valid_name(const QString& name) {
    if (name.isEmpty() || name.endsWith('.') || name.endsWith(' ') ||
        QString::fromUtf8(name.toUtf8()) != name) return false;
    for (const auto c : name) {
        if (c.category() == QChar::Other_Control || c.category() == QChar::Other_Format ||
            QStringLiteral("/\\:*?\"<>|").contains(c)) return false;
    }
    return true;
}

inline bool valid_folder(const QString& path) {
    if (path == home) return true;
    if (!path.startsWith(home + '/') || path.toUtf8().size() >= xos::file::max_name) return false;
    for (const auto& part : path.mid(home.size() + 1).split('/'))
        if (!valid_name(part)) return false;
    return true;
}

inline bool valid_selection(const selection& file) {
    return file.parent.inode && valid_folder(file.parent.path) && valid_name(file.name) &&
           file.path().toUtf8().size() < xos::file::max_name;
}

inline bool matches(client& files, const QByteArray& path, u32 inode, bool directory) {
    u32 size = 0, flags = 0, id = 0;
    return inode && !files.stat_info(path.constData(), size, flags, id) && inode == id &&
           !(flags & xos::file::stat_unlinked) && bool(flags & xos::file::stat_is_directory) == directory;
}

inline QString reason(i64 rc) {
    switch (static_cast<status>(rc)) {
    case status::exists: return QStringLiteral("Name already in use. Choose another name.");
    case status::no_space: return QStringLiteral("Disk full. Free space and try again.");
    case status::access_denied:
    case status::read_only_volume: return QStringLiteral("Access denied.");
    case status::busy: return QStringLiteral("File in use. Close it and try again.");
    case status::not_found: return QStringLiteral("No longer available. Refresh the folder.");
    default: return QStringLiteral("File service error (%1).").arg(rc);
    }
}

inline QString scan(const folder& wanted, listing& result) {
    if (!valid_folder(wanted.path)) return QStringLiteral("Folder outside this workspace.");
    client files{};
    if (!files.init()) return QStringLiteral("File service unavailable.");
    const auto path = wanted.path.toUtf8();
    u32 handle = 0, size = 0, flags = 0, id = 0;
    auto rc = files.open(path.constData(), xos::file::read_only | xos::file::open_directory,
                         handle, size, flags);
    if (rc) {
        if (rc == i64(status::not_found) && wanted.path == home)
            return QStringLiteral("Home is not ready. Refresh after Files starts.");
        return reason(rc);
    }
    listing found;
    auto collect = [&]() -> QString {
        rc = files.fstat(handle, size, flags, id);
        if (rc) return reason(rc);
        if (!id || !(flags & xos::file::stat_is_directory) || (wanted.inode && wanted.inode != id))
            return QStringLiteral("Folder changed. Refresh to continue.");
        found.current = {wanted.path, id};
        u32 cursor = 0;
        do {
            xos::file::entry page[16];
            const auto previous = cursor;
            u32 count = 0;
            rc = files.list(handle, page, 16, count, cursor);
            if (rc) return reason(rc);
            if (cursor && (!count || cursor <= previous))
                return QStringLiteral("Incomplete folder listing.");
            if (found.items.size() + count > max_entries)
                return QStringLiteral("Folder exceeds the %1-item limit. Use Open path.").arg(max_entries);
            for (u32 index = 0; index < count; ++index) {
                const auto& row = page[index];
                const auto name = QString::fromUtf8(row.name);
                const auto child = (wanted.path + '/' + name).toUtf8();
                if (!valid_name(name) || name.toUtf8() != row.name || child.size() >= xos::file::max_name)
                    return QStringLiteral("Unsupported name in this folder. Use Open path.");
                u32 child_id = 0;
                rc = files.stat_info(child.constData(), size, flags, child_id);
                if (rc) return reason(rc);
                if (!child_id || bool(flags & xos::file::stat_is_directory) != row.directory ||
                    flags & xos::file::stat_unlinked)
                    return QStringLiteral("Folder contents changed. Refresh to continue.");
                found.items.append({name, child_id, row.directory});
            }
        } while (cursor);
        if (!matches(files, path, id, true)) return QStringLiteral("Folder moved. Refresh to continue.");
        return {};
    };
    const auto failure = collect();
    rc = files.close(handle);
    if (!failure.isEmpty()) return failure;
    if (rc) return reason(rc);
    std::sort(found.items.begin(), found.items.end(), [](const item& a, const item& b) {
        if (a.directory != b.directory) return a.directory;
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    result = std::move(found);
    return {};
}

// Pin, check and read the same object. Keep the destination unchanged on
// partial reads, close errors or a path now pointing to a different object.
inline QString read_pin(client& files, const selection& file, QByteArray& out, u32* keep = nullptr) {
    if (!file.inode || !valid_selection(file)) return QStringLiteral("Select a file in Home.");
    const auto parent = file.parent.path.toUtf8(), path = file.path().toUtf8();
    if (!matches(files, parent, file.parent.inode, true))
        return QStringLiteral("Folder changed. Refresh to continue.");
    u32 handle = 0, size = 0, flags = 0, id = 0;
    auto rc = files.open(path.constData(), xos::file::read_only | xos::file::open_pin,
                         handle, size, flags);
    if (rc) return reason(rc);
    QByteArray data;
    auto load = [&]() -> QString {
        rc = files.fstat(handle, size, flags, id);
        if (rc) return reason(rc);
        if (id != file.inode || flags & (xos::file::stat_unlinked | xos::file::stat_is_directory))
            return QStringLiteral("File changed. Refresh to continue.");
        if (size > limit) return QStringLiteral("File exceeds 1 MiB editor limit.");
        data.resize(size);
        for (u32 offset = 0; offset < size;) {
            const auto n = qMin(size - offset, xos::file::response_data_size);
            const auto got = files.read(handle, data.data() + offset, n);
            if (got != n) return got < 0 ? reason(got) : QStringLiteral("Incomplete file read.");
            offset += n;
        }
        if (!matches(files, path, id, false) || !matches(files, parent, file.parent.inode, true))
            return QStringLiteral("File moved. Refresh to continue.");
        return {};
    };
    const auto failure = load();
    if (keep && failure.isEmpty()) *keep = handle;
    else if ((rc = files.close(handle)) && failure.isEmpty()) return reason(rc);
    if (!failure.isEmpty()) return failure;
    out = std::move(data);
    return {};
}

inline QString read_selected(const selection& file, QByteArray& out) {
    client files{};
    if (!files.init()) return QStringLiteral("File service unavailable.");
    return read_pin(files, file, out);
}

// Ordinary Ctrl+S replaces the original inode. Rebind the picker only to the
// verified bytes at its selected name after a successful save.
inline bool rebind(selection& file, const QByteArray& bytes) {
    client files{};
    selection next = file;
    u32 size = 0, flags = 0;
    QByteArray actual;
    if (!files.init() || !valid_selection(file) ||
        files.stat_info(file.path().toUtf8().constData(), size, flags, next.inode) ||
        !read_pin(files, next, actual).isEmpty() || actual != bytes) return false;
    file.inode = next.inode;
    return true;
}

// Save as always creates a new name. A directory listing or a stat check
// cannot prevent a competing creator. Only Files op45 performs that decision.
inline SaveResult save_copy(selection& file, const QByteArray& bytes) {
    if (file.inode || !valid_selection(file))
        return {false, false, QStringLiteral("Use a new filename within 255 UTF-8 path bytes.")};
    if (bytes.size() > limit) return {false, false, QStringLiteral("File exceeds 1 MiB editor limit.")};
    client files{};
    if (!files.init()) return {false, false, QStringLiteral("File service unavailable.")};
    const auto parent = file.parent.path.toUtf8(), target = file.path().toUtf8();
    if (!matches(files, parent, file.parent.inode, true))
        return {false, false, QStringLiteral("Folder changed. Refresh to continue.")};
    u32 handle = 0, size = 0, flags = 0, inode = 0;
    auto rc = files.stat_info(target.constData(), size, flags);
    if (rc != i64(status::not_found)) return {false, false, reason(rc ? rc : i64(status::exists))};

    // Bounded, exclusive 8.3 scratch name in the selected directory. Keep the
    // actual inode through verification, publication, final sync and readback.
    selection stage{file.parent, {}};
    QByteArray scratch;
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        stage.name = QStringLiteral("NT%1.TMP").arg(QRandomGenerator::global()->generate() & 0xffffffu,
                                                   6, 16, QChar('0')).toUpper();
        if (!valid_selection(stage))
            return {false, false, QStringLiteral("Choose a shorter folder path for staging.")};
        if (stage.name.compare(file.name, Qt::CaseInsensitive) == 0) continue;
        scratch = stage.path().toUtf8();
        rc = files.open(scratch.constData(), xos::file::write_only | xos::file::open_create |
                        xos::file::open_exclusive, handle, size, flags);
        if (!rc) break;
        if (rc != i64(status::exists)) return {false, false, reason(rc)};
    }
    if (!handle) return {false, false, QStringLiteral("Cannot reserve a temporary file.")};
    auto abandon = [&](QString message) -> SaveResult {
        if (!matches(files, scratch, stage.inode, false) || files.remove(scratch.constData()) || files.sync())
            message += QStringLiteral(" Check %1 for temporary data.").arg(stage.name);
        return {false, false, message};
    };
    rc = files.fstat(handle, size, flags, inode);
    if (!rc && inode && !size && !(flags & (xos::file::stat_is_directory | xos::file::stat_unlinked))) {
        stage.inode = inode;
        for (u32 offset = 0; offset < u32(bytes.size());) {
            const auto n = qMin(u32(bytes.size()) - offset, xos::file::request_data_size);
            const auto wrote = files.write(handle, bytes.constData() + offset, n);
            if (wrote != n) { rc = wrote < 0 ? wrote : i64(status::no_space); break; }
            offset += n;
        }
        if (!rc) rc = files.sync();
    } else if (!rc) rc = i64(status::io);
    const auto closed = files.close(handle);
    if (rc || closed) return abandon(reason(rc ? rc : closed));

    QByteArray verified;
    u32 pin = 0;
    const auto error = read_pin(files, stage, verified, &pin);
    if (!error.isEmpty()) return abandon(error);
    if (verified != bytes) {
        files.close(pin);
        return abandon(QStringLiteral("Temporary data did not match. Keep editing."));
    }
    rc = files.rename_noreplace(scratch.constData(), target.constData());
    const auto released = files.close(pin);
    if (rc && rc != i64(status::io) && rc != xos::file::transport_timeout) return abandon(reason(rc));
    selection published = file;
    published.inode = stage.inode;
    if (rc || released || files.sync() || !read_pin(files, published, verified).isEmpty() || verified != bytes)
        return {false, true, QStringLiteral("Save outcome unknown. Check the file before retrying.")};
    file.inode = published.inode;
    return {true, false, QStringLiteral("Saved, synced and byte-verified")};
}

} // namespace xos_editor::picker
