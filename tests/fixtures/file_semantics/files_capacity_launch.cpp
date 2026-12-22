// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "files_capacity_fixture.hpp"
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

namespace {
using namespace files_capacity_fixture;

constexpr u32 held_files = 256;
constexpr char child_path[] = "/bin/files_capacity_worker.elf";
int aliases[XOS_DESCRIPTOR_CAPACITY - 3];
u32 raw[held_files - 1];

void fd_full(int fd) {
    errno = 0;
    need(::dup(fd) == -1 && errno == EMFILE, "native_fd_table_full");
}
}

int main(int argc, char** argv) {
    using namespace files_capacity_fixture;
    expect(argc, 2, "native_launcher_argc");
    expect(::sysconf(_SC_OPEN_MAX), 256, "native_fd_capacity");
    file::client files;
    need(files.init(), "native_launcher_files");
    aliases[0] = ::open(origin, O_RDONLY);
    expect(aliases[0], 3, "one_fd_open_description");
    for (u32 i = 1; i < sizeof(aliases) / sizeof(aliases[0]); ++i) {
        aliases[i] = ::dup(aliases[0]);
        expect(aliases[i], 3 + i, "fill_native_descriptor_aliases");
    }
    fd_full(aliases[0]);
    for (auto& handle : raw) handle = open(files, origin);
    receipt("F23_FILES_LAUNCH_HELD", static_cast<u64>(aliases[sizeof(aliases) / sizeof(aliases[0]) - 1]), held_files);
    gate(files, argv[1], 'l');

    const char* const arguments[]{child_path, "peer", "original"};
    // The normal native loader opens the child's image over the parent's
    // Files session. Its default startup needs only the inherited console.
    const i64 result = sdk::spawn_file_options(child_path, 3, arguments, sdk::spawn_options{});
    if (file::max_open == held_files) {
        expect(result, code(file::status::full), "default_raw_loader_hit_files_limit");
        receipt("F23_FILES_LAUNCH_BLOCKED", sdk::pid(), held_files);
    } else {
        need(result > 0, "expanded_files_launches_image_with_full_fd_table");
        process_status status{};
        expect(sdk::wait(static_cast<u64>(result), status), 0, "wait_native_child");
        need(status.pid == static_cast<u64>(result) && status.outcome == process_outcome::exited && status.code == 0,
             "native_child_complete");
        receipt("F23_FILES_LAUNCH_DONE", sdk::pid(), static_cast<u64>(result));
    }
    fd_full(aliases[0]);
    contents(files, raw[0], origin_bytes);
    gate(files, argv[1], 'z');
    for (const auto handle : raw) expect(files.close(handle), 0, "native_close_raw_handle");
    for (const auto fd : aliases) expect(::close(fd), 0, "native_close_fd_alias");
    return 0;
}
