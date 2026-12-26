// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "src/kernel/core/anonymous_reservations.hpp"
#include "src/ports/glibc/sysdeps/xos/xos/vm.h"
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdio>

static_assert(sizeof(xos_vm_capacity_info) == sizeof(xos::vm_capacity_info));
static_assert(offsetof(xos_vm_capacity_info, anonymous_limit) == offsetof(xos::vm_capacity_info, anonymous_limit));
static_assert(offsetof(xos_vm_capacity_info, arena_begin) == offsetof(xos::vm_capacity_info, arena_begin));
static_assert(offsetof(xos_vm_capacity_info, anonymous_reserved_bytes) == offsetof(xos::vm_capacity_info, anonymous_reserved_bytes));
static_assert(offsetof(xos_vm_capacity_info, reserved) == offsetof(xos::vm_capacity_info, reserved));

using namespace xos;
namespace {
constexpr u64 base = anonymous_vm::arena_begin, page = vma::page;
anonymous_vm::reservations state;
vma::map before;
bool equal(const vma::area& a, const vma::area& b) {
    return a.begin == b.begin && a.end == b.end && a.owner == b.owner && a.type == b.type &&
           a.protection == b.protection && a.committed == b.committed &&
           a.demand_zero == b.demand_zero && a.pager_resident == b.pager_resident;
}
void unchanged() {
    assert(state.areas().size() == before.size());
    for (u32 i = 0; i < before.size(); ++i) assert(equal(state.areas().at(i), before.at(i)));
}
void budgets_and_preflight() {
    state.clear();
    for (u32 i = 0; i < vma::anonymous_limit; ++i)
        assert(state.reserve(base + i * 4 * page, 3 * page, page, true) > 0);
    for (u32 i = 0; i < vma::other_limit; ++i) {
        const u64 address = vma::user_begin + i * 2 * page;
        assert(!state.areas().insert({address, address + page, i + 1, vma::kind::image, 5, true}));
    }
    before = state.areas();
    assert(state.reserve(base + vma::anonymous_limit * 4 * page, page, page, true) == -4); unchanged();
    assert(state.unmap(base + page, page) == -4); unchanged();
    assert(state.check_pages(base + page, page, 2, 3) == -4); unchanged();
    assert(state.stage_pages(base + page, page, 2, 3) == -4); unchanged();
    const u64 other = vma::user_begin + vma::other_limit * 2 * page;
    assert(state.areas().insert({other, other + page, 99999, vma::kind::stack}) == -4); unchanged();
    // Changing a whole interval at capacity fits without needing an extra slot.
    assert(!state.check_pages(base, 3 * page, 2, 3)); unchanged();
    assert(!state.stage_pages(base, 3 * page, 2, 3));
    before = state.areas();
    assert(state.check_pages(base + page, page, 3, 0) == -4); unchanged();
    assert(!state.check_pages(base, 3 * page, 3, 0)); unchanged();
    assert(!state.stage_pages(base, 3 * page, 3, 0));
    assert(state.count() == vma::anonymous_limit);
    assert(state.capacity_info().anonymous_committed_bytes == 3 * page);
    assert(!state.stage_pages(base, 3 * page, 4, 0));
    // Joining two equal neighbours consumes no extra slot even at full capacity.
    assert(state.reserve(base + 3 * page, page, page, true) > 0);
    assert(state.count() == vma::anonymous_limit - 1);
    assert(!state.unmap(base + page, page));
    assert(state.count() == vma::anonymous_limit);
    state.clear();
    assert(state.reserve(base, 5 * page, page, true) > 0);
    assert(!state.stage_pages(base + page, 3 * page, 2, 3));
    assert(!state.stage_pages(base + page, 3 * page, 3, 0));
    auto info = state.capacity_info();
    assert(info.anonymous_used == 3 && info.anonymous_reserved_bytes == 5 * page);
    assert(info.anonymous_committed_bytes == 3 * page);
    assert(!state.stage_pages(base + page, 3 * page, 4, 0));
    assert(state.count() == 1 && state.capacity_info().anonymous_committed_bytes == 0);
    assert(!state.areas().insert({base + 8 * page, base + 9 * page, 42, vma::kind::shared, 1, true}));
    before = state.areas();
    assert(!state.check_pages(base, 5 * page, 2, 1)); unchanged();
    // Another owner may retire or add a disjoint mapping after the preflight.
    state.areas().erase_owner(vma::kind::shared, 42);
    assert(!state.areas().insert({base + 10 * page, base + 11 * page, 43, vma::kind::device, 3, true}));
    assert(!state.capacity_info().anonymous_committed_bytes);
    assert(!state.stage_pages(base, 5 * page, 2, 1));
    assert(!state.areas().find(base + 8 * page).end);
    assert(equal(state.areas().find(base + 10 * page),
                 {base + 10 * page, base + 11 * page, 43, vma::kind::device, 3, true}));
    info = state.capacity_info();
    assert(info.anonymous_committed_bytes == 5 * page && info.other_used == 1);
    assert(info.other_reserved_bytes == page && info.other_committed_bytes == page);
    assert(state.reserve(base + 9 * page, page, page, true) > 0);
    before = state.areas();
    assert(state.check_pages(base + 9 * page, 2 * page, 2, 3) == vm_error_unmapped); unchanged();
    assert(state.stage_pages(base + 9 * page, 2 * page, 2, 3) == vm_error_unmapped); unchanged();
    assert(info.anonymous_limit == vma::anonymous_limit && info.other_limit == vma::other_limit);
    assert(info.map_storage_bytes == sizeof(vma::map) && info.maximum_page_batch == anonymous_vm::max_page_batch);
}

struct cell { bool mapped = false, foreign = false, committed = false; u8 protection = 0; };
constexpr u32 cells = 256;
using model = std::array<cell, cells>;
bool same(cell a, cell b) {
    return a.mapped == b.mapped && a.foreign == b.foreign && a.committed == b.committed && a.protection == b.protection;
}
u32 fragments(const model& values, bool foreign) {
    u32 result = 0;
    for (u32 i = 0; i < cells; ++i)
        if (values[i].mapped && values[i].foreign == foreign && (!i || !same(values[i - 1], values[i]))) ++result;
    return result;
}
u64 expected_gap(const model& values, u32 length, u32 alignment, u64 hint) {
    auto free = [&](u64 address) {
        if (address < base || address >= base + cells * page || address % (alignment * page) ||
            length * page > base + cells * page - address) return false;
        const u32 index = static_cast<u32>((address - base) / page);
        for (u32 i = 0; i < length; ++i) if (values[index + i].mapped) return false;
        return true;
    };
    if (hint >= base && hint < base + cells * page) {
        while (hint % (alignment * page)) ++hint;
        if (free(hint)) return hint;
    }
    for (u32 i = 0; i < cells; ++i) if (free(base + i * page)) return base + i * page;
    return 0;
}
void compare(const model& values) {
    u64 reserved = 0, committed = 0;
    for (u32 i = 0; i < cells; ++i) {
        const auto actual = state.areas().find(base + i * page);
        assert((actual.end != 0) == values[i].mapped);
        if (!values[i].mapped) continue;
        assert(actual.type == (values[i].foreign ? vma::kind::shared : vma::kind::anonymous));
        assert(actual.owner == (values[i].foreign ? 17u : 0u));
        assert(actual.committed == values[i].committed && actual.protection == values[i].protection);
        if (!values[i].foreign) { reserved += page; if (values[i].committed) committed += page; }
    }
    const auto info = state.capacity_info();
    assert(info.anonymous_used == fragments(values, false) && info.other_used == fragments(values, true));
    assert(info.anonymous_reserved_bytes == reserved && info.anonymous_committed_bytes == committed);
}
void differential() {
    state.clear();
    model values{};
    for (u32 start : {40u, 120u, 232u}) {
        assert(!state.areas().insert({base + start * page, base + (start + 3) * page, 17, vma::kind::shared, 1, true}));
        for (u32 i = start; i < start + 3; ++i) values[i] = {true, true, true, 1};
    }
    u32 rng = 0x7a69821u;
    auto random = [&]() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; };
    for (u32 iteration = 0; iteration < 24000; ++iteration) {
        const u32 start = random() % (cells - 16), length = 1 + random() % 16;
        const u32 operation = random() % 5;
        const u64 address = base + start * page;
        model proposed = values;
        i64 expected = 0;
        if (operation == 0) {
            for (u32 i = start; i < start + length; ++i) {
                if (values[i].mapped) expected = -7;
                proposed[i] = {true, false, false, 0};
            }
        } else if (operation == 1) {
            for (u32 i = start; i < start + length; ++i) {
                if (values[i].foreign) expected = -4;
                proposed[i] = {};
            }
        } else {
            for (u32 i = start; i < start + length; ++i) {
                if (!values[i].mapped || values[i].foreign) expected = -6;
                if (operation == 2) { proposed[i].committed = true; proposed[i].protection = 3; }
                if (operation == 3) proposed[i].protection = 0;
                if (operation == 4) { proposed[i].committed = false; proposed[i].protection = 0; }
            }
        }
        if (!expected && (fragments(proposed, false) > vma::anonymous_limit ||
                          fragments(proposed, true) > vma::other_limit)) expected = -4;
        before = state.areas();
        const u32 protection = operation == 2 ? 3 : 0;
        if (operation >= 2) {
            assert(state.check_pages(address, length * page, operation, protection) == expected);
            unchanged();
        }
        const i64 actual = operation == 0 ? state.reserve(address, length * page, page, true) :
                           operation == 1 ? state.unmap(address, length * page) :
                           state.stage_pages(address, length * page, operation, protection);
        assert(actual == (operation == 0 && !expected ? static_cast<i64>(address) : expected));
        if (expected) unchanged(); else values = proposed;
        compare(values);
        const u32 wanted = 1 + random() % 16, alignment = 1u << (random() % 6);
        const u64 hint = random() % 3 ? base + (random() % cells) * page : 0;
        assert(state.areas().find_gap(base, base + cells * page, wanted * page, alignment * page, hint) ==
               expected_gap(values, wanted, alignment, hint));
    }
}
void bounds() {
    state.clear(); auto& map = state.areas();
    assert(map.find_gap(vma::user_end - page, vma::user_end, page, page) == vma::user_end - page);
    assert(!map.find_gap(vma::user_end - page, vma::user_end, 2 * page, page));
    assert(!map.find_gap(vma::user_end - page, ~u64{0}, page, page));
    assert(!map.find_gap(base, base + 10 * page, page, 3 * page));
    assert(!map.find_gap(base, base, page, page));
    assert(!map.find_gap(base, base + 10 * page, ~u64{0} - page + 1, page));
    assert(map.find_gap(base, base + 10 * page, 2 * page, 2 * page, base + 9 * page) == base);
    assert(map.find_gap(base + page, base + 8 * page, 2 * page, 4 * page) == base + 4 * page);
    assert(!map.insert({base - page, base + 2 * page, 1, vma::kind::shared, 1, true}));
    assert(!map.insert({base + 7 * page, base + 12 * page, 2, vma::kind::device, 3, true}));
    assert(map.find_gap(base, base + 10 * page, 5 * page, page) == base + 2 * page);
    assert(!map.find_gap(base, base + 10 * page, 6 * page, page));
    const u64 pager = vma::user_end - 2 * page;
    assert(!map.insert({pager, vma::user_end, 89, vma::kind::pager}));
    assert(!map.find(pager - 1).end && !map.find(vma::user_end).end);
    assert(!map.overlaps_kind(pager - page, pager, vma::kind::pager));
    assert(map.overlaps_kind(pager + page, vma::user_end, vma::kind::pager));
    assert(!map.set_pager_resident(pager - 1, 89, 1));
    assert(!map.set_pager_resident(pager + page, 90, 1));
    assert(!map.set_pager_resident(pager + page, 89, 3));
    assert(map.set_pager_resident(pager + page, 89, 2));
    assert(map.find(pager).pager_resident == 2);
    const vm_request old_info{1, sizeof(vm_request), 0, 0, 0, 0, 0, 0, 0, 0, 0};
    assert(!state.apply(old_info, false));
}

void bulk_compaction() {
    state.clear();
    auto& map = state.areas();
    const vma::area left{base, base + 3 * page, 0, vma::kind::anonymous, 3, true};
    const vma::area center{base + 4 * page, base + 6 * page, 0, vma::kind::anonymous};
    const vma::area right{base + 6 * page, base + 10 * page, 0, vma::kind::anonymous, 1, true};
    const vma::area pager{base + 12 * page, base + 13 * page, 89, vma::kind::pager};
    for (const auto& area : {left, center, right, pager}) assert(!map.insert(area));
    assert(map.set_pager_resident(pager.begin, pager.owner, 1));
    const auto pager_before = map.find(pager.begin);
    before = map;
    assert(map.erase(base + page, 12 * page, vma::kind::anonymous) == -4);
    unchanged();
    assert(!map.erase(base + page, 6 * page, vma::kind::anonymous));
    assert(map.size() == 3 && map.at(0).end == base + page && map.at(1).begin == base + 7 * page);
    assert(map.at(1).protection == right.protection && equal(map.at(2), pager_before));
    assert(!map.erase(base + 8 * page, page, vma::kind::anonymous));
    assert(map.size() == 4 && map.at(1).end == base + 8 * page && map.at(2).begin == base + 9 * page);
    assert(equal(map.at(3), pager_before));
    map.erase_owner(vma::kind::anonymous, 0);
    assert(map.size() == 1 && equal(map.at(0), pager_before));

    for (u32 i = 0; i < 4; ++i) {
        const u64 address = base + i * page;
        assert(!map.insert({address, address + page, 7 + i % 2, vma::kind::stack, 3, true}));
    }
    map.rekey(vma::kind::stack, 7, 8);
    assert(map.size() == 2 && map.at(0).owner == 8 && map.at(0).begin == base &&
           map.at(0).end == base + 4 * page && equal(map.at(1), pager_before));
}
}
int main() {
    budgets_and_preflight(); differential(); bounds(); bulk_compaction();
    std::printf("PASS VMA capacity anon=%u other=%u: exact budgets, read-only preflight, live owner preservation, "
                "hidden commitment, bounds and 24000 interval/gap differential operations\n",
                vma::anonymous_limit, vma::other_limit);
}
