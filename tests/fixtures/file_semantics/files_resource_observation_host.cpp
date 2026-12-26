// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#define XOS_FILES_UNCERTAIN_PROBE 1
#define xos_file_fixture_external_syscall
#define main file_semantics_baseline_main
#include "file_semantics.cpp"
#undef main
#include <xos/file_client.hpp>

namespace {
static_assert(sizeof(open_record) == 2 * sizeof(u32));

std::string console;
bool short_console;
enum class reply_fault { none, status_error, wrong_length, unknown_flags, inconsistent_counts, tail_byte };
reply_fault reply_fault_mode;
u32 exchange_session;
i64 resource_clock = 1;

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

response open_root(u32 session_index) {
    request in = make_request(op::open);
    set_name(in, "/");
    in.flags = read_only | open_directory;
    return request_from(session_index, in);
}
}

namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    if (number == sys_clock_monotonic) return resource_clock;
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

// Link the SDK's optional libc session transport on both ELF and Mach-O.
extern "C" void xos_file_session_lock() {}
extern "C" void xos_file_session_unlock() {}
extern "C" xos::i64 xos_file_session_lock_until(xos::u64) { return 0; }
extern "C" xos::u32 xos_file_request_id() { return 42; }

extern "C" xos::i64 xos_file_session_exchange(const xos::file::request* input,
                                               xos::file::response* output) {
    using namespace xos::file;
    request in = *input;
    in.magic = request_magic;
    in.version = abi_version;
    in.request_id = 42;
    *output = request_from(exchange_session, in);
    if (reply_fault_mode == reply_fault::status_error) return code(status::invalid);
    if (reply_fault_mode == reply_fault::wrong_length) output->length -= 1;
    if (reply_fault_mode == reply_fault::unknown_flags || reply_fault_mode == reply_fault::inconsistent_counts) {
        resource_snapshot sample{};
        std::memcpy(&sample, output->data, sizeof(sample));
        if (reply_fault_mode == reply_fault::unknown_flags) sample.flags |= 0x80000000;
        else sample.handles.used = sample.handles.capacity + 1;
        std::memcpy(output->data, &sample, sizeof(sample));
    }
    if (reply_fault_mode == reply_fault::tail_byte) output->data[sizeof(resource_snapshot)] = 1;
    return output->status_code;
}

extern "C" xos::i64 xos_file_session_exchange_until(const xos::file::request* input,
                                                     xos::file::response* output, xos::u64 deadline) {
    require(deadline != 0, "finite transport received a deadline");
    return xos_file_session_exchange(input, output);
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

    // Root directory handles exercise both admission budgets with no dynamic inode.
    constexpr u32 total_handle_capacity = max_sessions * max_open;
    constexpr u32 fill_count = max_open_descriptions < total_handle_capacity
        ? max_open_descriptions : total_handle_capacity;
    constexpr u32 first_session_count = max_open < fill_count ? max_open : fill_count;
    sessions[0].pid = 1000;
    const response initial = open_root(0);
    require(initial.status_code == 0 && initial.handle != 0, "open first root handle");
    for (u32 slot = 1; slot < first_session_count; ++slot) {
        require(open_root(0).status_code == 0, "fill first session");
    }
    if constexpr (first_session_count == max_open) {
        const u32 generation = generations[0];
        const response refused = open_root(0);
        require(refused.status_code == code(status::full) && refused.handle == 0 &&
                generations[0] == generation, "session rejection does not issue a handle");
        sample = observe_file_resources(peak);
        require(sample.used.handles == max_open && sample.used.descriptions == max_open &&
                rejected(sample, resources::exhaustion::handles) == 1,
                "session rejection leaves global accounting unchanged");

        require(close_handle(sessions[0], initial.handle).status_code == 0, "free session slot");
        const response replacement = open_root(0);
        require(replacement.status_code == 0 && replacement.handle != initial.handle &&
                close_handle(sessions[0], initial.handle).status_code == code(status::bad_handle),
                "reopen uses a fresh handle");
    }

    for (u32 open = first_session_count; open < fill_count; ++open) {
        const u32 index = open / max_open;
        sessions[index].pid = 1000 + index;
        require(open_root(index).status_code == 0, "fill real open descriptions");
    }
    constexpr bool has_spare_handles = max_open_descriptions < total_handle_capacity;
    if constexpr (has_spare_handles) {
        constexpr u32 spare_session = max_open_descriptions / max_open;
        sessions[spare_session].pid = 1000 + spare_session;
        const u32 generation = generations[spare_session];
        const response refused = open_root(spare_session);
        require(refused.status_code == code(status::full) && refused.handle == 0 &&
                generations[spare_session] == generation, "global description rejection with spare handles");
    }
    sample = observe_file_resources(peak);
    require(rejected(sample, resources::exhaustion::handles) == (first_session_count == max_open ? 1u : 0u) &&
            rejected(sample, resources::exhaustion::descriptions) == (has_spare_handles ? 1u : 0u) &&
            sample.used.handles == fill_count && sample.used.descriptions == fill_count &&
            sample.used.objects == 0, "identify independent limits without charging rejected opens");
    constexpr u32 alias_session = (fill_count + max_open - 1) / max_open;
    if constexpr (alias_session < max_sessions) {
        // Keep the description pool full, replacing one root open with a
        // readable file. A free peer session isolates the global quota from
        // both the per-session limit and the inode/FatFs lock pool.
        require(close_handle(parent, parent.opens[0].handle).status_code == 0, "free one description");
        const response source = open_path(parent, "f20.txt", read_only);
        require(source.status_code == 0, "reuse freed description for real file");
        auto& peer = sessions[alias_session];
        peer.pid = 2000; peer.parent_pid = parent.pid;
        request transfer = make_request(op::transfer);
        transfer.handle = source.handle; transfer.offset = peer.pid;
        const response alias = request_from(0, transfer);
        require(alias.status_code == 0 && alias.handle != 0, "full description pool admits owned alias");
        sample = observe_file_resources(peak);
        require(sample.used.descriptions == fill_count && sample.used.handles == fill_count + 1 &&
                sample.used.objects == 1, "alias shares description while consuming only a handle");

        const u32 generation = generations[alias_session];
        request truncate = make_request(op::open);
        set_name(truncate, "f20.txt"); truncate.flags = write_only | open_truncate;
        const response refused_truncate = request_from(alias_session, truncate);
        request pin = make_request(op::retain_pin); pin.handle = alias.handle;
        const response refused_pin = request_from(alias_session, pin);
        require(refused_truncate.status_code == code(status::full) && refused_truncate.handle == 0 &&
                refused_pin.status_code == code(status::full) && refused_pin.handle == 0 &&
                generations[alias_session] == generation, "global refusal does not publish truncate or pin handles");
        const response preserved = read_handle(parent, source.handle, 3);
        require(preserved.status_code == 0 && preserved.length == 3 &&
                std::memcmp(preserved.data, "abc", 3) == 0, "description exhaustion precedes O_TRUNC");
        sample = observe_file_resources(peak);
        require(sample.used.descriptions == fill_count && sample.used.handles == fill_count + 1 &&
                sample.pinned_objects == 0 && sample.used.objects == 1 &&
                rejected(sample, resources::exhaustion::descriptions) == 3,
                "failed open and pin leave references and occupancy unchanged");

        require(close_handle(parent, parent.opens[1].handle).status_code == 0, "free a peer's description slot");
        truncate.flags = write_only;
        const response writer = request_from(alias_session, truncate);
        require(writer.status_code == 0 && writer.handle != alias.handle,
                "peer reuses released slot and failed pin has no invisible write exclusion");
        require(close_handle(peer, writer.handle).status_code == 0, "close peer writer");
        const u32 descriptions_before_exit = observe_file_resources(peak).used.descriptions;
        u32 parent_handles = 0;
        for (const auto& entry : parent.opens) if (entry.occupied()) ++parent_handles;
        drop_session(parent);
        require(observe_file_resources(peak).used.descriptions == descriptions_before_exit - parent_handles + 1,
                "owner exit retains the aliased description");
        require(seek_handle(peer, alias.handle, 0, seek_set).status_code == 0, "seek surviving alias");
        const response survived = read_handle(peer, alias.handle, 3);
        require(survived.status_code == 0 && survived.length == 3 &&
                std::memcmp(survived.data, "abc", 3) == 0, "alias still reaches original inode after owner exit");
        const u32 descriptions_before_close = observe_file_resources(peak).used.descriptions;
        require(close_handle(peer, alias.handle).status_code == 0, "close last alias");
        sample = observe_file_resources(peak);
        require(sample.used.descriptions + 1 == descriptions_before_close && sample.used.objects == 0 &&
                close_handle(peer, alias.handle).status_code == code(status::bad_handle),
                "last alias releases description and inode without authorizing stale handle");
        std::puts("PASS Files global description pressure: atomic truncate/pin refusal, alias and peer recovery");
    }
    for (auto& session : sessions) {
        if (session.pid) drop_session(session);
    }
    sample = observe_file_resources(peak);
    require(sample.used.handles == 0 && sample.used.descriptions == 0 &&
            sample.sampled_peak.handles == fill_count + (alias_session < max_sessions ? 1u : 0u),
            "full pools recover to baseline");
    std::printf("PASS Files handle and description exhaustion handles=%u descriptions=%u objects=%u\n",
                max_open, max_open_descriptions, max_file_objects);

    // Reusing a slot must never revive the old handle, even at the generation limit.
    constexpr u32 last = max_sessions - 1;
    auto& peer = sessions[last];
    peer.pid = 300;
    generations[last] = 0xfffffffdu;
    const auto old = open_root(last);
    require(old.status_code == 0 && old.handle == 0xfffffffeu &&
            close_handle(peer, old.handle).status_code == 0, "penultimate handle closed");
    const auto final_open = open_root(last);
    require(final_open.status_code == 0 && final_open.handle == 0xffffffffu &&
            peer.opens[0].handle == final_open.handle, "last generation reuses first slot");
    require(close_handle(peer, 0).status_code == code(status::bad_handle) &&
            close_handle(peer, old.handle).status_code == code(status::bad_handle) &&
            close_handle(peer, final_open.handle).status_code == 0, "only active generation can close");
    const auto exhausted = open_root(last);
    sample = observe_file_resources(peak);
    require(exhausted.status_code == code(status::full) && exhausted.handle == 0 &&
            !sample.used.handles && !sample.used.descriptions &&
            rejected(sample, resources::exhaustion::handle_generation) == 1, "no handle wrap");
    drop_session(peer);
    std::puts("PASS Files zero, stale and exhausted handles");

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

    reset_media();
    resource_bootstrap_channel = {23, 22};
    parent = client_session{101, 0, 22, 23, 0, false, {}};
    child = client_session{102, 101, 22, 24, 0, false, {}};
    const auto query = make_request(op::resource_snapshot);
    auto denied = request_from(1, query);
    require(denied.status_code == code(status::access_denied) && !denied.length,
            "request-side match alone does not grant resource access");
    child.request_handle = 25;
    child.response_handle = 23;
    denied = request_from(1, query);
    require(denied.status_code == code(status::access_denied) && !denied.length,
            "response-side match alone does not grant resource access");
    resource_bootstrap_channel = {};
    require(request_from(0, query).status_code == code(status::access_denied), "absent bootstrap pair");
    resource_bootstrap_channel = {23, 22};

    auto malformed = query;
    malformed.data[sizeof(malformed.data) - 1] = 1;
    require(request_from(0, malformed).status_code == code(status::invalid), "reject filled request tail");
    malformed = query;
    malformed.name[sizeof(malformed.name) - 1] = 1;
    require(request_from(0, malformed).status_code == code(status::invalid), "reject filled request name");
    resource_clock = -2;
    require(request_from(0, query).status_code == code(status::io), "clock unavailable");
    resource_clock = 1234;

    seed_file("pinned", "x", 1);
    require(available_bytes() != 0, "populate the FatFs free-count cache");
    const response pin_one = open_path(parent, "pinned", read_only | open_pin);
    const response pin_two = open_path(parent, "pinned", read_only | open_pin);
    require(pin_one.status_code == 0 && pin_two.status_code == 0, "two pin descriptions of one inode");
    xos::file::client client{};
    resource_snapshot wire{};
    require(client.set_deadline(8888), "accept a finite deadline");
    require(client.query_resources(wire) == 0 && wire.sampled_at_ns == 1234 &&
            wire.handles.used == 2 && wire.descriptions.used == 2 && wire.objects.used == 1 &&
            wire.pinned_objects == 1 && wire.sessions.capacity == max_sessions &&
            wire.handles.capacity == max_sessions * max_open &&
            wire.flags == (resource_volume_mounted | resource_volume_valid) &&
            wire.volume_free_bytes <= wire.volume_total_bytes, "bootstrap SDK observation matches live tables");
    const u64 saved_timestamp = wire.sampled_at_ns;
    exchange_session = 1;
    require(client.query_resources(wire) == code(status::access_denied) && wire.sampled_at_ns == saved_timestamp,
            "unauthorized SDK call preserves output");
    exchange_session = 0;
    ++resource_clock;
    for (const auto fault : {reply_fault::status_error, reply_fault::wrong_length,
                              reply_fault::unknown_flags, reply_fault::inconsistent_counts, reply_fault::tail_byte}) {
        reply_fault_mode = fault;
        const i64 expected = fault == reply_fault::status_error ? code(status::invalid) : code(status::io);
        require(client.query_resources(wire) == expected && wire.sampled_at_ns == saved_timestamp,
                "old service or malformed response preserves output");
    }
    reply_fault_mode = reply_fault::none;
    fs.free_clst = 0xffffffffu;
    require(client.query_resources(wire) == 0 && wire.flags == resource_volume_mounted &&
            !wire.volume_total_bytes && !wire.volume_free_bytes, "unknown cached free space omits wire bytes");
    recovery_failed = true;
    require(client.query_resources(wire) == 0 &&
            wire.flags == (resource_volume_mounted | resource_recovery_failed) &&
            !wire.volume_total_bytes && !wire.volume_free_bytes, "recovery-failed sample marks unavailable bytes");
    std::puts("PASS F20 Files bootstrap-pair authority and wire validation");
}
