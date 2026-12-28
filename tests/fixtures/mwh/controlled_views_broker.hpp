// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

namespace controlled_views {
using namespace controlled_processes;
constexpr u64 stack = 0x50000000, first = stack + 4096, second = stack + 8192;
constexpr u32 retry_groups = 8;

static u64 reserve_view(u64 broker, u64 parent, u32 send, u32 response) {
    const i64 pid = sdk::syscall(sys_process_create, 0, 0, 0);
    check(pid > 0, "view create");
    auto bind = ed::make_request(op::bind);
    bind.target_pid = pid;
    bind.broker_pid = broker;
    bind.flags = ed::bind_process_child;
    bind.timeout_ns = ed::timeout_limit_ns;
    const i64 child = ed::invoke(bind);
    check(child > 0, "view bind");
    auto foreign = ed::make_request(op::process_view, parent, 1);
    foreign.value = child;
    foreign.address = stack + 32;
    expect(foreign, result::denied, "view controller cannot submit");
    pipe_send(send, child);
    pipe_send(send, pid);
    check_value(pipe_read(response), 2, "view confirmed");
    return static_cast<u64>(pid);
}

static void watch(u64 broker, u64 parent, u64 pid, u32 send, u32 response) {
    for (;;) {
        const auto answer = pipe_read(response);
        if (answer == 4)
            check_value(sdk::syscall(sys_process_abort, pid), 0, "view abort by controller");
        else check(answer == 5 || answer == pid, "view publication");
        process_status status{};
        check_value(sdk::syscall(sys_process_wait, pid, reinterpret_cast<u64>(&status),
                                 process_wait_nonblocking), process_error_denied, "view no controller wait");
        pipe_send(send, 3);
        if (answer == pid) return;
        pid = reserve_view(broker, parent, send, response);
    }
}

static void observe_word(const ed::event& from, u64 address, u32 expected, bool removed = false) {
    u32 word = 0;
    auto read = ed::make_request(op::copy, from.binding, from.token);
    read.address = address;
    read.buffer = reinterpret_cast<u64>(&word);
    read.length = sizeof(word);
    if (removed) expect(read, result::address, "view removed");
    else check(ed::invoke(read) == 4 && word == expected, "view shared word");
}
static void exchange(const ed::event& from, u64 address, u32 old_word, u32 new_word) {
    auto change = ed::make_request(op::word_atomic, from.binding, from.token);
    change.flags = ed::word_exchange;
    change.address = address;
    change.value = new_word;
    check_value(ed::invoke(change), old_word, "view atomic exchange");
}
static void remove_view(const ed::event& removing, const ed::event& keeping, u64 address) {
    auto remove = ed::make_request(op::page_remove, removing.binding, removing.token);
    remove.address = address;
    expect(remove, result::ok, "view independent removal");
    observe_word(removing, address, 0, true);
    observe_word(keeping, address, 703);
    exchange(keeping, address, 703, 704);
    observe_word(keeping, address, 704);
}

static int serve(u64 binding, const char* mode) {
    ed::information_process_views profile{};
    ed::information_images previous{};
    check(ed::available_images(previous) && ed::available_process_views(profile), "view discovery");
    const auto& base = profile.base.base.base.base.base.base.base.base.base.base;
    live_vm_record("F13_VIEW_PROFILE", {base.version, base.size, base.features, profile.view_batch_pages,
                                        profile.stack_alignment});
    auto query = ed::make_request(op::query_process_views);
    check_value(ed::invoke(query, reinterpret_cast<u8*>(&profile) + 8), -3, "view profile alignment");
    query.flags = 1;
    profile.reserved = 43;
    check(ed::invoke(query, &profile) == -2 && profile.reserved == 43, "view profile shape");
    auto confirm = [&]() {
        const auto id = fd_read(0);
        const auto pid = fd_read(0);
        expect(ed::make_request(op::confirm, id), result::ok, "view confirm");
        ack(2);
        struct pair { u64 binding, pid; };
        return pair{id, pid};
    };
    auto child = confirm();
    const auto start = receive(binding, 340);
    auto pointer = ed::make_request(op::thread_pointer, binding, start.token);
    pointer.address = start.arguments[0];
    expect(pointer, result::ok, "view FS");
    complete(start, 0);
    const auto source = receive(binding, 341);
    const u64 data[] = {703, 0, 0, 0, 0x13572468};
    auto map = ed::make_request(op::page_map, binding, source.token);
    map.value = 3;
    map.length = sizeof(data);
    map.buffer = reinterpret_cast<u64>(data);
    for (u64 address = stack; address <= second; address += 4096) {
        map.address = address;
        expect(map, result::ok, "view data page");
    }
    auto create = ed::make_request(op::process_view, binding, source.token);
    create.value = child.binding;
    create.address = stack + 32;
    auto wrong = create;
    wrong.address = 0;
    expect(wrong, result::shape, "view missing stack");
    wrong.address = stack + 31;
    expect(wrong, result::address, "view stack alignment");
    wrong.address = stack;
    expect(wrong, result::address, "view stack missing push space");
    wrong = create;
    wrong.value = binding;
    expect(wrong, result::state, "view self");
    wrong.value = ~u64{0};
    expect(wrong, result::stale, "view missing destination");
    wrong = create;
    wrong.token = start.token;
    expect(wrong, result::stale, "view stale source");
    wrong = create;
    wrong.buffer = 8;
    expect(wrong, result::shape, "view foreign field");
    // Partition all partial boundaries by (batch - 1) mod 8. Every phase
    // reuses the original parent token and must eventually publish once.
    const bool retry = !strncmp(mode, "view_retry", 10);
    const u32 phase = retry ? static_cast<u32>(mode[10] - '0') : 0;
    check(phase < retry_groups, "view phase");
    u32 batches = 0, stops = 0;
    for (;;) {
        const auto result_code = ed::invoke(create);
        check(++batches < 65536, "view scan bound");
        if (result_code != static_cast<i64>(result::again)) {
            check_value(result_code, static_cast<i64>(child.pid), "view publish");
            break;
        }
        if (batches == 1) {
            wrong = create;
            wrong.address += 16;
            expect(wrong, result::state, "view immutable stack");
            wrong.address = 0;
            wrong.action = op::process_clone;
            expect(wrong, result::state, "view cannot become copy");
            expect(ed::make_request(op::complete, binding, source.token), result::state, "view frozen parent");
            if (!strcmp(mode, "view_broker_exit")) {
                live_vm_record("F13_VIEW_ROLLBACK", {1});
                return 0;
            }
            if (!strcmp(mode, "view_parent_revoke")) {
                expect(ed::make_request(op::revoke, binding), result::ok, "view revoke parent");
                expect(create, result::stale, "view parent retired");
                expect(ed::make_request(op::revoke, child.binding), result::stale, "view child retired");
                live_vm_record("F13_VIEW_ROLLBACK", {2});
                return 0;
            }
        }
        if (!retry || batches != 1 + phase + stops * retry_groups) continue;
        const bool revoke = (stops & 1) != 0;
        if (revoke) expect(ed::make_request(op::revoke, child.binding), result::ok, "view revoke partial");
        ack(revoke ? 5 : 4);
        check_value(fd_read(0), 3, "view partial retired");
        expect(create, result::stale, "view original destination retired");
        observe_word(source, first, 703);
        child = confirm();
        create.value = child.binding;
        batches = 0;
        ++stops;
    }
    check(batches > 1, "view batch count");
    expect(create, result::state, "view single publication");
    ack(child.pid);
    check_value(fd_read(0), 3, "view ownership acknowledged");
    const auto spawned = receive(child.binding, 342);
    check(spawned.target_pid == child.pid && spawned.arguments[0] == 222 &&
          spawned.target_tid != source.target_tid, "view child identity");
    ed::frame_state state{};
    auto snapshot = ed::make_request(op::context_snapshot, child.binding, spawned.token);
    snapshot.buffer = reinterpret_cast<u64>(&state);
    snapshot.length = sizeof(state);
    expect(snapshot, result::ok, "view child frame");
    check(state.stack == create.address + 8 && state.thread_pointer == pointer.address, "view child stack and FS");
    observe_word(source, pointer.address, 222);
    exchange(source, pointer.address, 222, 111);
    observe_word(spawned, pointer.address, 111);
    auto protect = ed::make_request(op::page_protect, child.binding, spawned.token);
    protect.address = first;
    protect.value = 5;
    expect(protect, result::state, "view writable alias cannot execute");
    remove_view(source, spawned, first);
    remove_view(spawned, source, second);
    const bool killed = !strcmp(mode, "view_kill");
    if (killed) expect(ed::make_request(op::revoke, child.binding), result::ok, "view published revoke");
    else {
        complete(spawned, 0);
        const auto done = receive(child.binding, 60);
        check_value(done.arguments[0], 37, "view child exit");
        complete(done, 37, true);
    }
    process_status status{};
    auto wait = ed::make_request(op::process_wait, binding, source.token);
    wait.target_pid = child.pid;
    wait.buffer = reinterpret_cast<u64>(&status);
    wait.length = sizeof(status);
    const auto deadline = now() + 3000000000ull;
    i64 ready;
    while ((ready = ed::invoke(wait)) == static_cast<i64>(result::again)) {
        check(now() < deadline, "view child completion");
        sdk::yield();
    }
    check(ready == 0 && status.pid == child.pid &&
          (killed ? status.outcome == process_outcome::killed :
                    status.outcome == process_outcome::exited && status.code == 37), "view status");
    expect(wait, result::denied, "view only one completion");
    observe_word(source, second, 704);
    complete(source, child.pid);
    const auto parent = receive(binding, 343);
    check(parent.arguments[0] == child.pid && parent.arguments[1] == 111, "view parent resumes");
    complete(parent, 37);
    const auto done = receive(binding, 60);
    check_value(done.arguments[0], 0, "view parent exit");
    complete(done, 0, true);
    live_vm_record("F13_VIEW_PASS", {static_cast<i64>(source.target_pid), static_cast<i64>(child.pid),
                                      batches, stops, static_cast<i64>(status.outcome), status.code});
    return 0;
}
}
