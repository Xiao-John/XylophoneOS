// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/vm.hpp>

namespace shared_pages {
using op = ed::operation;
using result = ed::result;
constexpr u64 source = vm_arena_begin + 0x80000000;
constexpr u64 first = 0x52000000, second = first + 4096, readonly = second + 4096, replacement = readonly + 4096;

static ed::request request(op action, u64 binding, u64 token, u64 address, u64 value = 0, u32 flags = 0) {
    auto r = ed::make_request(action, binding, token);
    r.address = address;
    r.value = value;
    r.flags = flags;
    if (action == op::page_share) r.buffer = source;
    return r;
}

static void expect(const ed::request& r, result expected, const char* label) {
    check_value(ed::invoke(r), static_cast<i64>(expected), label);
}

static void controller(u64 binding) {
    // The outer controller already queried the original v1 through v3 SDKs.
    ed::information_frames frames{};
    ed::information_interrupts interrupts{};
    ed::information_deadlines deadlines{};
    ed::information_updates updates{};
    ed::information_shared_pages profile{};
    check(ed::available_frames(frames) && ed::available_interrupts(interrupts) &&
          ed::available_deadlines(deadlines) && ed::available_updates(updates), "shared previous profiles");
    check(ed::available_shared_pages(profile), "shared SDK discovery");
    const auto& header = profile.base.base.base.base.base.base.base;
    live_vm_record("F14_SHARED_PROFILE", {header.version, header.size, header.features,
                                          profile.page_bytes, profile.view_flags});
    auto query = ed::make_request(op::query_shared_pages);
    check(ed::invoke(query, reinterpret_cast<u8*>(&profile) + 8) == static_cast<i64>(result::address),
          "shared query alignment");
    query.flags = 1;
    profile.reserved = 123;
    check(ed::invoke(query, &profile) == static_cast<i64>(result::shape) && profile.reserved == 123,
          "shared query unchanged on error");
    expect(request(op::backing_create, binding, 1, source), result::denied, "controller create denied");
    expect(request(op::page_share, binding, 1, first, 1), result::denied, "controller share denied");
}

static void zero_source(volatile u32* words) {
    for (u32 i = 0; i < 1024; ++i) check(!words[i], "shared source zero fill");
}

static int broker(u64 binding, const char* mode) {
    const u32 action = !strcmp(mode, "shared_pages_write_fault") ? 1 :
                       !strcmp(mode, "shared_pages_none_fault") ? 2 :
                       !strcmp(mode, "shared_pages_exec_fault") ? 3 :
                       !strcmp(mode, "shared_pages_revoke") ? 4 : 0;
    auto* words = reinterpret_cast<volatile u32*>(source);
    const auto release = request(op::backing_release, binding, 0, source);
    u64 token = 0;
    auto receive = [&](u64 number) {
        ed::event event{};
        const auto r = ed::make_request(op::receive, binding);
        const u64 deadline = now() + 4000000000ull;
        i64 received;
        while ((received = ed::invoke(r, &event)) == static_cast<i64>(result::again)) {
            check(now() < deadline, "shared event deadline");
            sdk::yield();
        }
        if (!number) {
            check_value(received, static_cast<i64>(result::stale), "shared retired binding");
        } else {
            check(!received && event.binding == binding && event.number == number && event.token &&
                  event.token != token && event.target_pid, "shared event sequence");
            token = event.token;
        }
        return event;
    };
    auto resume = [&](u64 value) {
        auto r = ed::make_request(op::complete, binding, token);
        r.value = value;
        expect(r, result::ok, "shared resume");
    };
    auto share = [&](u64 address, u64 access, u32 flags, result expected) {
        expect(request(op::page_share, binding, token, address, access, flags), expected, "shared install");
    };
    auto protect = [&](u64 address, u64 access, result expected) {
        expect(request(op::page_protect, binding, token, address, access), expected, "shared protect");
    };
    auto copy_word = [&](u64 address, bool write, i64 expected) {
        u32 word = 0;
        auto r = request(op::copy, binding, token, address);
        r.buffer = reinterpret_cast<u64>(&word);
        r.length = sizeof(word);
        r.flags = write ? ed::copy_write : 0;
        check_value(ed::invoke(r), expected, "shared access");
        return word;
    };

    const auto initial = receive(300);
    // Use the future view's slot for a private page. Never publish an
    // accessible translation before the broker explicitly grants read.
    auto hidden = request(op::page_map, binding, token, first);
    expect(hidden, result::shape, "legacy map requires access");
    hidden.flags = 2;
    expect(hidden, result::shape, "unknown map flag");
    hidden.flags = ed::map_initial_none;
    hidden.value = 1;
    expect(hidden, result::shape, "initial NONE rejects read");
    hidden.value = 0;
    u32 seed = 12345;
    hidden.buffer = reinterpret_cast<u64>(&seed);
    hidden.length = sizeof(seed);
    expect(hidden, result::ok, "initial NONE");
    expect(hidden, result::state, "initial NONE occupies the slot");
    copy_word(first, false, -3);
    copy_word(first, true, -3);
    protect(first, 1, result::ok);
    const auto preserved = copy_word(first, false, 4);
    const auto tail = copy_word(first + 4092, false, 4);
    check(preserved == seed && !tail, "initial NONE contents and zero tail");
    expect(request(op::page_remove, binding, token, first), result::ok, "release private page");
    live_vm_record("F14_SHARED_INITIAL_NONE", {preserved, tail});
    const auto create = request(op::backing_create, binding, token, source);
    expect(request(op::backing_create, binding, token, source + 1), result::address, "source alignment");
    expect(request(op::backing_create, binding, token, first), result::address, "source range");
    expect(request(op::backing_create, binding, token + 1, source), result::stale, "source bad token");
    share(first, 1, 0, result::address);
    expect(create, result::ok, "create shared backing");
    zero_source(words);
    words[0] = 111;
    expect(create, result::state, "source occupied");
    expect(request(op::backing_release, binding, 0, source + 1), result::address, "release alignment");
    check(ed::invoke(release, &token) == static_cast<i64>(result::shape), "release extra output");
    expect(request(op::backing_release, binding, token, source), result::shape, "release extra token");
    expect(request(op::backing_release, binding + 1, 0, source), result::denied, "release binding");
    check_value(sdk::vm_change(vm_operation::protect, source, 4096, vm_protection::read),
                vm_error_denied, "dedicated source protect");
    check_value(sdk::vm_change(vm_operation::unmap, source, 4096),
                vm_error_denied, "dedicated source unmap");
    auto bad = request(op::page_share, binding, token, first, 1);
    ++bad.buffer;
    expect(bad, result::address, "unaligned source");
    share(first + 1, 1, 0, result::address);
    share(source, 1, 0, result::address);
    share(first, 1, 2, result::shape);
    share(first, 7, 0, result::shape);
    share(first, 5, ed::share_writable, result::denied);
    share(first, 3, 0, result::denied);
    share(first, 3, ed::share_writable, result::ok);
    share(first, 1, 0, result::state);
    share(second, 0, ed::share_writable, result::ok);
    share(readonly, 1, 0, result::ok);
    protect(first, 5, result::denied);
    protect(readonly, 0, result::ok);
    protect(readonly, 1, result::ok);
    protect(readonly, 3, result::denied);
    copy_word(readonly, true, -3);
    copy_word(second, false, -3);
    protect(second, 1, result::ok);
    check(copy_word(second, false, 4) == 111, "shared read-only view");
    copy_word(second, true, -3);
    protect(second, 3, result::ok);
    copy_word(second, true, 4);
    check(!words[0], "shared target copyout");
    words[0] = 111;
    resume(0);

    const auto aliases = receive(301);
    check(aliases.target_pid == initial.target_pid && aliases.arguments[0] == 222 && aliases.arguments[1] == 333 &&
          words[0] == 222 && words[1023] == 333, "direct target and broker aliases");
    live_vm_record("F14_SHARED_ALIASES", {static_cast<i64>(aliases.target_pid), words[0], words[1023]});
    expect(request(op::page_share, binding, initial.token, replacement, 1), result::stale, "consumed share token");
    words[0] = 444;
    expect(release, result::ok, "source before views");
    expect(release, result::address, "duplicate release");
    share(replacement, 1, 0, result::address);
    expect(create, result::stale, "consumed create token");
    expect(request(op::backing_create, binding, token, source), result::ok, "recreate shared backing");
    zero_source(words);
    words[0] = 555;
    share(replacement, 3, ed::share_writable, result::ok);
    resume(0);

    const auto rebuilt = receive(302);
    const auto old_word = copy_word(first, false, 4);
    check(rebuilt.target_pid == initial.target_pid && rebuilt.arguments[0] == 888 && rebuilt.arguments[1] == 666 &&
          old_word == 888 && words[0] == 666, "old and new backing isolated");
    live_vm_record("F14_SHARED_REBUILT", {old_word, words[0]});
    live_vm_record("F14_SHARED_ACTION", {action});
    if (action == 4) {
        expect(ed::make_request(op::revoke, binding), result::ok, "revoke with views");
    } else if (action) {
        if (action == 2) protect(first, 0, result::ok);
        resume(action);
    } else {
        auto remove = request(op::page_remove, binding, token, first);
        expect(remove, result::ok, "remove one alias");
        expect(remove, result::address, "already unmapped alias");
        copy_word(first, false, -3);
        share(first, 3, ed::share_writable, result::ok);
        resume(0);
        const auto exited = receive(60);
        check(exited.target_pid == initial.target_pid && !exited.arguments[0] && words[0] == 777,
              "rebound target exit");
        auto complete = ed::make_request(op::complete, binding, token);
        complete.flags = ed::complete_exit;
        expect(complete, result::ok, "shared target exit");
    }
    receive(0);
    expect(request(op::page_share, binding, token, first, 1), result::stale, "retired share");
    const u32 last = words[0];
    check(last == (action ? 666u : 777u), "source survives target retirement");
    expect(release, result::ok, "release retired local backing");
    expect(release, result::address, "retired source removed");
    live_vm_record("F14_SHARED_RELEASE", {last});
    return 0;
}
}
