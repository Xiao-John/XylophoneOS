// SPDX-License-Identifier: Apache-2.0
#define XOS_FILES_UNCERTAIN_PROBE 1
#define xos_file_fixture_external_syscall
#define main file_semantics_baseline_main
#include "file_semantics.cpp"
#undef main

namespace {
std::string console;
bool short_console;

void drop_session(client_session& session) {
    close_session(session);
    session = client_session{};
}

i32 code(status result) { return static_cast<i32>(result); }

u64 rejected(const resources::snapshot& sample, resources::exhaustion reason) {
    return sample.rejections[static_cast<u32>(reason)];
}

response request_from(u32 session_index, const request& in) {
    response out{};
    handle(in, out, sessions[session_index], session_index);
    return out;
}

i32 open_root(u32 session_index) {
    request in = make_request(op::open);
    set_name(in, "/");
    in.flags = read_only | open_directory;
    return request_from(session_index, in).status_code;
}
}

namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    if (number == sys_process_guard) {
        *reinterpret_cast<process_guard_info*>(second) = kernel_guard;
    } else if (number == sys_file_session) {
        if (first >= file::max_sessions) { return -2; }
        *reinterpret_cast<file_session_info*>(second) = kernel_sessions[first];
    } else if (number == sys_handle_write) {
        require(first == 1 && third > 0 && third <= 256, "bounded authorized output");
        const u64 delivered = short_console ? 1 : third;
        console.append(reinterpret_cast<const char*>(second), delivered);
        return static_cast<i64>(delivered);
    }
    return 0;
}
}

int main(int argc, char** argv) {
    if (file_semantics_baseline_main(argc, argv) != 0) { return 1; }
    reset_media();
    for (auto& generation : generations) { generation = 0; }
    for (auto& count : resource_rejections) { count = 0; }
    resource_no_space_responses = 0;
    resources::usage peak{};

    auto sample = observe_file_resources(peak);
    require(sample.used.sessions == 0 && sample.used.handles == 0 &&
            sample.used.objects == 0 && sample.used.descriptions == 0, "idle pools");
    require(sample.session_limit == max_sessions && sample.handles_per_session == max_open &&
            sample.description_limit == max_open_descriptions &&
            sample.object_limit == max_file_objects, "profile-bound table sizes");
    require(sample.volume.mounted && sample.volume.total_bytes ==
            static_cast<u64>(fs.n_fatent - 2) * fs.csize * 512u, "actual FAT data capacity");
    fs.free_clst = 0xffffffffu;
    require(!observe_file_resources(peak).volume.free_known, "invalid free cache is unknown");
    const u64 free_before = available_bytes();
    require(free_before != 0 && observe_file_resources(peak).volume.free_bytes == free_before,
            "observed free cache");
    seed_file("f20.txt", "abc", 3);
    require(observe_file_resources(peak).volume.free_bytes + fs.csize * 512u == free_before,
            "actual allocation updated free cache");
    recovery_failed = true;
    require(!observe_file_resources(peak).volume.mounted, "recovery gate hides stale geometry");
    recovery_failed = false;
    std::puts("PASS F20 Files FAT geometry and free cache");

    auto& parent = sessions[0];
    auto& child = sessions[1];
    parent.pid = 100;
    child.pid = 200;
    child.parent_pid = parent.pid;
    const response writer = open_path(parent, "f20.txt", read_write);
    const response reader = open_path(parent, "f20.txt", read_only);
    require(writer.status_code == 0 && reader.status_code == 0, "independent opens");
    request share = make_request(op::transfer);
    share.handle = reader.handle;
    share.offset = child.pid;
    require(call(parent, share).status_code == 0, "authorized handle alias");
    sample = observe_file_resources(peak);
    require(sample.used.sessions == 2 && sample.used.handles == 3 &&
            sample.used.busiest_session == 2 && sample.used.descriptions == 2 &&
            sample.used.objects == 1 && sample.identity_entries == 1 &&
            sample.identities_issued == 1, "alias, description and inode populations are distinct");
    drop_session(parent);
    sample = observe_file_resources(peak);
    require(sample.used.sessions == 1 && sample.used.handles == 1 && sample.used.descriptions == 1 &&
            sample.used.objects == 1 && sample.sampled_peak.handles == 3, "session teardown preserves alias");
    drop_session(child);
    sample = observe_file_resources(peak);
    require(sample.used.sessions == 0 && sample.used.handles == 0 && sample.used.descriptions == 0 &&
            sample.used.objects == 0 && sample.sampled_peak.objects == 1, "last alias releases pools");
    std::puts("PASS F20 Files handle alias and session reclamation");

    // Root directory handles exercise real service admission without consuming
    // a dynamic inode or requiring a large work image.
    for (u32 index = 0; index < max_open_descriptions / max_open; ++index) {
        sessions[index].pid = 1000 + index;
        for (u32 slot = 0; slot < max_open; ++slot) {
            require(open_root(index) == 0, "fill real open descriptions");
        }
    }
    require(open_root(0) == code(status::full), "full client handle table");
    constexpr u32 spare_session = max_open_descriptions / max_open;
    sessions[spare_session].pid = 2000;
    require(open_root(spare_session) == code(status::full), "full global descriptions with spare handles");
    sample = observe_file_resources(peak);
    require(rejected(sample, resources::exhaustion::handles) == 1 &&
            rejected(sample, resources::exhaustion::descriptions) == 1 &&
            sample.used.handles == max_open_descriptions &&
            sample.used.descriptions == max_open_descriptions && sample.used.objects == 0,
            "identify first limit without charging a failed open");
    for (u32 index = 0; index <= spare_session; ++index) {
        drop_session(sessions[index]);
    }
    sample = observe_file_resources(peak);
    require(sample.used.handles == 0 && sample.used.descriptions == 0 &&
            sample.sampled_peak.handles == max_open_descriptions, "full pools recover to baseline");
    std::puts("PASS F20 Files handle and description exhaustion");

    parent.pid = 100;
    const response created = call(parent, make_request(op::anonymous));
    require(created.status_code == 0, "anonymous creation");
    unlink_fault = true;
    require(close_handle(parent, created.handle).status_code == code(status::io), "deferred unlink");
    sample = observe_file_resources(peak);
    require(sample.used.handles == 0 && sample.used.descriptions == 0 &&
            sample.used.objects == 1 && sample.cleanup_pending == 1,
            "service object remains charged until cleanup completes");
    retry_description_cleanup();
    sample = observe_file_resources(peak);
    require(sample.used.objects == 0 && sample.cleanup_pending == 0 &&
            sample.identities_issued > sample.identity_entries, "retry reclaims slot but not identity generation");
    request replacement = make_request(op::replace_begin);
    set_name(replacement, "f20.txt");
    replacement.length = fat32_max_file_bytes;
    require(call(parent, replacement).status_code == code(status::no_space), "real volume cannot stage oversized file");
    sample = observe_file_resources(peak);
    require(sample.responses_no_space == 1 && !sample.staging_active, "reported no-space does not reserve staging");
    std::puts("PASS F20 Files deferred cleanup and media-space refusal");

    const auto near_limit = ~u64{0} - 1;
    count_resource_event(resource_no_space_responses = near_limit);
    count_resource_event(resource_no_space_responses);
    sample = observe_file_resources(peak);
    require(sample.responses_no_space == ~u64{0}, "rejection counters saturate");
    for (auto& count : sample.rejections) { count = ~u64{0}; }
    resources::emit(sample, ~u64{0});
    require(console.starts_with("F20_FILES_POOLS v=1 t=18446744073709551615") &&
            console.find("\nF20_FILES_STORAGE v=1 ") != std::string::npos &&
            console.find("\nF20_FILES_REJECT v=1 ") != std::string::npos &&
            console.ends_with(" no_space=18446744073709551615\n"),
            "sample is delivered as complete bounded console records");
    short_console = true;
    console.clear();
    resources::emit(sample, 1);
    require(console == "FFF", "short writes discard diagnostic tails without retry");
    std::puts("PASS F20 Files bounded diagnostic records and saturation");
}
