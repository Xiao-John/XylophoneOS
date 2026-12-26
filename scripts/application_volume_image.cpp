// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Offline regular-file adapter for the production application-volume core.
#define _FILE_OFFSET_BITS 64
#include "application_volume.hpp"
#include "application_files.hpp"
#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <memory>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace av = xos::user::application_volume;
using xos::u8;
using xos::u64;
static_assert(sizeof(off_t) >= 8, "application images require 64-bit file offsets");

namespace {
// Offline transfers remain bounded even when a sparse file has a u64 length.
// Metadata commits keep their separate 128KiB snapshot bound.
constexpr u64 max_file_transfer_bytes = u64(av::max_data_blocks) * av::block_bytes;
static_assert(max_file_transfer_bytes <= std::numeric_limits<xos::u32>::max());
struct owned_file {
    int fd = -1;
    ~owned_file() { if (fd >= 0) (void) close(fd); }
};

struct image_io {
    int fd;
    u64 blocks;
    u64 first_block = 0;
    int error = 0;
    const char* operation = nullptr;

    bool fail(const char* name, int value) {
        operation = name;
        error = value;
        return false;
    }
};

int system_error(const char* operation) {
    std::fprintf(stderr, "application_volume_image: %s: %s\n", operation, std::strerror(errno));
    return 1;
}

bool parse_number(const char* text, u64& value) {
    value = 0;
    if (!*text) return false;
    for (; *text; ++text) {
        if (*text < '0' || *text > '9') return false;
        const auto digit = static_cast<unsigned>(*text - '0');
        if (value > (std::numeric_limits<u64>::max() - digit) / 10) return false;
        value = value * 10 + digit;
    }
    return true;
}

bool parse_uuid(const char* text, u8 (&uuid)[16]) {
    if (std::strlen(text) != 32) return false;
    unsigned nonzero = 0;
    for (unsigned i = 0; i < 32; ++i) {
        const char ch = text[i];
        const unsigned digit = ch >= '0' && ch <= '9' ? ch - '0' :
            ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 :
            ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : 16;
        if (digit == 16) return false;
        if (i % 2) uuid[i / 2] |= static_cast<u8>(digit);
        else uuid[i / 2] = static_cast<u8>(digit << 4);
        nonzero |= digit;
    }
    return nonzero != 0;
}

bool lock_file(int fd, int mode) {
    int result;
    do { result = flock(fd, mode | LOCK_NB); } while (result < 0 && errno == EINTR);
    return result == 0;
}

bool read_exact(int fd, u8* output, size_t length, off_t offset) {
    size_t done = 0;
    while (done < length) {
        const ssize_t count = pread(fd, output + done, length - done, offset + static_cast<off_t>(done));
        if (count < 0) { if (errno == EINTR) continue; return false; }
        if (!count) { errno = EIO; return false; }
        done += static_cast<size_t>(count);
    }
    return true;
}

bool read_block(void* context, u64 block, u8* output) {
    auto& io = *static_cast<image_io*>(context);
    if (block >= io.blocks) return io.fail("pread range", EINVAL);
    if (!read_exact(io.fd, output, av::block_bytes, static_cast<off_t>((io.first_block + block) * av::block_bytes)))
        return io.fail("pread", errno);
    return true;
}

bool write_block(void* context, u64 block, const u8* input) {
    auto& io = *static_cast<image_io*>(context);
    if (block >= io.blocks) return io.fail("pwrite range", EINVAL);
    const off_t offset = static_cast<off_t>((io.first_block + block) * av::block_bytes);
    size_t done = 0;
    while (done < av::block_bytes) {
        const ssize_t count = pwrite(io.fd, input + done, av::block_bytes - done,
                                     offset + static_cast<off_t>(done));
        if (count < 0) { if (errno == EINTR) continue; return io.fail("pwrite", errno); }
        if (!count) return io.fail("pwrite", EIO);
        done += static_cast<size_t>(count);
    }
    return true;
}

bool flush(void* context) {
    auto& io = *static_cast<image_io*>(context);
    int result;
    do { result = fsync(io.fd); } while (result < 0 && errno == EINTR);
    return result == 0 || io.fail("fsync", errno);
}

void print_hex(const u8* bytes, size_t count) {
    for (size_t i = 0; i < count; ++i) std::printf("%02x", unsigned(bytes[i]));
}

void print_result(av::status result, const av::checkpoint* current) {
    std::printf("{\"status\":\"%s\"", av::status_name(result));
    if (current) {
        std::printf(",\"volume_uuid\":\"");
        print_hex(current->volume_uuid, sizeof(current->volume_uuid));
        std::printf("\",\"sequence\":%" PRIu64 ",\"volume_blocks\":%" PRIu64
                    ",\"snapshot_block\":%" PRIu64 ",\"snapshot_bytes\":%" PRIu64
                    ",\"next_free_block\":%" PRIu64 ",\"next_object_id\":%" PRIu64
                    ",\"transaction_id\":%" PRIu64 ",\"request_digest\":\"",
                    current->sequence, current->volume_blocks, current->snapshot_block,
                    current->snapshot_bytes, current->next_free_block,
                    current->next_object_id, current->transaction_id);
        print_hex(current->request_digest, sizeof(current->request_digest));
        std::printf("\",\"snapshot_digest\":\"");
        print_hex(current->snapshot_digest, sizeof(current->snapshot_digest));
        std::printf("\"");
    }
    std::printf("}\n");
}

bool read_regular(const char* path, std::vector<u8>& bytes, u64 limit) {
    owned_file file;
    file.fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (file.fd < 0) return false;
    struct stat info{};
    if (fstat(file.fd, &info) < 0) return false;
    if (!S_ISREG(info.st_mode) || info.st_size < 0 ||
        static_cast<u64>(info.st_size) > limit) { errno = EINVAL; return false; }
    if (!lock_file(file.fd, LOCK_SH)) return false;
    if (fstat(file.fd, &info) < 0) return false;
    if (info.st_size < 0 || static_cast<u64>(info.st_size) > limit)
        { errno = EINVAL; return false; }
    bytes.resize(static_cast<size_t>(info.st_size));
    if (!read_exact(file.fd, bytes.data(), bytes.size(), 0)) return false;
    u8 extra;
    ssize_t count;
    do { count = pread(file.fd, &extra, 1, info.st_size); } while (count < 0 && errno == EINTR);
    if (count < 0) return false;
    if (count != 0) { errno = EIO; return false; }
    return true;
}

int usage() {
    std::fprintf(stderr,
        "usage: application_volume_image format IMAGE BLOCK_COUNT UUID32\n"
        "       application_volume_image inspect IMAGE\n"
        "       application_volume_image commit IMAGE EXPECTED_SEQUENCE TRANSACTION_ID NEXT_OBJECT_ID SNAPSHOT_FILE\n"
        "       application_volume_image files-init IMAGE OCTAL_MODE\n"
        "       application_volume_image file-create IMAGE NAME OCTAL_MODE\n"
        "       application_volume_image file-list IMAGE\n"
        "       application_volume_image file-stat IMAGE NAME\n"
        "       application_volume_image file-put IMAGE NAME OFFSET INPUT\n"
        "       application_volume_image file-get IMAGE NAME OFFSET LENGTH OUTPUT\n"
        "       application_volume_image file-truncate IMAGE NAME SIZE\n"
        "       application_volume_image file-chmod IMAGE NAME OCTAL_MODE\n"
        "       application_volume_image file-rename IMAGE OLD NEW [--replace]\n"
        "       application_volume_image file-unlink IMAGE NAME\n"
        "Images must be regular files; format exclusively creates a new sparse image.\n"
        "Snapshot files are limited to 128 KiB. Inspect also locks and flushes for recovery.\n");
    return 2;
}

bool parse_mode(const char* text, xos::u32& mode) {
    mode = 0;
    if (!*text) return false;
    for (; *text; ++text) {
        if (*text < '0' || *text > '7' || mode > 0777 / 8) return false;
        mode = mode * 8 + static_cast<unsigned>(*text - '0');
    }
    return mode <= 0777;
}

void print_file(const av::file_info& file) {
    // Names are byte strings. Hex preserves invalid UTF-8 and control bytes in
    // valid JSON without inventing a normalization or lossy display identity.
    std::printf("{\"object_id\":%" PRIu64 ",\"size\":%" PRIu64
                ",\"content_generation\":%" PRIu64 ",\"uid\":%u,\"gid\":%u,\"mode\":%u,\"name_hex\":\"",
                file.object_id, file.size, file.content_generation, file.uid, file.gid, file.mode);
    print_hex(reinterpret_cast<const u8*>(file.name), std::strlen(file.name));
    std::printf("\"}");
}

bool write_output(const char* path, const u8* data, size_t length) {
    owned_file output;
    output.fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (output.fd < 0) return false;
    size_t done = 0;
    while (done < length) {
        const ssize_t count = write(output.fd, data + done, length - done);
        if (count < 0) { if (errno == EINTR) continue; return false; }
        if (!count) { errno = EIO; return false; }
        done += static_cast<size_t>(count);
    }
    int result;
    do { result = fsync(output.fd); } while (result < 0 && errno == EINTR);
    return result == 0;
}

int files_command(int argc, char** argv, av::volume& volume) {
    auto files = std::make_unique<av::file_store>(volume);
    av::principal actor{static_cast<xos::u32>(geteuid()), static_cast<xos::u32>(getegid())};
    if (argc >= 6 && std::strcmp(argv[argc - 3], "--principal") == 0) {
        u64 uid = 0, gid = 0;
        if (!parse_number(argv[argc - 2], uid) || !parse_number(argv[argc - 1], gid) ||
            uid > 0xffffffffu || gid > 0xffffffffu) return usage();
        actor = {static_cast<xos::u32>(uid), static_cast<xos::u32>(gid)};
        argc -= 3;
    }
    const char* command = argv[1];
    const bool initializing = std::strcmp(command, "files-init") == 0;
    const bool listing = std::strcmp(command, "file-list") == 0;
    const bool stating = std::strcmp(command, "file-stat") == 0;
    const bool creating = std::strcmp(command, "file-create") == 0;
    const bool writing = std::strcmp(command, "file-put") == 0;
    const bool reading = std::strcmp(command, "file-get") == 0;
    const bool truncating = std::strcmp(command, "file-truncate") == 0;
    const bool changing_mode = std::strcmp(command, "file-chmod") == 0;
    const bool renaming = std::strcmp(command, "file-rename") == 0;
    const bool unlinking = std::strcmp(command, "file-unlink") == 0;
    if ((initializing && argc != 4) || (listing && argc != 3) || (stating && argc != 4) ||
        (creating && argc != 5) || (writing && argc != 6) || (reading && argc != 7) ||
        (truncating && argc != 5) || (changing_mode && argc != 5) || (unlinking && argc != 4) ||
        (renaming && argc != 5 && argc != 6) ||
        !(initializing || listing || stating || creating || writing || reading || truncating || changing_mode || renaming || unlinking))
        return usage();
    xos::u32 mode = 0;
    u64 offset = 0, size = 0;
    std::vector<u8> data;
    if (initializing && !parse_mode(argv[3], mode)) return usage();
    if ((creating || changing_mode) && !parse_mode(argv[4], mode)) return usage();
    if ((writing || reading || truncating) && !parse_number(argv[4], offset)) return usage();
    if (reading && (!parse_number(argv[5], size) || size > max_file_transfer_bytes)) return usage();
    if (writing && !read_regular(argv[5], data, max_file_transfer_bytes)) return system_error("read file input");
    if (renaming && argc == 6 && std::strcmp(argv[5], "--replace")) return usage();
    av::status result = initializing ? volume.recover() : files->recover();
    if (result != av::status::ok) { print_result(result, volume.current()); return 1; }
    const u64 previous_transaction = volume.current()->transaction_id;
    if (!(listing || stating || reading) && previous_transaction == std::numeric_limits<u64>::max()) {
        print_result(av::status::exhausted, volume.current()); return 1;
    }
    const u64 transaction = previous_transaction + 1;
    av::file_info info{};
    u64 id = 0;
    if (initializing) result = files->initialize(actor, mode, transaction);
    else if (listing) {
        av::file_info entries[av::max_files]; xos::u32 count = 0;
        result = files->list(actor, entries, av::max_files, count);
        if (result == av::status::ok) {
            std::printf("{\"status\":\"ok\",\"files\":[");
            for (xos::u32 i = 0; i < count; ++i) { if (i) std::printf(","); print_file(entries[i]); }
            std::printf("]}\n"); return 0;
        }
    } else if (creating) result = files->create(argv[3], actor, mode, transaction, id);
    else if (renaming) result = files->rename(argv[3], argv[4], actor, argc == 6, transaction);
    else if (unlinking) result = files->unlink(argv[3], actor, transaction);
    else {
        result = files->stat(argv[3], actor, info);
        if (result == av::status::ok) {
            if (stating) { print_file(info); std::printf("\n"); return 0; }
            if (writing) result = files->write(info.object_id, actor, offset, data.data(),
                                               static_cast<xos::u32>(data.size()), transaction);
            if (truncating) result = files->truncate(info.object_id, actor, offset, transaction);
            if (changing_mode) result = files->chmod(info.object_id, actor, mode, transaction);
            if (reading) {
                data.resize(static_cast<size_t>(size)); xos::u32 actual = 0;
                result = files->read(info.object_id, actor, offset, data.data(), static_cast<xos::u32>(size), actual);
                if (result == av::status::ok && !write_output(argv[6], data.data(), actual)) return system_error("write file output");
            }
        }
    }
    print_result(result, volume.current());
    return result == av::status::ok ? 0 : 1;
}
}

int main(int argc, char** argv) {
    u64 region_start = 0, region_blocks = 0;
    if (argc >= 6 && std::strcmp(argv[argc - 3], "--region") == 0) {
        if (!parse_number(argv[argc - 2], region_start) || !parse_number(argv[argc - 1], region_blocks) ||
            region_blocks < 3) return usage();
        argc -= 3;
    }
    if (argc < 3) return usage();
    const bool formatting = std::strcmp(argv[1], "format") == 0;
    if (formatting && region_blocks) return usage();
    const bool inspecting = std::strcmp(argv[1], "inspect") == 0;
    const bool committing = std::strcmp(argv[1], "commit") == 0;
    const bool files = std::strncmp(argv[1], "file-", 5) == 0 || std::strcmp(argv[1], "files-init") == 0;
    if ((!formatting && !inspecting && !committing && !files) || (formatting && argc != 5) ||
        (inspecting && argc != 3) || (committing && argc != 7)) return usage();
    u64 blocks = 0, expected = 0, transaction = 0, next_object = 0;
    u8 uuid[16]{};
    std::vector<u8> snapshot;
    if (formatting && (!parse_number(argv[3], blocks) || blocks < 3 ||
        blocks > static_cast<u64>(std::numeric_limits<off_t>::max()) / av::block_bytes ||
        !parse_uuid(argv[4], uuid))) return usage();
    if (committing) {
        if (!parse_number(argv[3], expected) || !parse_number(argv[4], transaction) ||
            !parse_number(argv[5], next_object) || !expected || !transaction || !next_object) return usage();
        if (!read_regular(argv[6], snapshot, av::max_snapshot_bytes)) return system_error("read snapshot");
    }
    owned_file image;
    const int flags = O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK |
                      (formatting ? O_CREAT | O_EXCL : 0);
    image.fd = open(argv[2], flags, 0600);
    if (image.fd < 0) return system_error("open image");
    struct stat info{};
    if (fstat(image.fd, &info) < 0) return system_error("stat image");
    if (!S_ISREG(info.st_mode)) {
        std::fprintf(stderr, "application_volume_image: image must be a regular file\n");
        return 1;
    }
    if (!lock_file(image.fd, LOCK_EX)) return system_error("exclusive image lock");
    if (fstat(image.fd, &info) < 0) return system_error("stat locked image");
    if (formatting) {
        int result;
        do { result = ftruncate(image.fd, static_cast<off_t>(blocks * av::block_bytes)); }
        while (result < 0 && errno == EINTR);
        if (result < 0) return system_error("size sparse image");
    } else {
        if (info.st_size < 3 * av::block_bytes || info.st_size % av::block_bytes) {
            std::fprintf(stderr, "application_volume_image: image size must be at least three aligned 4096-byte blocks\n");
            return 1;
        }
        blocks = static_cast<u64>(info.st_size) / av::block_bytes;
    }
    if (region_blocks) {
        if (region_start > blocks || region_blocks > blocks - region_start) {
            std::fprintf(stderr, "application_volume_image: selected region exceeds locked regular file\n");
            return 1;
        }
        blocks = region_blocks;
    }
    image_io io{image.fd, blocks, region_start};
    av::volume volume({&io, blocks, read_block, write_block, flush});
    if (files) return files_command(argc, argv, volume);
    av::status result = formatting ? volume.format(uuid) : volume.recover();
    if (result == av::status::ok && committing)
        result = volume.commit(expected, transaction, next_object, snapshot.data(), snapshot.size());
    print_result(result, volume.current());
    if (io.error) std::fprintf(stderr, "application_volume_image: %s: %s\n", io.operation, std::strerror(io.error));
    return result == av::status::ok ? 0 : 1;
}
