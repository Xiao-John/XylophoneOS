// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>
#include <xos/fault_sha256.hpp>
#include <xos/file_abi.hpp>

namespace xos::user::boot_payload {
inline constexpr char reference_magic[] = "XOSBREF1";
inline constexpr char reference_path[] = "/boot/xos-install.payload";
inline constexpr u32 reference_bytes = 128;
// Share one whole-sector window between source reads and staged writes. A full
// request payload is larger than a response and would otherwise need two reads.
inline constexpr u32 read_chunk = (file::request_data_size < file::response_data_size
    ? file::request_data_size : file::response_data_size) / 512 * 512;
static_assert(read_chunk != 0);

// The file adapter must acquire an existing immutable-content pin. This reader
// never substitutes pathname reopens after validation or exposes raw block I/O.
struct io {
    void* context;
    i64 (*memory)(void*, u64, void*, u32);
    i64 (*pin)(void*, const char*, u32&, u32&);
    i64 (*read)(void*, u32, u64, void*, u32);
    i64 (*close)(void*, u32);
};

inline u64 little(const u8* bytes, u32 count) {
    u64 value = 0;
    for (u32 i = 0; i < count; ++i) value |= static_cast<u64>(bytes[i]) << (i * 8);
    return value;
}

inline u32 little32(const u8* bytes) { return static_cast<u32>(little(bytes, 4)); }

class source {
public:
    // One boot lifetime: prepare, read, close. Preparing a still-open source is
    // idempotent; a closed file source is never reopened under the cached hash.
    bool prepare(io transport) {
        if (prepared_) return size_ >= 0 && (!file_ || handle_ != 0);
        prepared_ = true;
        transport_ = transport;
        size_ = transport_.memory(transport_.context, 0, nullptr, 0);
        if (size_ <= 0) return size_ == 0;
        const u32 prefix_bytes = size_ < 8 ? static_cast<u32>(size_) : 8;
        if (!memory_exact(0, first_, prefix_bytes)) return reject();
        bool reference = prefix_bytes == 8;
        for (u32 i = 0; i < 8 && reference; ++i)
            reference = first_[i] == static_cast<u8>(reference_magic[i]);
        if (!reference) return true;
        u8 descriptor[reference_bytes]{};
        if (size_ != reference_bytes || !memory_exact(0, descriptor, reference_bytes) ||
            little(descriptor + 8, 4) != 1 || little(descriptor + 12, 4) != reference_bytes ||
            little(descriptor + 24, 4) != sizeof(reference_path) - 1 || little(descriptor + 28, 4))
            return reject();
        const u64 length = little(descriptor + 16, 8);
        if (!length || length > file::fat32_max_file_bytes) return reject();
        for (u32 i = 0; i < 64; ++i) {
            const u8 expected = i < sizeof(reference_path) ? static_cast<u8>(reference_path[i]) : 0;
            if (descriptor[64 + i] != expected) return reject();
        }
        u32 opened_bytes = 0;
        if (transport_.pin(transport_.context, reference_path, handle_, opened_bytes) != 0)
            return reject();
        if (!handle_ || opened_bytes != length) return reject();
        file_ = true;
        size_ = static_cast<i64>(length);
        sha256 hash;
        u8 buffer[read_chunk];
        u64 offset = 0;
        while (offset < length) {
            const u64 remaining = length - offset;
            const u32 count = remaining < sizeof(buffer) ? static_cast<u32>(remaining) : sizeof(buffer);
            if (!read(offset, buffer, count)) return reject();
            if (!offset) {
                for (u32 i = 0; i < 8; ++i) first_[i] = i < count ? buffer[i] : 0;
            }
            hash.update(buffer, count);
            offset += count;
        }
        hash.finish(digest_);
        for (u32 i = 0; i < 32; ++i)
            if (digest_[i] != descriptor[32 + i]) return reject();
        verified_ = true;
        return true;
    }

    i64 size() const { return size_; }
    bool file_backed() const { return file_ && verified_; }
    bool read(u64 offset, void* output, u32 bytes) {
        if (size_ < 0 || offset > static_cast<u64>(size_) ||
            bytes > static_cast<u64>(size_) - offset || (bytes && !output)) return false;
        if (!file_) return memory_exact(offset, output, bytes);
        if (!handle_) return false;
        u32 done = 0;
        auto* destination = static_cast<u8*>(output);
        while (done < bytes) {
            const u32 count = bytes - done < read_chunk ? bytes - done : read_chunk;
            const i64 got = transport_.read(transport_.context, handle_, offset + done,
                                            destination + done, count);
            if (got <= 0 || static_cast<u64>(got) > count) return false;
            done += static_cast<u32>(got);
        }
        return true;
    }
    bool digest(u8 (&output)[32]) const {
        if (!verified_) return false;
        for (u32 i = 0; i < 32; ++i) output[i] = digest_[i];
        return true;
    }
    bool is_bundle() const {
        constexpr char magic[] = "XOSBND1";
        if (size_ < 8) return false;
        for (u32 i = 0; i < 8; ++i)
            if (first_[i] != static_cast<u8>(magic[i])) return false;
        return true;
    }
    bool close() {
        if (!handle_) return true;
        const u32 held = handle_;
        handle_ = 0;
        return transport_.close(transport_.context, held) == 0;
    }

private:
    bool memory_exact(u64 offset, void* output, u32 bytes) {
        auto* destination = static_cast<u8*>(output);
        u32 done = 0;
        while (done < bytes) {
            const u32 count = bytes - done < read_chunk ? bytes - done : read_chunk;
            const i64 got = transport_.memory(transport_.context, offset + done,
                                              destination + done, count);
            if (got <= 0 || static_cast<u64>(got) > count) return false;
            done += static_cast<u32>(got);
        }
        return true;
    }
    bool reject() {
        (void)close();
        size_ = -1;
        verified_ = false;
        return false;
    }
    io transport_{};
    i64 size_ = 0;
    u32 handle_ = 0;
    bool prepared_ = false, file_ = false, verified_ = false;
    u8 first_[8]{}, digest_[32]{};
};
}
