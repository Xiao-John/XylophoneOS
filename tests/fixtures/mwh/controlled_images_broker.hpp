// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

namespace controlled_images {
using namespace controlled_processes;
extern "C" const u8 mwh_image_begin[], mwh_image_end[];
constexpr process_entry entry{0x51000000, process_startup_begin - 4096 + 16, process_startup_begin};

static void check_images() {
    ed::information_images profile{};
    ed::information_processes previous{};
    check(ed::available_processes(previous) && ed::available_images(profile), "image discovery");
    const auto& header = profile.base.base.base.base.base.base.base.base.base;
    live_vm_record("F13_IMAGE_PROFILE", {header.version, header.size, header.features,
                                         profile.entry_bytes, profile.stage_flags});
    auto query = ed::make_request(op::query_images);
    check_value(ed::invoke(query, reinterpret_cast<u8*>(&profile) + 8), -3, "image query alignment");
    query.value = 1;
    profile.reserved = 99;
    check(ed::invoke(query, &profile) == -2 && profile.reserved == 99, "image query preserves output");
}
static u64 stage(u64 broker, u64 source, u32 send, u32 response, const char* mode) {
    check_images();
    auto bind = ed::make_request(op::bind);
    bind.broker_pid = broker;
    bind.timeout_ns = 10000000000ull;
    bind.flags = ed::bind_image;
    const auto target = sdk::syscall(sys_process_create, 0, 0, 0);
    check(target > 0, "image stage creation");
    bind.target_pid = target;
    expect(bind, result::state, "image rejects empty");
    auto map = [&](u64 address, const void* bytes, u32 count, u32 protection) {
        process_page page{address, reinterpret_cast<u64>(bytes), count, protection};
        check_value(sdk::syscall(sys_process_map, bind.target_pid, reinterpret_cast<u64>(&page)), 0, "image map");
    };
    const u32 stack_words[] = {0, 0, 0, 0, 0x24683157};
    const u32 startup = 0x13572468;
    auto populate = [&]() {
        map(entry.entry, mwh_image_begin, static_cast<u32>(reinterpret_cast<u64>(mwh_image_end) -
                                                          reinterpret_cast<u64>(mwh_image_begin)), map_read | map_execute);
        map(entry.stack - 16, stack_words, sizeof(stack_words), map_read | map_write);
        map(entry.startup, &startup, sizeof(startup), map_read | map_write);
    };
    populate();
    bind.flags = ed::bind_process_child;
    expect(bind, result::state, "snapshot rejects populated target");
    bind.flags = ed::bind_image;
    bind.length = 1;
    expect(bind, result::shape, "image rejects length");
    bind.length = 0;
    const auto with_stdio = sdk::syscall(sys_process_create, 2, 0, 0);
    check(with_stdio > 0, "image create with stdio");
    bind.target_pid = with_stdio;
    map(entry.startup, &startup, sizeof(startup), map_read | map_write);
    expect(bind, result::state, "image rejects stdio");
    check_value(sdk::syscall(sys_process_abort, with_stdio), 0, "image stdio abort");
    bind.target_pid = target;
    const auto image = ed::invoke(bind);
    check(image > 0, "image binding");
    auto replace = ed::make_request(op::process_replace, source, 1);
    replace.value = image;
    replace.buffer = reinterpret_cast<u64>(&entry);
    replace.length = sizeof(entry);
    expect(replace, result::denied, "controller cannot replace");
    pipe_send(send, image);
    pipe_send(send, target);
    check_value(pipe_read(response), 2, "image confirmation");
    check_value(sdk::syscall(sys_process_start, target, replace.buffer), process_error_state, "image cannot start");
    check_value(sdk::syscall(sys_process_map, target, 0), process_error_state, "image frozen");
    check_value(sdk::syscall(sys_process_stdio, target, 1, 1), process_error_state, "image frozen stdio");
    check_value(sdk::syscall(sys_process_tls, target, 0), process_error_state, "image frozen TLS");
    const process_budget_vector limits{1, 16, 1, 1, 0, 0};
    check_value(sdk::set_process_budget(target, limits), process_error_state, "image frozen budget");
    if (!strcmp(mode, "image_replace")) {
        const auto restricted = sdk::syscall(sys_process_create, 0, 0, 0);
        check(restricted > 0, "image narrower stage");
        bind.target_pid = restricted;
        populate();
        check_value(sdk::set_process_budget(restricted, limits), 0, "image narrower budget");
        const auto other = ed::invoke(bind);
        check(other > 0, "image narrower binding");
        pipe_send(send, other);
    }
    return target;
}
static void controller(u64 stage_pid, u32 send, u32 response, const char* mode) {
    if (!strcmp(mode, "image_replace")) check_other_broker(send, response);
    if (!strcmp(mode, "image_broker_exit")) return;
    check_value(pipe_read(response), 4, "image action");
    if (!strcmp(mode, "image_abort"))
        check_value(sdk::syscall(sys_process_abort, stage_pid), 0, "image stage abort");
    process_status status{};
    check_value(sdk::syscall(sys_process_wait, stage_pid, reinterpret_cast<u64>(&status),
                             process_wait_nonblocking), process_error_denied, "image no completion");
    pipe_send(send, 3);
}
static int broker(u64 binding, const char* mode) {
    const auto image = fd_read(0);
    const auto stage_pid = fd_read(0);
    const auto confirm = ed::make_request(op::confirm, image);
    const bool delayed = !strcmp(mode, "image_abort");
    if (!delayed) expect(confirm, result::ok, "image confirmation");
    ack(2);
    const auto start = receive(binding, 340);
    auto pointer = ed::make_request(op::thread_pointer, binding, start.token);
    pointer.address = start.arguments[0];
    expect(pointer, result::ok, "image old FS");
    complete(start, 0);
    const auto source = receive(binding, 341);
    process_entry proposed = entry;
    auto replace = ed::make_request(op::process_replace, binding, source.token);
    replace.value = image;
    replace.buffer = reinterpret_cast<u64>(&proposed);
    replace.length = sizeof(proposed);
    if (delayed) {
        expect(replace, result::state, "image requires confirmation");
        expect(confirm, result::ok, "image late confirmation");
    }
    expect(confirm, result::state, "image single confirmation");
    auto wrong = replace;
    if (!strcmp(mode, "image_replace")) {
        wrong.value = fd_read(0);
        expect(ed::make_request(op::confirm, wrong.value), result::ok, "image narrower confirmation");
        expect(wrong, result::state, "image rejects mismatched budget");
        expect(ed::make_request(op::revoke, wrong.value), result::ok, "image narrower revoke");
        wrong.value = fd_read(0);
        expect(wrong, result::denied, "image different broker");
        ack(5);
        wrong = replace;
    }
    wrong.token = start.token;
    expect(wrong, result::stale, "image old token");
    wrong = replace;
    wrong.value = binding;
    expect(wrong, result::state, "image rejects self");
    wrong.value = ~u64{0};
    expect(wrong, result::stale, "image stale stage");
    wrong.value = 0;
    expect(wrong, result::shape, "image missing binding");
    wrong = replace;
    wrong.flags = 1;
    expect(wrong, result::shape, "image unexpected flags");
    wrong = replace;
    wrong.length--;
    expect(wrong, result::shape, "image entry size");
    wrong = replace;
    wrong.buffer++;
    expect(wrong, result::address, "image entry alignment");
    wrong.buffer = 0x1000;
    expect(wrong, result::address, "image entry unmapped");
    auto clone = ed::make_request(op::process_clone, binding, source.token);
    clone.value = image;
    expect(clone, result::state, "image cannot clone");
    proposed.entry = entry.startup;
    expect(replace, result::address, "image NX entry");
    proposed = entry;
    proposed.stack = process_stack_bottom + 16;
    expect(replace, result::address, "image stack absent");
    proposed = entry;
    proposed.startup += 4096;
    expect(replace, result::address, "image startup absent");
    proposed = entry;
    ed::context_seed seed{1, sizeof(seed), 0, process_startup_begin - 32, pointer.address, 0};
    auto prepare = ed::make_request(op::context_prepare, binding, source.token);
    prepare.buffer = reinterpret_cast<u64>(&seed);
    prepare.length = sizeof(seed);
    const auto reserved = ed::invoke(prepare);
    check(reserved > 0, "image peer prepare");
    expect(replace, result::state, "image prepared peer");
    auto abort = ed::make_request(op::context_abort, binding, source.token);
    abort.value = reserved;
    expect(abort, result::ok, "image peer abort");
    ed::frame_state state{};
    auto snapshot = ed::make_request(op::context_snapshot, binding, source.token);
    snapshot.buffer = reinterpret_cast<u64>(&state);
    snapshot.length = sizeof(state);
    expect(snapshot, result::ok, "image old frame");
    check(state.thread_pointer == pointer.address && state.r12 == 0x76543210 &&
          state.fxsave[160 + 9 * 16] == 0x10 && state.fxsave[4], "image original state preserved");
    if (!strcmp(mode, "image_broker_exit")) {
        live_vm_record("F13_IMAGE_ROLLBACK", {3});
        return 0;
    }
    const bool commit = !strcmp(mode, "image_replace");
    const bool revoke = !strcmp(mode, "image_revoke");
    if (commit) {
        expect(replace, result::ok, "image commit");
        expect(replace, result::stale, "image replace once");
        expect(snapshot, result::stale, "image original token retired");
    } else if (revoke) {
        expect(ed::make_request(op::revoke, image), result::ok, "image revoke");
    }
    ack(4);
    check_value(fd_read(0), 3, "image controller checked result");
    expect(ed::make_request(op::revoke, image), result::stale, "image stage retired");
    if (!commit) {
        expect(replace, result::stale, "image retired destination");
        complete(source, 0);
        const auto resumed = receive(binding, 342);
        check(resumed.arguments[0] == 222 && resumed.image_generation == source.image_generation,
              "image continued in old program");
        complete(resumed, 0);
        const auto done = receive(binding, 60);
        check_value(done.arguments[0], 37, "image old exit value");
        complete(done, 0, true);
        live_vm_record("F13_IMAGE_ROLLBACK", {revoke ? 2 : 1});
        return 0;
    }
    const auto replaced = receive(binding, 350);
    check(replaced.target_pid == source.target_pid && replaced.target_pid != stage_pid &&
          replaced.target_tid == source.target_tid && replaced.token != source.token &&
          replaced.image_generation == source.image_generation + 1 && replaced.arguments[0] == entry.startup,
          "image identity and generation");
    auto restore = ed::make_request(op::context_restore, binding, replaced.token);
    restore.buffer = snapshot.buffer;
    restore.length = snapshot.length;
    state.token = replaced.token;
    expect(restore, result::stale, "image stale frame generation");
    snapshot.token = replaced.token;
    expect(snapshot, result::ok, "image new frame");
    check(!state.thread_pointer && !state.r12 && !state.fxsave[4] && state.stack == entry.stack,
          "image reset registers");
    for (u32 i = 160; i < 416; ++i) check(!state.fxsave[i], "image reset XMM");
    u32 word = 0;
    auto read = ed::make_request(op::copy, binding, replaced.token);
    read.buffer = reinterpret_cast<u64>(&word);
    read.address = pointer.address;
    read.length = sizeof(word);
    expect(read, result::address, "image discarded old address");
    complete(replaced, 29);
    const auto done = receive(binding, 60);
    check_value(done.arguments[0], 0, "image new exit value");
    complete(done, 0, true);
    live_vm_record("F13_IMAGE_CHANGED", {static_cast<i64>(source.target_pid), static_cast<i64>(replaced.target_pid),
        static_cast<i64>(stage_pid), static_cast<i64>(source.target_tid), static_cast<i64>(replaced.target_tid),
        static_cast<i64>(source.image_generation), static_cast<i64>(replaced.image_generation)});
    return 0;
}
}
