// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

namespace controlled_processes {
using op = ed::operation;
using result = ed::result;
static void expect(const ed::request& request, result expected, const char* label) {
    check_value(ed::invoke(request), static_cast<i64>(expected), label);
}
static void ack(u64 value) {
    check_value(sdk::write(1, &value, sizeof(value)), 8, "process ack");
}
static ed::event receive(u64 binding, u64 number) {
    const auto request = ed::make_request(op::receive, binding);
    ed::event event{};
    const auto deadline = now() + 5000000000ull;
    i64 received;
    while ((received = ed::invoke(request, &event)) == static_cast<i64>(result::again)) {
        check(now() < deadline, "process event timeout");
        sdk::yield();
    }
    check_value(received, 0, "process receive");
    check(event.binding == binding && event.target_pid && event.target_tid && event.token, "process event identity");
    check_value(event.number, number, "process event number");
    return event;
}
static void complete(const ed::event& event, u64 value, bool exit = false) {
    auto request = ed::make_request(op::complete, event.binding, event.token);
    request.value = value;
    request.flags = exit ? ed::complete_exit : 0;
    expect(request, result::ok, "process resume");
}
static ed::event interrupt_wait(const ed::event& previous, ed::event_kind kind) {
    auto request = ed::make_request(op::context_interrupt, previous.binding);
    request.value = previous.target_tid;
    expect(request, result::ok, "child interrupt wait");
    ed::interrupt_event captured{};
    const auto get = ed::make_request(op::receive_interrupts, previous.binding);
    check_value(ed::invoke(get, &captured), 0, "child typed capture");
    const auto& current = captured.base;
    check(current.version == 2 && current.size == sizeof(captured) && captured.kind == kind &&
          current.target_pid == previous.target_pid && current.target_tid == previous.target_tid &&
          current.binding == previous.binding && current.token && current.token != previous.token &&
          !current.number && !captured.reserved && !captured.reserved_tail, "child wait identity");
    expect(ed::make_request(op::complete, previous.binding, previous.token), result::stale,
           "child old token retired");
    return current;
}
static ed::event check_child_waits(const ed::event& event, u64 address) {
    auto wake = ed::make_request(op::context_wake, event.binding, event.token);
    wake.address = address;
    wake.length = 1;
    expect(wake, result::ok, "child wake empty");
    ed::update_seed update{1, sizeof(update), 0, address, address, 222, 223, 1, 1};
    auto change = ed::make_request(op::word_update_wake, event.binding, event.token);
    change.buffer = reinterpret_cast<u64>(&update);
    change.length = sizeof(update);
    expect(change, result::ok, "child private update");
    ed::wait_seed seed{1, sizeof(seed), 0, address, ed::deadline_infinite, 222, 0, 0, -110, -14};
    auto park = ed::make_request(op::context_park, event.binding, event.token);
    park.buffer = reinterpret_cast<u64>(&seed);
    park.length = sizeof(seed);
    expect(park, result::again, "child mismatched wait");
    seed.expected = 223;
    expect(park, result::ok, "child park on private word");
    const auto word = interrupt_wait(event, ed::event_kind::word_wait);
    auto delay = ed::make_request(op::context_delay, event.binding, word.token);
    delay.timeout_ns = ed::deadline_infinite;
    expect(delay, result::ok, "child park until IO");
    const auto captured = interrupt_wait(word, ed::event_kind::deadline_wait);
    live_vm_record("F13_PROCESS_WAITS", {static_cast<i64>(event.target_pid),
                                        static_cast<i64>(event.target_tid), 2});
    return captured;
}
static void check_profile() {
    ed::information_processes profile{};
    ed::information_shared_pages previous{};
    check(ed::available_shared_pages(previous) && ed::available_processes(profile), "process discovery");
    const auto& header = profile.base.base.base.base.base.base.base.base;
    live_vm_record("F13_PROCESS_PROFILE", {header.version, header.size, header.features,
                                           profile.clone_batch_pages, profile.status_bytes});
    auto query = ed::make_request(op::query_processes);
    check_value(ed::invoke(query, reinterpret_cast<u8*>(&profile) + 8), -3, "process query alignment");
    query.value = 1;
    profile.reserved = 99;
    check(ed::invoke(query, &profile) == -2 && profile.reserved == 99, "process query preserves output");
    expect(ed::make_request(static_cast<op>(42)), result::shape, "process unknown operation");
}
static i64 set_budget(u64 child, void*) {
    process_budget_snapshot snapshot{};
    check_value(sdk::query_process_budget(child, snapshot), 0, "process budget baseline");
    // The broker runs the same binary. Leave room for both target images,
    // then charge spare pages explicitly while exercising the refusal path.
    const process_budget_vector limits{8, 2 * snapshot.attributed.pages + 192, 8, 8, 2, 4};
    check_value(sdk::set_process_budget(child, limits), 0, "process tree budget");
    return sdk::syscall(sys_process_authority, child, static_cast<u64>(process_authority_mode::copy_from_caller));
}
static void run_budget(const char* path, const char* mode) {
    // The shell already installed a root domain on this driver. Narrow it on
    // a fresh controller before it starts so every target inherits the limit.
    const char* args[] = {"domain_probe", path, mode, "nested"};
    sdk::spawn_options options{};
    options.prepare_child = set_budget;
    const auto owner = sdk::spawn_file_options("/bin/domain_probe", 4, args, options);
    check(owner > 0, "process budget controller");
    process_status status{};
    check(sdk::wait(owner, status) == 0 && status.outcome == process_outcome::exited && !status.code,
          "process budget controller exit");
}
static void test_budget(const ed::request& clone) {
    process_budget_snapshot before{}, full{}, refused{}, restored{};
    auto sample = [&](process_budget_snapshot& snapshot) {
        check_value(sdk::query_process_budget(sdk::pid(), snapshot), 0, "process budget sample");
        check(snapshot.domain_id && snapshot.usage.pages <= snapshot.limits.pages, "process budget scope");
    };
    sample(before);
    const auto fill = before.limits.pages - before.usage.pages;
    check(fill && fill <= 256, "process budget spare count");
    auto map = ed::make_request(op::page_map, clone.binding, clone.token);
    map.value = 3;
    for (u64 index = 0; index < fill; ++index) {
        map.address = 0x53000000 + 4096 * index;
        expect(map, result::ok, "process budget fill");
    }
    sample(full);
    check(full.usage.pages == full.limits.pages, "process budget saturation");
    expect(clone, result::resources, "process clone budget denial");
    sample(refused);
    check(!memcmp(&full.usage, &refused.usage, sizeof(full.usage)), "process denied without charge");
    auto remove = ed::make_request(op::page_remove, clone.binding, clone.token);
    for (u64 index = 0; index < fill; ++index) {
        remove.address = 0x53000000 + 4096 * index;
        expect(remove, result::ok, "process budget release");
    }
    sample(restored);
    check(!memcmp(&before.usage, &restored.usage, sizeof(before.usage)), "process budget restored");
    live_vm_record("F13_PROCESS_BUDGET", {static_cast<i64>(before.usage.pages),
        static_cast<i64>(full.usage.pages), static_cast<i64>(refused.usage.pages),
        static_cast<i64>(restored.usage.pages)});
}
static u64 reserve(u64 broker, u64 parent_binding, u32 send, u32 response) {
    check_profile();
    const i64 pid = sdk::syscall(sys_process_create, 0, 0, 0);
    check(pid > 0, "process child reserve");
    auto bind = ed::make_request(op::bind);
    bind.target_pid = pid;
    bind.broker_pid = broker;
    bind.timeout_ns = 10000000000ull;
    bind.flags = ed::bind_process_child;
    bind.length = 1;
    expect(bind, result::shape, "process child rejects context count");
    bind.length = 0;
    bind.flags = 3;
    expect(bind, result::shape, "process child rejects flag combination");
    bind.flags = ed::bind_process_child;
    const i64 with_stdio = sdk::syscall(sys_process_create, 2, 0, 0);
    check(with_stdio > 0, "process nonempty child");
    bind.target_pid = with_stdio;
    expect(bind, result::state, "process rejects inherited stdio");
    check_value(sdk::syscall(sys_process_abort, with_stdio), 0, "process nonempty abort");
    bind.target_pid = pid;
    const i64 child = ed::invoke(bind);
    check(child > 0, "process child bind");
    auto foreign = ed::make_request(op::process_clone, parent_binding, 1);
    foreign.value = child;
    expect(foreign, result::denied, "process controller cannot clone");
    pipe_send(send, child);
    pipe_send(send, pid);
    check_value(pipe_read(response), 2, "process child confirmation");
    check_value(sdk::syscall(sys_process_start, pid, 0), process_error_state, "process direct start");
    check_value(sdk::syscall(sys_process_map, pid, 0), process_error_state, "process direct map");
    check_value(sdk::syscall(sys_process_stdio, pid, 1, 1), process_error_state, "process direct stdio");
    check_value(sdk::syscall(sys_process_tls, pid, 0), process_error_state, "process direct TLS");
    return pid;
}
static void check_other_broker(u32 send, u32 response) {
    pipe_handles command{}, reply{};
    check_value(sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&command)), 0, "process other input");
    check_value(sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&reply)), 0, "process other output");
    sdk::spawn_options options{};
    options.stdio[0] = command.read_token;
    options.stdio[1] = reply.write_token;
    const char* args[] = {"domain_probe", "broker", "foreign_probe"};
    const auto other = sdk::spawn_file_options("/bin/domain_probe", 3, args, options);
    const auto reserve_pid = sdk::syscall(sys_process_create, 0, 0, 0);
    check(other > 0 && reserve_pid > 0, "process other broker");
    auto bind = ed::make_request(op::bind);
    bind.target_pid = reserve_pid;
    bind.broker_pid = other;
    bind.timeout_ns = 10000000000ull;
    bind.flags = ed::bind_process_child;
    const auto foreign = ed::invoke(bind);
    check(foreign > 0, "process foreign bind");
    pipe_send(command.write_token, foreign);
    check_value(pipe_read(reply.read_token), 1, "process foreign confirmation");
    pipe_send(send, foreign);
    check_value(pipe_read(response), 5, "process foreign rejected");
    expect(ed::make_request(op::revoke, foreign), result::ok, "process foreign binding retained");
    pipe_send(command.write_token, 0);
    process_status status{};
    check(sdk::wait(other, status) == 0 && status.outcome == process_outcome::exited && !status.code,
          "process other broker exit");
    const u32 tokens[] = {command.read_token, command.write_token, reply.read_token, reply.write_token};
    for (auto token : tokens) check_value(sdk::syscall(sys_pipe_close, token), 0, "process other pipe close");
}
static void controller(u64 child_pid, u32 send, u32 response, const char* mode) {
    if (!strcmp(mode, "process_normal")) check_other_broker(send, response);
    const auto message = pipe_read(response);
    if (!strcmp(mode, "process_abort")) {
        check_value(message, 4, "process abort stage");
        check_value(sdk::syscall(sys_process_abort, child_pid), 0, "process abort child");
    } else {
        check_value(message, child_pid, "process publication");
        process_status status{};
        check_value(sdk::syscall(sys_process_wait, child_pid, reinterpret_cast<u64>(&status),
                                 process_wait_nonblocking), process_error_denied, "controller wait ownership");
    }
    pipe_send(send, 3);
}
static int broker(u64 binding, const char* mode) {
    const auto child = fd_read(0);
    const auto pid = fd_read(0);
    expect(ed::make_request(op::confirm, child), result::ok, "process child confirm");
    ack(2);
    auto start = receive(binding, 340);
    auto pointer = ed::make_request(op::thread_pointer, binding, start.token);
    pointer.address = start.arguments[0];
    expect(pointer, result::ok, "process FS");
    complete(start, 0);
    const auto source = receive(binding, 341);
    auto clone = ed::make_request(op::process_clone, binding, source.token);
    clone.value = child;
    auto wrong = clone;
    if (!strcmp(mode, "process_normal")) {
        wrong.value = fd_read(0);
        expect(wrong, result::denied, "process different broker");
        ack(5);
        wrong = clone;
    }
    wrong.token = start.token;
    expect(wrong, result::stale, "process stale token");
    wrong = clone;
    wrong.value = binding;
    expect(wrong, result::state, "process self destination");
    wrong.value = ~u64{0};
    expect(wrong, result::stale, "process stale destination");
    wrong = clone;
    wrong.buffer = 1;
    expect(wrong, result::shape, "process extra clone field");
    // A reserved context and a live shared mapping must each prevent a
    // snapshot before it can charge or copy any page.
    ed::context_seed seed{1, sizeof(seed), 0, 0x50001000, start.arguments[0], 0};
    auto stack = ed::make_request(op::page_map, binding, source.token);
    stack.address = 0x50000000;
    stack.value = 3;
    expect(stack, result::ok, "process peer stack");
    auto prepare = ed::make_request(op::context_prepare, binding, source.token);
    prepare.buffer = reinterpret_cast<u64>(&seed);
    prepare.length = sizeof(seed);
    const auto tid = ed::invoke(prepare);
    check(tid > 0, "process prepare peer");
    expect(clone, result::state, "process rejects prepared peer");
    auto abort = ed::make_request(op::context_abort, binding, source.token);
    abort.value = tid;
    expect(abort, result::ok, "process remove peer");
    constexpr u64 shared = 0x52000000;
    auto backing = ed::make_request(op::backing_create, binding, source.token);
    backing.address = shared_pages::source;
    expect(backing, result::ok, "process backing");
    auto view = ed::make_request(op::page_share, binding, source.token);
    view.address = shared;
    view.buffer = backing.address;
    view.value = 1;
    expect(view, result::ok, "process shared view");
    expect(clone, result::state, "process rejects shared view");
    auto remove = ed::make_request(op::page_remove, binding, source.token);
    remove.address = shared;
    expect(remove, result::ok, "process unshare");
    backing.action = op::backing_release;
    backing.token = 0;
    expect(backing, result::ok, "process release backing");
    // A hidden private page must survive the copy with its original content
    // and access protection.
    u32 hidden_word = 777;
    auto hidden = ed::make_request(op::page_map, binding, source.token);
    hidden.address = shared;
    hidden.flags = ed::map_initial_none;
    hidden.buffer = reinterpret_cast<u64>(&hidden_word);
    hidden.length = sizeof(hidden_word);
    expect(hidden, result::ok, "process hidden page");
    if (!strcmp(mode, "process_budget")) test_budget(clone);
    expect(clone, result::again, "process first batch");
    expect(ed::make_request(op::complete, binding, source.token), result::state, "process freeze return");
    expect(remove, result::state, "process freeze memory");
    if (!strcmp(mode, "process_abort") || !strcmp(mode, "process_revoke")) {
        if (!strcmp(mode, "process_abort")) {
            ack(4);
            check_value(fd_read(0), 3, "process controller aborted");
        } else {
            expect(ed::make_request(op::revoke, child), result::ok, "process revoke child");
        }
        expect(clone, result::stale, "process no continuation after abort");
        complete(source, 0, true);
        live_vm_record("F13_PROCESS_ROLLBACK", {1});
        return 0;
    }
    if (!strcmp(mode, "process_broker_exit")) {
        live_vm_record("F13_PROCESS_ROLLBACK", {2});
        return 0;
    }
    if (!strcmp(mode, "process_parent_revoke") || !strcmp(mode, "process_timeout")) {
        if (!strcmp(mode, "process_parent_revoke")) {
            expect(ed::make_request(op::revoke, binding), result::ok, "process revoke parent");
        } else {
            while (now() <= source.deadline_ns) sdk::yield();
        }
        expect(clone, result::stale, "process expired source");
        expect(ed::make_request(op::revoke, child), result::stale, "process retired staged child");
        live_vm_record("F13_PROCESS_ROLLBACK", {3});
        return 0;
    }
    u32 calls = 1;
    i64 published;
    do {
        check(++calls < 65536, "process copy bound");
        published = ed::invoke(clone);
    } while (published == static_cast<i64>(result::again));
    check_value(published, pid, "process published identity");
    expect(clone, result::state, "process publish once");
    ack(pid);
    check_value(fd_read(0), 3, "process ownership acknowledged");
    auto spawned = receive(child, 342);
    check(spawned.target_pid == pid && spawned.target_pid != source.target_pid &&
          spawned.target_tid != source.target_tid && spawned.arguments[0] == 222, "process child state");
    // A clone supports broker-managed waits, but never additional threads.
    prepare.binding = child;
    prepare.token = spawned.token;
    expect(prepare, result::state, "child remains single context");
    if (!strcmp(mode, "process_normal")) spawned = check_child_waits(spawned, start.arguments[0]);
    process_status status{};
    auto wait = ed::make_request(op::process_wait, binding, source.token);
    wait.target_pid = pid;
    wait.buffer = reinterpret_cast<u64>(&status);
    wait.length = sizeof(status);
    expect(wait, result::again, "process wait pending");
    wrong = wait;
    wrong.target_pid = source.target_pid;
    expect(wrong, result::denied, "process wait not a child");
    wrong = wait;
    wrong.length--;
    expect(wrong, result::shape, "process wait size");
    auto read = ed::make_request(op::copy, child, spawned.token);
    read.address = shared;
    read.buffer = reinterpret_cast<u64>(&hidden_word);
    read.length = sizeof(hidden_word);
    expect(read, result::address, "process hidden permission");
    const bool fault = !strcmp(mode, "process_fault");
    const bool killed = !strcmp(mode, "process_kill");
    if (!fault) {
        auto reveal = ed::make_request(op::page_protect, child, spawned.token);
        reveal.address = shared;
        reveal.value = 1;
        expect(reveal, result::ok, "process reveal private page");
        hidden_word = 0;
        check(ed::invoke(read) == 4 && hidden_word == 777, "process hidden content");
        read.binding = binding;
        read.token = source.token;
        expect(read, result::address, "process parent still hidden");
    }
    complete(source, pid);
    auto parent = receive(binding, 343);
    check(parent.arguments[0] == pid && parent.arguments[1] == 111, "process parent state");
    expect(wait, result::stale, "process old wait token");
    wait.token = parent.token;
    if (killed) {
        expect(ed::make_request(op::revoke, child), result::ok, "process terminate child");
    } else {
        complete(spawned, fault);
        if (!fault) {
            const auto exiting = receive(child, 60);
            check_value(exiting.arguments[0], 37, "process child exit code");
            complete(exiting, 37, true);
        }
    }
    wrong = wait;
    wrong.buffer = 1;
    const auto deadline = now() + 3000000000ull;
    i64 ready;
    while ((ready = ed::invoke(wrong)) == static_cast<i64>(result::again)) {
        check(now() < deadline, "process wait ready");
        sdk::yield();
    }
    check_value(ready, -3, "process wait invalid output");
    wrong.buffer = 0x1000;
    expect(wrong, result::address, "process wait unmapped output");
    expect(wait, result::ok, "process wait consume");
    check(status.version == 1 && status.pid == pid, "process status identity");
    check(fault ? status.outcome == process_outcome::faulted && status.vector == 14 &&
                  status.address == shared && status.instruction >= 0x40000000 && status.instruction < 0x40001000 :
          killed ? status.outcome == process_outcome::killed && status.code == -9 :
                   status.outcome == process_outcome::exited && status.code == 37, "process status outcome");
    expect(wait, result::denied, "process wait once");
    live_vm_record("F13_PROCESS_STATUS", {static_cast<i64>(source.target_pid), published, calls,
        static_cast<i64>(status.outcome), status.code, static_cast<i64>(status.vector), static_cast<i64>(status.address)});
    complete(parent, 37);
    auto done = receive(binding, 60);
    check_value(done.arguments[0], 0, "process parent exit code");
    complete(done, 0, true);
    return 0;
}
}
