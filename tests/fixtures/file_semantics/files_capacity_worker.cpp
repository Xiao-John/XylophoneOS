// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "files_capacity_fixture.hpp"

namespace {
using namespace files_capacity_fixture;

u32 handles[file::max_open - 1];

void reject_open(file::client& files, const char* path, u32 flags) {
    u32 token = 31, bytes = 32, version = 33;
    expect(files.open(path, flags, token, bytes, version), code(file::status::full), "session_limit_open");
    need(token == 31 && bytes == 32 && version == 33, "denied_open_does_not_publish_result");
}

int peer(file::client& files, bool renamed) {
    const u32 writable = open(files, victim, file::read_write);
    contents(files, writable, victim_bytes);
    expect(files.close(writable), 0, "peer_close_victim");
    const auto actual = open(files, origin);
    contents(files, actual, renamed ? new_bytes : origin_bytes);
    expect(files.close(actual), 0, "peer_close_current_path");
    if (renamed) {
        const u32 original = open(files, moved);
        contents(files, original, origin_bytes);
        expect(files.close(original), 0, "peer_close_moved_file");
    }
    receipt("F23_FILES_PEER", sdk::pid(), sizeof(victim_bytes) - 1);
    return 0;
}

int hold(file::client& files, const char* prefix, bool release_all) {
    const u32 source = open(files, origin);
    u32 pin = 0, bytes = 0, inode = 0;
    expect(files.retain_pin(source, pin, bytes, inode), 0, "retain_immutable_original");
    need(pin && inode && bytes == sizeof(origin_bytes) - 1, "retained_file_identity");
    expect(files.close(source), 0, "close_source_keep_pin");
    for (auto& handle : handles) handle = open(files, origin);
    receipt("F23_FILES_HELD", sdk::pid(), file::max_open);
    gate(files, prefix, 'd');

    reject_open(files, release_all ? moved : origin, file::read_only);
    reject_open(files, victim, file::write_only | file::open_truncate);
    u32 denied = 101, denied_size = 102, denied_inode = 103;
    expect(files.retain_pin(handles[0], denied, denied_size, denied_inode), code(file::status::full),
           "session_limit_pin");
    need(denied == 101 && denied_size == 102 && denied_inode == 103, "denied_pin_keeps_outputs");
    contents(files, pin, origin_bytes);
    char first = 0;
    expect(files.read(pin, &first, 1), 1, "retained_cursor_after_positional_read");
    need(first == origin_bytes[0], "retained_read_at_keeps_cursor");
    receipt("F23_FILES_DENIED", sdk::pid(), file::max_open + 1);
    gate(files, prefix, 'c');

    const u32 stale = handles[file::max_open - 2];
    expect(files.close(stale), 0, "close_one_at_limit");
    expect(files.close(stale), code(file::status::bad_handle), "closed_token_is_stale");
    receipt("F23_FILES_ONE_FREE", sdk::pid(), file::max_open - 1);
    gate(files, prefix, 'u');

    u32 again = 0, again_size = 0, again_inode = 0;
    expect(files.retain_pin(handles[0], again, again_size, again_inode), 0, "retake_released_slot_with_pin");
    need(again && again != stale && again_inode == inode && again_size == bytes, "reused_slot_same_inode_new_token");
    contents(files, again, origin_bytes);
    handles[file::max_open - 2] = again;
    receipt("F23_FILES_REUSED", sdk::pid(), file::max_open);
    gate(files, prefix, 'f');

    if (!release_all) {
        receipt("F23_FILES_EXIT_HELD", sdk::pid(), file::max_open);
        return 0;
    }
    for (const auto handle : handles) expect(files.close(handle), 0, "close_worker_handles");
    contents(files, pin, origin_bytes);
    receipt("F23_FILES_PIN_ONLY", sdk::pid(), 1);
    gate(files, prefix, 'z');
    expect(files.close(pin), 0, "close_last_retained_pin");
    receipt("F23_FILES_CLOSED", sdk::pid(), 0);
    return 0;
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace files_capacity_fixture;
    expect(startup->argc, 3, "worker_argc");
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    file::client files;
    need(files.init(), "files_session");
    if (sdk::equal(argv[1], "peer")) return peer(files, sdk::equal(argv[2], "renamed"));
    const bool release_all = sdk::equal(argv[1], "clean");
    need(release_all || sdk::equal(argv[1], "exit"), "worker_mode");
    return hold(files, argv[2], release_all);
}
