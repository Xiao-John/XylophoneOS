// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include <QFile>
#include <QFileInfo>
#include <QList>
#include <xos/file_client.hpp>
#include <xos/sdk.hpp>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fixture {
using namespace xos;
using file::op;
using file::status;

inline void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", what);
        std::exit(1);
    }
}

enum class fault {
    none, no_session, pin_denied, pin_busy, switch_after_pin, huge_length, read_failed,
    short_first, short_second, bad_length, close_failed, stat_denied, write_denied,
    no_space, first_chunk, second_chunk, staging_sync, commit_failed, commit_lost,
    final_sync, changed_readback, missing_readback
};

// Use the production SDK and a private in-process Files endpoint. Only a
// commit publishes staged bytes for the editor's ordinary QFile readback.
struct mock_files {
    QString path;
    fault inject = fault::none;
    QList<op> calls;
    file::response reply{};
    QByteArray pinned, staged;
    u32 read_pos = 0, target_size = 0, sessions = 0;
    bool pending = false, opened = false, staging = false, published = false;
    static constexpr u32 handle = 57;

    void put(const QByteArray& data) const {
        QFile file(path);
        check(file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.flush(),
              "write private fixture file");
    }
    QByteArray disk() const {
        QFile file(path);
        check(file.open(QIODevice::ReadOnly), "read private fixture file");
        const auto bytes = file.readAll();
        check(file.error() == QFileDevice::NoError, "read complete fixture bytes");
        return bytes;
    }
    void reset(const QByteArray& initial = {}, fault mode = fault::none) {
        check(!pending && !opened && !staging, "release reply, handle and staged replacement");
        calls.clear();
        pinned.clear();
        staged.clear();
        read_pos = target_size = sessions = 0;
        published = false;
        inject = mode;
        if (!initial.isNull()) put(initial);
        else if (QFileInfo::exists(path)) check(QFile::remove(path), "remove private fixture file");
    }
    void expect(const QList<op>& sequence) const {
        check(calls == sequence && !pending && !opened && !staging, "Files order or resource drift");
    }

    status serve(const file::request& in) {
        const auto action = op(in.operation);
        calls.append(action);
        if (action == op::stat || action == op::open || action == op::replace_begin)
            check(in.name_length < file::max_name && QByteArray(in.name, in.name_length) == path.toUtf8(),
                  "Files request for a different path");
        switch (action) {
        case op::stat:
            if (inject == fault::stat_denied) return status::access_denied;
            if (!QFileInfo::exists(path)) return status::not_found;
            reply.value = disk().size();
            return status::ok;
        case op::open:
            check(!opened && !staging, "only one open description");
            if (in.flags == (file::read_only | file::open_pin)) {
                if (inject == fault::pin_denied) return status::access_denied;
                if (inject == fault::pin_busy) return status::busy;
            } else {
                check(in.flags == file::read_write && calls.first() == op::stat,
                      "write probe must not create or truncate");
                if (inject == fault::write_denied) return status::read_only_volume;
            }
            if (!QFileInfo::exists(path)) return status::not_found;
            opened = true;
            pinned = disk();
            if (inject == fault::switch_after_pin) put("{\"version\":99}");
            reply.handle = handle;
            reply.value = inject == fault::huge_length ? file::fat32_max_file_bytes : u32(pinned.size());
            return status::ok;
        case op::read_at: {
            check(opened && in.handle == handle && in.offset == read_pos &&
                  in.length && in.length <= file::response_data_size && in.offset + in.length <= 4097 &&
                  in.offset + in.length <= u64(pinned.size()), "bounded offset read on the same pin");
            if (inject == fault::read_failed) return status::io;
            u32 count = in.length;
            if ((inject == fault::short_first && !read_pos) ||
                (inject == fault::short_second && read_pos)) --count;
            std::memcpy(reply.data, pinned.constData() + read_pos, count);
            read_pos += count;
            reply.length = count;
            reply.value = count + (inject == fault::bad_length);
            return status::ok;
        }
        case op::close:
            check(opened && in.handle == handle, "close the same description once");
            opened = false;
            return inject == fault::close_failed ? status::io : status::ok;
        case op::replace_begin:
            check(!opened && !staging && !published && in.length <= 4096, "bounded single replacement");
            if (inject == fault::no_space) return status::no_space;
            staging = true;
            target_size = in.length;
            return status::ok;
        case op::replace_chunk:
            check(staging && in.offset == u64(staged.size()) && in.length &&
                  in.length <= file::request_data_size && in.offset + in.length <= target_size,
                  "contiguous staging chunks");
            if ((inject == fault::first_chunk && !in.offset) ||
                (inject == fault::second_chunk && in.offset)) return status::no_space;
            staged.append(reinterpret_cast<const char*>(in.data), in.length);
            return status::ok;
        case op::replace_abort:
            check(staging && !published, "abort only before commit");
            staging = false;
            staged.clear();
            return status::ok;
        case op::sync:
            check(staging != published, "sync before or after publication");
            if (staging) return inject == fault::staging_sync ? status::io : status::ok;
            if (inject == fault::final_sync) return status::io;
            if (inject == fault::changed_readback) put(QByteArray(staged.size(), 'x'));
            if (inject == fault::missing_readback) check(QFile::remove(path), "lose readback target");
            return status::ok;
        case op::replace_commit:
            check(staging && !published && staged.size() == target_size && calls.size() >= 2 &&
                  calls.at(calls.size() - 2) == op::sync, "sync complete replacement before commit");
            staging = false;
            if (inject == fault::commit_failed) return status::io;
            put(staged);
            published = true;
            return inject == fault::commit_lost ? status::io : status::ok;
        default:
            check(false, "unexpected Files operation");
            return status::invalid;
        }
    }
};
inline mock_files files;
} // namespace fixture

namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    using namespace fixture;
    if (number == 6) return 17;
    if (number == sys_ipc_handles) {
        ++files.sessions;
        if (files.inject == fault::no_session) return -1;
        auto* out = reinterpret_cast<u32*>(first);
        out[0] = 100;
        out[1] = 101;
        return 0;
    }
    if (number == 4) {
        check(!files.pending && first == 100 && third == sizeof(file::request), "send Files request");
        const auto& in = *reinterpret_cast<const file::request*>(second);
        check(in.magic == file::request_magic && in.version == file::abi_version && in.request_id,
              "Files request header");
        files.reply = {};
        files.reply.magic = file::response_magic;
        files.reply.version = file::abi_version;
        files.reply.request_id = in.request_id;
        files.reply.status_code = i32(files.serve(in));
        files.pending = true;
        return 0;
    }
    check(number == 5 && files.pending && first == 101 && third == sizeof(file::response),
          "receive Files response");
    std::memcpy(reinterpret_cast<void*>(second), &files.reply, sizeof(files.reply));
    files.pending = false;
    return sizeof(files.reply);
}
} // namespace xos::sdk
