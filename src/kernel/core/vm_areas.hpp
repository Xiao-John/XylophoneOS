// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/types.hpp>
#include <xos/resource_capacity.h>

namespace xos::vma {
inline constexpr u64 page = 4096;
inline constexpr u64 user_begin = 0x40000000ull, user_end = u64{1} << 47;
inline constexpr u32 anonymous_limit = XOS_VMA_ANONYMOUS_CAPACITY;
inline constexpr u32 other_limit = XOS_VMA_OTHER_CAPACITY, area_limit = anonymous_limit + other_limit;
enum class kind : u8 {
    anonymous, image, heap, stack, tls, startup, guard, shared, device, dma, pager,
    domain_backing, domain_read, domain_write
};
// A view keeps its original write ceiling even while its PTE is hidden.
constexpr bool domain_view(kind type) { return type == kind::domain_read || type == kind::domain_write; }
constexpr bool domain_page(kind type) { return type == kind::domain_backing || domain_view(type); }
enum class demand_zero_update : u8 { clear, preserve, enable };
inline constexpr u8 pager_private_protection = 3;
struct area {
    u64 begin = 0, end = 0, owner = 0;
    kind type = kind::anonymous;
    u8 protection = 0;
    bool committed = false;
    bool demand_zero = false;
    u32 pager_resident = 0;
};
static_assert(sizeof(area) == 32 && __builtin_offsetof(area, pager_resident) == 28);
// A process owns one sorted, nonoverlapping map. Policy chooses owner/type;
// this class never accepts userspace identity, touches PTEs or allocates pages.
// The caller serializes mutations and preflights changes before publishing PTEs.
class map {
    area areas_[area_limit]{};
    u32 count_ = 0;
    // Kernel VM mutations are serialized. One shared staging buffer avoids
    // large kernel-stack temporaries and lets a full map merge before its
    // fragment budget is evaluated. This is not an SMP/reentrant interface.
    inline static area staging_[area_limit + 2]{};
    u32 first_ending_after(u64 address) const {
        // Nonoverlapping intervals sorted by begin also have sorted ends.
        u32 first = 0, last = count_;
        while (first < last) {
            const u32 middle = first + (last - first) / 2;
            if (areas_[middle].end <= address) first = middle + 1;
            else last = middle;
        }
        return first;
    }
    static bool same(const area& a, const area& b) {
        return a.type != kind::pager && a.type == b.type && a.owner == b.owner && a.protection == b.protection &&
            a.committed == b.committed && a.demand_zero == b.demand_zero;
    }
    bool capacity(kind type, u32 extra) const {
        const u32 anon = count(kind::anonymous), other = count_ - anon;
        return extra <= area_limit - count_ && (type == kind::anonymous
            ? extra <= anonymous_limit - anon : extra <= other_limit - other);
    }
    void remove(u32 index) {
        for (u32 i = index; i + 1 < count_; ++i) areas_[i] = areas_[i + 1];
        --count_;
    }
    void merge() {
        u32 kept = 0;
        for (u32 i = 0; i < count_; ++i) {
            const auto& value = areas_[i];
            if (kept && areas_[kept - 1].end == value.begin && same(areas_[kept - 1], value)) {
                areas_[kept - 1].end = value.end;
            } else {
                if (kept != i) areas_[kept] = value;
                ++kept;
            }
        }
        count_ = kept;
    }
public:
    static bool valid(u64 begin, u64 length) {
        return length && !(begin % page) && !(length % page) &&
            begin >= user_begin && begin < user_end && length <= user_end - begin;
    }
    u32 size() const { return count_; }
    area at(u32 index) const { return index < count_ ? areas_[index] : area{}; }
    u32 count(kind type) const { u32 n = 0; for (u32 i = 0; i < count_; ++i) if (areas_[i].type == type) ++n; return n; }
    u64 bytes(kind type) const { u64 n = 0; for (u32 i = 0; i < count_; ++i) if (areas_[i].type == type) n += areas_[i].end - areas_[i].begin; return n; }
    area find(u64 address) const {
        const u32 index = first_ending_after(address);
        return index < count_ && areas_[index].begin <= address ? areas_[index] : area{};
    }
    bool overlaps(u64 begin, u64 end) const {
        const u32 index = first_ending_after(begin);
        return index < count_ && areas_[index].begin < end;
    }
    bool overlaps_kind(u64 begin, u64 end, kind type) const {
        for (u32 i = first_ending_after(begin); i < count_; ++i) {
            const auto& area = areas_[i];
            if (area.begin >= end) break;
            if (area.type == type) return true;
        }
        return false;
    }
    bool set_pager_resident(u64 address, u64 owner, u32 count) {
        const u32 index = first_ending_after(address);
        if (index == count_) return false;
        auto& area = areas_[index];
        if (area.begin > address || area.type != kind::pager || area.owner != owner ||
            count > (area.end - area.begin) / page) return false;
        area.pager_resident = count;
        return true;
    }
    // Policy supplies an authorized window. Every owner blocks placement;
    // a hint is advisory, followed by deterministic first fit in that window.
    // Zero means invalid input or no space, and never publishes a reservation.
    u64 find_gap(u64 begin, u64 end, u64 length, u64 alignment, u64 hint = 0) const {
        if (end <= begin || !valid(begin, end - begin) || !length || length % page ||
            length > end - begin || alignment < page || alignment > user_end ||
            (alignment & (alignment - 1))) return 0;
        auto align = [&](u64 value) -> u64 {
            if (value < begin || value >= end) return 0;
            const u64 padding = (alignment - (value & (alignment - 1))) & (alignment - 1);
            return padding <= end - value && length <= end - value - padding ? value + padding : 0;
        };
        if (const u64 preferred = align(hint);
            preferred && !overlaps(preferred, preferred + length)) return preferred;
        u64 candidate = align(begin);
        if (!candidate) return 0;
        for (u32 i = first_ending_after(candidate); i < count_; ++i) {
            const auto& occupied = areas_[i];
            if (occupied.end <= candidate) continue;
            if (occupied.begin >= end) break;
            if (occupied.begin >= candidate && length <= occupied.begin - candidate) return candidate;
            candidate = align(occupied.end);
            if (!candidate) return 0;
        }
        return candidate;
    }
    bool contains(u64 begin, u64 length, kind type, u64 owner = 0) const {
        if (!valid(begin, length)) return false;
        const u64 end = begin + length;
        for (u32 i = first_ending_after(begin); i < count_ && begin < end; ++i) {
            const auto& a = areas_[i];
            if (a.begin > begin || a.type != type || a.owner != owner) return false;
            begin = a.end < end ? a.end : end;
        }
        return begin == end;
    }
    i64 insert(area value) {
        const bool pager = value.type == kind::pager;
        const bool valid_initial_state = pager
            ? value.owner && !value.committed &&
              (value.protection == 0 || value.protection == pager_private_protection)
            : value.committed || !value.protection;
        if (!valid(value.begin, value.end - value.begin) || value.end < value.begin ||
            (value.protection != 0 && value.protection != 1 && value.protection != 3 && value.protection != 5) ||
            !valid_initial_state || value.demand_zero || value.pager_resident ||
            (value.type == kind::guard && (value.committed || value.protection))) return -1;
        const u32 at = first_ending_after(value.begin);
        if (at < count_ && areas_[at].begin < value.end) return -7;
        const bool left = at && areas_[at - 1].end == value.begin && same(areas_[at - 1], value);
        const bool right = at < count_ && areas_[at].begin == value.end && same(areas_[at], value);
        if (!left && !right && !capacity(value.type, 1)) return -4;
        if (left && right) { areas_[at - 1].end = areas_[at].end; remove(at); }
        else if (left) areas_[at - 1].end = value.end;
        else if (right) areas_[at].begin = value.begin;
        else {
            for (u32 j = count_; j > at; --j) areas_[j] = areas_[j - 1];
            areas_[at] = value; ++count_;
        }
        return 0;
    }
private:
    // preserve_commit implements PROT_NONE without discarding hidden pages.
    i64 stage_change(u64 begin, u64 length, kind type, u64 owner, u8 protection,
                     bool committed, bool preserve_commit, demand_zero_update update, u32& output) const {
        if (type == kind::pager) return -3;
        if (!contains(begin, length, type, owner)) return -6;
        const bool enable = update == demand_zero_update::enable;
        if (enable && (type != kind::anonymous || committed || preserve_commit ||
                       (protection != 1 && protection != 3))) return -1;
        if ((protection != 0 && protection != 1 && protection != 3 && protection != 5) ||
            (!committed && protection && !enable) || (type == kind::guard && (committed || protection))) return -1;
        output = 0;
        auto append = [&](area value) {
            if (value.begin == value.end) return;
            if (output && staging_[output - 1].end == value.begin && same(staging_[output - 1], value))
                staging_[output - 1].end = value.end;
            else staging_[output++] = value;
        };
        const u64 end = begin + length;
        for (u32 i = 0; i < count_; ++i) {
            const auto original = areas_[i];
            if (original.end <= begin || original.begin >= end) { append(original); continue; }
            if (original.begin < begin) { auto prefix = original; prefix.end = begin; append(prefix); }
            auto changed = original;
            if (changed.begin < begin) changed.begin = begin;
            if (changed.end > end) changed.end = end;
            changed.protection = protection;
            if (enable) {
                if (original.committed || original.protection || original.demand_zero) return -5;
                changed.demand_zero = true;
            } else if (update == demand_zero_update::preserve && original.demand_zero) {
                if (protection == 5) return -3;
            } else {
                changed.demand_zero = false;
                if (!preserve_commit) changed.committed = committed;
            }
            append(changed);
            if (original.end > end) { auto suffix = original; suffix.begin = end; append(suffix); }
        }
        u32 anonymous = 0;
        for (u32 i = 0; i < output; ++i) if (staging_[i].type == kind::anonymous) ++anonymous;
        if (output > area_limit || anonymous > anonymous_limit || output - anonymous > other_limit) return -4;
        return 0;
    }

public:
    i64 check_change(u64 begin, u64 length, kind type, u64 owner, u8 protection,
                     bool committed, bool preserve_commit = false,
                     demand_zero_update update = demand_zero_update::clear) const {
        u32 output = 0;
        return stage_change(begin, length, type, owner, protection, committed, preserve_commit, update, output);
    }
    i64 change(u64 begin, u64 length, kind type, u64 owner, u8 protection,
               bool committed, bool preserve_commit = false,
               demand_zero_update update = demand_zero_update::clear) {
        u32 output = 0;
        const i64 result = stage_change(begin, length, type, owner, protection, committed, preserve_commit, update, output);
        if (result) return result;
        for (u32 i = 0; i < output; ++i) areas_[i] = staging_[i];
        count_ = output;
        return 0;
    }
    bool can_erase(u64 begin, u64 length, kind type, u64 owner = 0) const {
        if (!valid(begin, length)) return false;
        const u64 end = begin + length;
        for (u32 i = first_ending_after(begin); i < count_; ++i) {
            const auto& a = areas_[i];
            if (a.begin >= end) break;
            if (a.type != type || a.owner != owner) return false;
            if (type == kind::pager && (a.begin != begin || a.end != end)) return false;
            if (a.begin < begin && a.end > end && !capacity(type, 1)) return false;
        }
        return true;
    }
    i64 erase(u64 begin, u64 length, kind type, u64 owner = 0) {
        if (!valid(begin, length)) return -1;
        if (!can_erase(begin, length, type, owner)) return -4;
        const u64 end = begin + length;
        const u32 first = first_ending_after(begin);
        u32 after = first;
        while (after < count_ && areas_[after].begin < end) ++after;
        if (first == after) return 0;

        auto prefix = areas_[first];
        auto suffix = areas_[after - 1];
        const bool keep_prefix = prefix.begin < begin;
        const bool keep_suffix = suffix.end > end;
        const u32 destination = first + u32{keep_prefix} + u32{keep_suffix};
        if (destination > after) {
            // Only a split inside one interval can grow the table. The
            // preflight already checked that the extra slot is available.
            for (u32 i = count_; i > after; --i) areas_[i] = areas_[i - 1];
        } else if (destination < after) {
            for (u32 i = after, target = destination; i < count_; ++i, ++target)
                areas_[target] = areas_[i];
        }
        u32 next = first;
        if (keep_prefix) { prefix.end = begin; areas_[next++] = prefix; }
        if (keep_suffix) { suffix.begin = end; areas_[next] = suffix; }
        count_ = count_ - after + destination;
        return 0;
    }
    void erase_owner(kind type, u64 owner) {
        u32 kept = 0;
        for (u32 i = 0; i < count_; ++i) {
            const auto& value = areas_[i];
            if (value.type == type && value.owner == owner) continue;
            if (kept != i) areas_[kept] = value;
            ++kept;
        }
        count_ = kept;
    }
    void rekey(kind type, u64 from, u64 to) {
        for (u32 i = 0; i < count_; ++i) if (areas_[i].type == type && areas_[i].owner == from) areas_[i].owner = to;
        merge();
    }
    void clear() { count_ = 0; }
    void swap(map& other) {
        const u32 high = count_ > other.count_ ? count_ : other.count_;
        for (u32 i = 0; i < high; ++i) { const auto temp = areas_[i]; areas_[i] = other.areas_[i]; other.areas_[i] = temp; }
        const auto n = count_; count_ = other.count_; other.count_ = n;
    }
};
}
