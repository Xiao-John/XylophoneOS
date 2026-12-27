// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// XOS guest probe: public libc/SDK interfaces, no service or FatFs internals.
#include <xos/file_client.hpp>
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
int failures;
void check(bool value, const char* label) {
    if (!value) { fprintf(stderr, "[file identity] FAILED %s errno=%d\n", label, errno); ++failures; }
}
void put_bytes(const char* path, const void* data, size_t bytes) {
    const int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0666);
    check(fd >= 0, "create file");
    if (fd < 0) { return; }
    check(write(fd, data, bytes) == static_cast<ssize_t>(bytes), "write file");
    check(close(fd) == 0, "close created file");
}
void put(const char* path, const char* text) { put_bytes(path, text, strlen(text)); }
bool current(const char* expected) {
    char path[256];
    return getcwd(path, sizeof(path)) != nullptr && strcmp(path, expected) == 0;
}
bool contents(int fd, const char* text) {
    char bytes[32]{};
    const size_t length = strlen(text);
    return lseek(fd, 0, SEEK_SET) == 0 && read(fd, bytes, length) == static_cast<ssize_t>(length) &&
           memcmp(bytes, text, length) == 0;
}

bool all_bytes(const unsigned char* data, size_t bytes, unsigned char wanted) {
    for (size_t index = 0; index < bytes; ++index) {
        if (data[index] != wanted) { return false; }
    }
    return true;
}

int retained_pin() {
    using namespace xos;
    namespace file = xos::file;
    constexpr char visible[] = "/retain_pin";
    constexpr char moved[] = "/retain_pin_moved";
    constexpr i64 busy = static_cast<i64>(file::status::busy);
    constexpr i64 bad_handle = static_cast<i64>(file::status::bad_handle);
    constexpr u32 page_bytes = 4096, last_bytes = 37;
    static_assert(file::response_data_size < page_bytes);
    unsigned char original[page_bytes + last_bytes];
    for (u32 index = 0; index < sizeof(original); ++index) {
        original[index] = static_cast<unsigned char>(index * 131u + index / 17u + 11u);
    }
    memcpy(original, "old-file", 8);
    put_bytes(visible, original, sizeof(original));

    file::client files;
    if (!files.init()) {
        check(false, "initialize retained-pin Files client");
        return 1;
    }
    u32 source = 0, size = 0, version = 0, attributes = 0, old_inode = 0;
    check(files.open(visible, file::read_only, source, size, version) == 0 &&
          files.fstat(source, size, attributes, old_inode) == 0 && size == sizeof(original) && old_inode &&
          files.seek(source, 3) == 3, "open original inode at a nonzero cursor");
    check(files.rename(visible, moved) == 0, "rename original inode");
    u32 replacement = 0, replacement_inode = 0;
    check(files.open(visible, file::read_write | file::open_create | file::open_exclusive,
                     replacement, size, version) == 0 &&
          files.fstat(replacement, size, attributes, replacement_inode) == 0 &&
          replacement_inode != 0 && replacement_inode != old_inode &&
          files.write(replacement, "new", 3) == 3, "replace the original name with an independent inode");

    const auto rejected_without_outputs = [&](u32 from, i64 expected) {
        u32 handle = 91, length = 92, inode = 93;
        return files.retain_pin(from, handle, length, inode) == expected &&
            handle == 91 && length == 92 && inode == 93;
    };
    u32 writer = 0;
    check(files.open(moved, file::write_only, writer, size, version) == 0 &&
          rejected_without_outputs(writer, static_cast<i64>(file::status::access_denied)) &&
          rejected_without_outputs(source, busy) &&
          files.seek(source, 0, file::seek_current) == 3 &&
          files.close(writer) == 0, "failed acquire preserves outputs and source");

    u32 retained = 0, length = 0, inode = 0;
    check(files.retain_pin(source, retained, length, inode) == 0 && retained != 0 &&
          retained != source && retained != replacement && inode == old_inode && length == sizeof(original) &&
          files.seek(retained, 0, file::seek_current) == 0, "retain original inode with independent offset");
    file::retained_page_source pages(files);
    check(pages.retain(source) == 0 && pages.size() == sizeof(original) && pages.inode() == old_inode,
          "retain original inode as a page source after replacing the path");
    char bytes[8]{};
    check(files.read(retained, bytes, 2) == 2 && memcmp(bytes, "ol", 2) == 0 &&
          files.seek(source, 0, file::seek_current) == 3,
          "independent retained and source cursors");
    check(files.close(source) == 0 && rejected_without_outputs(source, bad_handle),
          "stale source cannot acquire another pin");
    check(files.open(moved, file::write_only, writer, size, version) == busy &&
          files.open(moved, file::write_only | file::open_truncate, writer, size, version) == busy &&
          files.truncate(retained, 1) < 0, "pin blocks original writers and truncation");
    check(files.read(retained, bytes, 6) == 6 && memcmp(bytes, "d-file", 6) == 0,
          "original bytes survive closing the source");
    unsigned char output[page_bytes];
    memset(output, 0xcc, sizeof(output));
    check(pages.read_page(0, output) == page_bytes && memcmp(output, original, page_bytes) == 0,
          "full page assembled from multiple Files replies after closing source");
    memset(output, 0xcc, sizeof(output));
    check(pages.read_page(page_bytes, output) == last_bytes &&
          memcmp(output, original + page_bytes, last_bytes) == 0 &&
          all_bytes(output + last_bytes, sizeof(output) - last_bytes, 0),
          "last page reports valid bytes and pads the rest with zero");
    memset(output, 0xcc, sizeof(output));
    check(pages.read_page(2 * page_bytes, output) == 0 && all_bytes(output, sizeof(output), 0xcc),
          "aligned offset past EOF leaves the page untouched");
    check(pages.read_page(1, output) == static_cast<i64>(file::status::invalid) &&
          all_bytes(output, sizeof(output), 0xcc), "unaligned offset leaves the page untouched");
    check(files.write(replacement, "!", 1) == 1 && files.read_at(replacement, bytes, 4, 0) == 4 &&
          memcmp(bytes, "new!", 4) == 0 && files.close(replacement) == 0,
          "replacement stays writable with its own bytes");
    check(files.close(retained) == 0 && rejected_without_outputs(retained, bad_handle),
          "raw retained handle closes and cannot be reused");
    check(files.open(moved, file::write_only | file::open_truncate, writer, size, version) == busy,
          "page source still holds an independent pin");
    check(pages.close() == 0 && pages.read_page(0, output) < 0 &&
          all_bytes(output, sizeof(output), 0xcc), "closed page source leaves the destination untouched");
    check(files.open(moved, file::write_only | file::open_truncate, writer, size, version) == 0 &&
          size == 0 && files.fstat(writer, size, attributes, inode) == 0 && inode == old_inode &&
          files.close(writer) == 0, "last pin release lets original inode truncate");
    if (failures == 0) {
        puts("FILE_IDENTITY_RETAINED_PAGE_SOURCE_OK");
        puts("FILE_IDENTITY_RETAIN_PIN_OK");
    }
    return failures == 0 ? 0 : 1;
}

constexpr auto exists = static_cast<xos::i64>(xos::file::status::exists);

bool missing(const char* name) {
    struct stat info{};
    return stat(name, &info) < 0 && errno == ENOENT;
}

void race_for_target(xos::file::client& files) {
    constexpr char left[] = "/move-left";
    constexpr char right[] = "/move-right";
    constexpr char target[] = "/move-destination";
    put(left, "left");
    put(right, "right");
    struct stat a{}, b{};
    check(stat(left, &a) == 0 && stat(right, &b) == 0 && a.st_ino != b.st_ino, "race source identities");

    int report[2], start[2];
    if (pipe(report)) { check(false, "race result pipe"); return; }
    if (pipe(start)) {
        close(report[0]);
        close(report[1]);
        check(false, "race start pipe");
        return;
    }
    const pid_t child = fork();
    if (child == 0) {
        close(start[1]);
        close(report[0]);
        char token = 0;
        if (!missing(target) || write(report[1], "r", 1) != 1 ||
            read(start[0], &token, 1) != 1 || token != 's') _exit(41);
        const auto result = files.rename_noreplace(right, target);
        const char outcome = result == 0 ? 'w' : result == exists ? 'l' : '?';
        _exit(write(report[1], &outcome, 1) == 1 ? 0 : 42);
    }
    close(start[0]);
    close(report[1]);
    if (child < 0) {
        close(start[1]);
        close(report[0]);
        check(false, "race fork");
        return;
    }
    char token = 0;
    // Both processes observed a missing name before either request was sent.
    const bool ready = read(report[0], &token, 1) == 1 && token == 'r' && missing(target);
    check(ready && write(start[1], "s", 1) == 1, "release two contenders after preflight");
    close(start[1]);
    const auto parent = files.rename_noreplace(left, target);
    char outcome = 0;
    check(read(report[0], &outcome, 1) == 1, "receive competing rename result");
    close(report[0]);
    int result = 0;
    check(waitpid(child, &result, 0) == child && result == 0, "reap contender");
    const bool won = parent == 0;
    check((won && outcome == 'l') || (parent == exists && outcome == 'w'),
          "exactly one rename succeeds and the other sees exists");
    const char* loser = won ? right : left;
    struct stat moved{}, stayed{};
    check(missing(won ? left : right) && stat(target, &moved) == 0 && stat(loser, &stayed) == 0 &&
          moved.st_ino == (won ? a.st_ino : b.st_ino) && stayed.st_ino == (won ? b.st_ino : a.st_ino),
          "winning inode at destination and losing source retained");
    const int winner_fd = open(target, O_RDONLY);
    const int loser_fd = open(loser, O_RDONLY);
    check(winner_fd >= 0 && loser_fd >= 0 && contents(winner_fd, won ? "left" : "right") &&
          contents(loser_fd, won ? "right" : "left"), "both race payloads preserved");
    if (winner_fd >= 0) close(winner_fd);
    if (loser_fd >= 0) close(loser_fd);
    check(unlink(target) == 0 && unlink(loser) == 0, "release race names");
}

int rename_noreplace(bool legacy) {
    xos::file::client files;
    if (!files.init()) { check(false, "initialize rename client"); return 1; }
    put("/original", "before");
    put("/occupied", "existing");
    struct stat original{}, occupied{}, info{};
    check(stat("/original", &original) == 0 && stat("/occupied", &occupied) == 0,
          "record both source and target identities");
    if (legacy) {
        constexpr auto invalid = static_cast<xos::i64>(xos::file::status::invalid);
        check(files.rename_noreplace("/original", "/occupied") == invalid &&
              files.rename_noreplace("/original", "/free") == invalid && missing("/free") &&
              stat("/original", &info) == 0 && info.st_ino == original.st_ino &&
              stat("/occupied", &info) == 0 && info.st_ino == occupied.st_ino,
              "legacy service rejects new operation without an overwriting retry");
        if (!failures) puts("FILE_IDENTITY_RENAME_LEGACY_OK");
        return failures ? 1 : 0;
    }
    check(files.rename_noreplace("/original", "/occupied") == exists &&
          files.rename_noreplace("/original", "/Original") == exists &&
          stat("/occupied", &info) == 0 && info.st_ino == occupied.st_ino,
          "existing target and alias are protected");
    const int fd = open("/original", O_RDWR);
    check(fd >= 0 && files.rename_noreplace("/original", "/free") == 0 && missing("/original") &&
          stat("/free", &info) == 0 && info.st_ino == original.st_ino && contents(fd, "before") &&
          write(fd, "!", 1) == 1 && stat("/free", &info) == 0 && info.st_size == 7,
          "open regular file keeps identity, contents and write access across move");
    if (fd >= 0) close(fd);
    check(files.rename("/free", "/occupied") == 0 && stat("/occupied", &info) == 0 &&
          info.st_ino == original.st_ino, "ordinary rename retains replacement semantics");

    check(mkdir("/tree", 0777) == 0 && mkdir("/parent", 0777) == 0 &&
          mkdir("/parent/empty", 0777) == 0 && chdir("/tree") == 0, "create directory tree");
    put("child.txt", "nested");
    const int child = open("child.txt", O_RDONLY);
    struct stat tree{}, nested{};
    check(stat("/tree", &tree) == 0 && child >= 0 && fstat(child, &nested) == 0 &&
          files.rename_noreplace("/tree", "/parent/empty") == exists &&
          files.rename_noreplace("/tree", "/parent/tree") == 0 &&
          files.rename_noreplace("/parent/tree", "/parent/renamed tree") == 0 &&
          current("/parent/renamed tree") && stat(".", &info) == 0 && info.st_ino == tree.st_ino &&
          stat("child.txt", &info) == 0 && info.st_ino == nested.st_ino && contents(child, "nested"),
          "move and rename nonempty cwd with an open descendant");
    if (child >= 0) close(child);
    check(chdir("/") == 0, "leave moved directory");
    for (int round = 0; !failures && round < 4; ++round) race_for_target(files);
    check(files.sync() == 0, "sync moved entries");
    if (!failures) puts("FILE_IDENTITY_RENAME_NOREPLACE_OK races=4");
    return failures ? 1 : 0;
}

int near_full() {
    const int fd = open("/nearfull.bin", O_RDWR);
    check(fd >= 0, "near-full existing file");
    if (fd < 0) { return 1; }
    struct stat before{}, after{};
    check(fstat(fd, &before) == 0 && before.st_size == 4, "near-full seed size");
    check(lseek(fd, 16384, SEEK_SET) == 16384, "near-full logical offset");
    errno = 0;
    check(ftruncate(fd, 16384) < 0 && errno == ENOSPC, "real near-full ftruncate fails");
    check(fstat(fd, &after) == 0 && after.st_size == 4 && lseek(fd, 0, SEEK_CUR) == 16384,
          "near-full truncate preserves length and offset");
    errno = 0;
    check(write(fd, "x", 1) < 0 && errno == ENOSPC, "real near-full hole write fails");
    check(fstat(fd, &after) == 0 && after.st_size == 4 && lseek(fd, 0, SEEK_CUR) == 16384 && contents(fd, "keep"),
          "near-full hole rollback preserves original bytes");
    xos::file::client files;
    check(files.init(), "near-full SDK client");
    check(files.begin_replace("/nearfull.bin", 1) == static_cast<xos::i64>(xos::file::status::no_space),
          "near-full atomic save reserves journal space");
    check(ftruncate(fd, 4094) == 0, "extend within allocated FAT16 cluster");
    const int filler = open("/filler.bin", O_WRONLY | O_APPEND);
    check(filler >= 0, "open prepared filler");
    if (filler >= 0) {
        char zero[4096]{};
        check(write(filler, zero, sizeof(zero)) == static_cast<ssize_t>(sizeof(zero)), "consume final real cluster");
        check(close(filler) == 0, "close full filler");
    }
    check(lseek(fd, 4094, SEEK_SET) == 4094 && write(fd, "abcdefgh", 8) == 2,
          "full disk returns actual partial write");
    errno = 0;
    check(write(fd, "z", 1) < 0 && errno == ENOSPC, "full disk zero progress reports error");
    check(rename("/replace_new", "/replace_old") < 0, "full disk rename journal cannot allocate");
    const int old = open("/replace_old", O_RDONLY);
    const int source = open("/replace_new", O_RDONLY);
    check(old >= 0 && source >= 0 && contents(old, "old") && contents(source, "new"),
          "full disk failed rename preserves source and target");
    if (old >= 0) { close(old); }
    if (source >= 0) { close(source); }
    check(unlink("/filler.bin") == 0, "release filler allocation");
    check(files.replace("/nearfull.bin", "recovered", 9) == 0 &&
          fstat(fd, &after) == 0 && after.st_nlink == 0 && after.st_size == 4096,
          "save recovers after space release and retains old fd");
    check(close(fd) == 0 && files.sync() == 0, "near-full final close and sync");
    if (failures == 0) { puts("FILE_IDENTITY_NEAR_FULL_OK"); }
    return failures == 0 ? 0 : 1;
}
int normal(const char* executable) {
    if (retained_pin() != 0) return 1;
    check(mkdir("/identity", 0777) == 0 && mkdir("/identity/parent", 0777) == 0, "identity directories");
    put("/identity/data", "abcdef");
    const int first = open("/identity/data", O_RDWR);
    const int second = open("/identity/data", O_RDWR);
    struct stat a{}, b{};
    check(first >= 0 && second >= 0 && fstat(first, &a) == 0 && fstat(second, &b) == 0 && a.st_ino == b.st_ino,
          "two writable opens share inode");
    check(write(first, "X", 1) == 1 && lseek(second, 0, SEEK_CUR) == 0 && contents(second, "Xbcdef"),
          "independent offsets coherent bytes");
    check(rename("/identity/data", "/identity/renamed") == 0 && stat("/identity/renamed", &b) == 0 && b.st_ino == a.st_ino,
          "rename retains open inode");
    check(unlink("/identity/renamed") == 0 && fstat(first, &b) == 0 && b.st_nlink == 0, "unlink retains open inode");
    put("/identity/renamed", "new");
    check(stat("/identity/renamed", &b) == 0 && b.st_ino != a.st_ino && contents(second, "Xbcdef"), "recreated path is a different file");
    check(close(first) == 0 && close(second) == 0, "independent closes");

    check(chdir("/identity/parent") == 0 && rename("/identity/parent", "/identity/moved") == 0,
          "rename active cwd");
    check(mkdir("/identity/parent", 0777) == 0 && current("/identity/moved"), "old cwd name reused without hijack");
    put("relative", "right");
    check(stat("/identity/moved/relative", &a) == 0 && stat("/identity/parent/relative", &b) < 0, "relative file stays in cwd object");
    char canonical[256];
    const bool caller_path = realpath(".././moved//relative", canonical) == canonical &&
                             strcmp(canonical, "/identity/moved/relative") == 0;
    char* allocated_path = realpath(".", nullptr);
    const bool allocated_cwd = allocated_path != nullptr && strcmp(allocated_path, "/identity/moved") == 0;
    free(allocated_path);
    const bool trailing_file = realpath("relative/", canonical) == nullptr && errno == ENOTDIR;
    const bool missing_entry = realpath("missing/../relative", canonical) == nullptr && errno == ENOENT &&
                               realpath("missing", canonical) == nullptr && errno == ENOENT;
    const bool canonical_ok = caller_path && allocated_cwd && trailing_file && missing_entry;
    check(canonical_ok, "realpath follows renamed cwd and validates path components");
    if (canonical_ok) { puts("FILE_IDENTITY_REALPATH_OK"); }
    DIR* stream = opendir(".");
    check(stream != nullptr, "open directory object");
    check(rename("/identity/moved", "/identity/final") == 0 && mkdir("/identity/moved", 0777) == 0,
          "rename directory with stream and cwd");
    bool saw_relative = false;
    if (stream != nullptr) {
        struct dirent* entry;
        while ((entry = readdir(stream)) != nullptr) { saw_relative = saw_relative || strcmp(entry->d_name, "relative") == 0; }
        check(saw_relative && chdir("/") == 0 && fchdir(dirfd(stream)) == 0 && current("/identity/final"),
              "directory stream and fchdir preserve identity");
        check(closedir(stream) == 0, "directory stream close");
    }
    check(mkdir("/identity/empty", 0777) == 0 && mkdir("/identity/source", 0777) == 0, "directory replacement setup");
    put("/identity/source/child", "keep");
    check(chdir("/identity/empty") == 0 && rename("/identity/source", "/identity/empty") == 0, "directory replaces empty active cwd");
    char path[256];
    errno = 0;
    check(getcwd(path, sizeof(path)) == nullptr && errno == ENOENT, "replaced cwd is detached");
    errno = 0;
    const int unexpected = open("new_child", O_CREAT | O_WRONLY, 0666);
    check(unexpected < 0 && errno == ENOENT, "replaced cwd cannot enter replacement");
    if (unexpected >= 0) { close(unexpected); }
    check(chdir("..") == 0 && current("/identity"), "detached cwd retains parent");
    check(stat("/identity/empty/child", &a) == 0, "replacement subtree intact");

    check(chdir("/identity/final") == 0, "cwd before fork");
    const int inherited = open("relative", O_RDONLY);
    int ready[2];
    if (inherited < 0 || pipe(ready) != 0) {
        check(false, "fork references setup");
        if (inherited >= 0) { close(inherited); }
        return 1;
    }
    const pid_t child = fork();
    check(child >= 0, "fork cwd and file references");
    if (child == 0) {
        close(ready[1]);
        char byte = 0;
        const bool valid = read(ready[0], &byte, 1) == 1 && current("/identity/fork_moved") &&
                           read(inherited, &byte, 1) == 1 && byte == 'r';
        _exit(valid ? 0 : 31);
    }
    if (child > 0) {
        close(ready[0]);
        check(rename("/identity/final", "/identity/fork_moved") == 0 && write(ready[1], "x", 1) == 1,
              "rename inherited cwd before child read");
        close(ready[1]);
        int result = 0;
        check(waitpid(child, &result, 0) == child && result == 0 && lseek(inherited, 0, SEEK_CUR) == 1,
              "fork shares offset and follows directory identity");
    }
    close(inherited);
    char* child_args[] = {const_cast<char*>(executable), const_cast<char*>("cwd_child"),
                         const_cast<char*>("/identity/fork_moved"), nullptr};
    pid_t spawned = 0;
    const int spawned_error = posix_spawn(&spawned, executable, nullptr, nullptr, child_args, nullptr);
    check(spawned_error == 0, "spawn inherits cwd reference");
    if (spawned_error == 0) {
        int result = 0;
        check(waitpid(spawned, &result, 0) == spawned && result == 0, "spawned cwd matches");
    }
    const pid_t executing = fork();
    check(executing >= 0, "fork before exec cwd check");
    if (executing == 0) { execv(executable, child_args); _exit(32); }
    if (executing > 0) {
        int result = 0;
        check(waitpid(executing, &result, 0) == executing && result == 0, "same-PID exec preserves cwd reference");
    }
    check(chdir("/") == 0, "release final cwd");
    if (failures == 0) { puts("FILE_IDENTITY_GUEST_OK"); }
    return failures == 0 ? 0 : 1;
}
}

int main(int argc, char** argv) {
    if (argc == 3 && strcmp(argv[1], "cwd_child") == 0) { return current(argv[2]) ? 0 : 33; }
    if (argc == 4 && strcmp(argv[1], "cwd_move") == 0) {
        return rename(argv[2], argv[3]) == 0 && mkdir(argv[2], 0777) == 0 && current(argv[3]) ? 0 : 34;
    }
    if (argc == 2 && strcmp(argv[1], "rename_noreplace") == 0) { return rename_noreplace(false); }
    if (argc == 2 && strcmp(argv[1], "rename_legacy") == 0) { return rename_noreplace(true); }
    if (argc == 2 && strcmp(argv[1], "retain_pin") == 0) { return retained_pin(); }
    if (argc == 2 && strcmp(argv[1], "near_full") == 0) { return near_full(); }
    if (argc == 2 && strcmp(argv[1], "run") == 0) { return normal(argv[0]); }
    return 2;
}
