// SPDX-License-Identifier: Apache-2.0
// Offline regular-file adapter for the production application-volume core.
#define _FILE_OFFSET_BITS 64
#include "application_volume.hpp"
#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace av = xos::user::application_volume;
using xos::u8;
using xos::u64;
static_assert(sizeof(off_t) >= 8, "application images require 64-bit file offsets");

namespace {
struct owned_file {
    int fd = -1;
    ~owned_file() { if (fd >= 0) (void) close(fd); }
};

struct image_io {
    int fd;
    u64 blocks;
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
    if (!read_exact(io.fd, output, av::block_bytes, static_cast<off_t>(block * av::block_bytes)))
        return io.fail("pread", errno);
    return true;
}

bool write_block(void* context, u64 block, const u8* input) {
    auto& io = *static_cast<image_io*>(context);
    if (block >= io.blocks) return io.fail("pwrite range", EINVAL);
    const off_t offset = static_cast<off_t>(block * av::block_bytes);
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

bool read_snapshot(const char* path, std::vector<u8>& snapshot) {
    owned_file file;
    file.fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (file.fd < 0) return false;
    struct stat info{};
    if (fstat(file.fd, &info) < 0) return false;
    if (!S_ISREG(info.st_mode) || info.st_size < 0 ||
        static_cast<u64>(info.st_size) > av::max_snapshot_bytes) { errno = EINVAL; return false; }
    if (!lock_file(file.fd, LOCK_SH)) return false;
    if (fstat(file.fd, &info) < 0) return false;
    if (info.st_size < 0 || static_cast<u64>(info.st_size) > av::max_snapshot_bytes)
        { errno = EINVAL; return false; }
    snapshot.resize(static_cast<size_t>(info.st_size));
    if (!read_exact(file.fd, snapshot.data(), snapshot.size(), 0)) return false;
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
        "Images must be regular files; format exclusively creates a new sparse image.\n"
        "Snapshot files are limited to 128 KiB. Inspect also locks and flushes for recovery.\n");
    return 2;
}
}

int main(int argc, char** argv) {
    if (argc < 3) return usage();
    const bool formatting = std::strcmp(argv[1], "format") == 0;
    const bool inspecting = std::strcmp(argv[1], "inspect") == 0;
    const bool committing = std::strcmp(argv[1], "commit") == 0;
    if ((!formatting && !inspecting && !committing) || (formatting && argc != 5) ||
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
        if (!read_snapshot(argv[6], snapshot)) return system_error("read snapshot");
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
    image_io io{image.fd, blocks};
    av::volume volume({&io, blocks, read_block, write_block, flush});
    av::status result = formatting ? volume.format(uuid) : volume.recover();
    if (result == av::status::ok && committing)
        result = volume.commit(expected, transaction, next_object, snapshot.data(), snapshot.size());
    print_result(result, volume.current());
    if (io.error) std::fprintf(stderr, "application_volume_image: %s: %s\n", io.operation, std::strerror(io.error));
    return result == av::status::ok ? 0 : 1;
}
