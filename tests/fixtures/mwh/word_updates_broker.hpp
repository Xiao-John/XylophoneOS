// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

static void check_update_profile() {
    ed::information_updates profile{};
    check(ed::available_updates(profile), "update ABI");
    auto query = ed::make_request(ed::operation::query_updates);
    check(ed::invoke(query, reinterpret_cast<u8*>(&profile) + 8) == static_cast<i64>(ed::result::address),
          "update query alignment");
    query.flags = 1;
    check(ed::invoke(query, &profile) == static_cast<i64>(ed::result::shape), "update query flags");
    ed::information_deadlines previous{};
    check(ed::available_deadlines(previous), "deadline ABI preserved");
}

static ed::request update_request(u64 binding, u64 token, const ed::update_seed& seed) {
    auto request = ed::make_request(ed::operation::word_update_wake, binding, token);
    request.buffer = reinterpret_cast<u64>(&seed);
    request.length = sizeof(seed);
    return request;
}

static void check_word_update(u64 binding, u64 token, u64 stale, u64 second, bool interrupted) {
    constexpr u64 first = 0x50030000;
    constexpr auto shape = static_cast<i64>(ed::result::shape);
    constexpr auto address = static_cast<i64>(ed::result::address);
    ed::update_seed seed{1, sizeof(seed), 0, first, second, 7, 11, 1, 1};
    auto request = update_request(binding, token, seed);
    check(ed::invoke(update_request(binding, stale, seed)) == static_cast<i64>(ed::result::stale),
          "update consumed park token");
    check(ed::invoke(request, &seed) == shape, "update requires null output");
    ++request.length;
    check(ed::invoke(request) == shape, "update length");
    --request.length;
    ++request.buffer;
    check(ed::invoke(request) == address, "update buffer alignment");
    --request.buffer;
    seed.reserved = 1;
    check(ed::invoke(request) == shape, "update seed reserved");
    seed.reserved = 0;
    seed.first = 0x1000;
    check(ed::invoke(request) == address, "unmapped first queue");
    seed.first = first;
    ++seed.second;
    check(ed::invoke(request) == address, "unaligned second queue");
    --seed.second;
    seed.expected = 6;
    check(ed::invoke(request) == static_cast<i64>(ed::result::again), "stale comparison");
    auto load = ed::make_request(ed::operation::word_atomic, binding, token);
    load.address = second;
    check(ed::invoke(load) == 7, "no partial write");
    seed.expected = 7;
    seed.first_count = seed.second_count = 0;
    check(ed::invoke(request) == 0 && ed::invoke(load) == 11, "zero bounds update only");
    seed.first_count = 1;
    seed.second_count = 0xffffffffu;
    seed.expected = 11;
    seed.desired = 0xffffffffu;
    check_value(ed::invoke(request), interrupted ? 1 : 2, "update claims surviving queues");
    check(ed::invoke(load) == 4294967295ll, "updated word visible");
    seed.expected = seed.desired;
    check(ed::invoke(request) == 0, "update never duplicates a claim");
}
