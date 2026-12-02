// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/types.hpp>
#include <xos/resource_capacity.h>

namespace xos::vma {
inline constexpr u64 page = 4096;
inline constexpr u64 user_begin = 0x40000000ull, user_end = u64{1} << 47;
inline constexpr u32 anonymous_limit = XOS_VMA_ANONYMOUS_CAPACITY;
inline constexpr u32 other_limit = XOS_VMA_OTHER_CAPACITY, area_limit = anonymous_limit + other_limit;
enum class kind : u8 { anonymous, image, heap, stack, tls, startup, guard, shared, device, dma };
struct area {
    u64 begin = 0, end = 0, owner = 0;
    kind type = kind::anonymous;
    u8 protection = 0;
    bool committed = false;
};
// A process owns one sorted, nonoverlapping map. Policy chooses owner/type;
// this class never accepts userspace identity, touches PTEs or allocates pages.
// Caller serializes mutations and stages a copy for multi-page publication.
class map {
    area areas_[area_limit]{};
    u32 count_ = 0;
    // Kernel VM mutations are serialized. One shared staging buffer avoids
    // large kernel-stack temporaries and lets a full map merge before its
    // fragment budget is evaluated. This is not an SMP/reentrant interface.
    inline static area staging_[area_limit + 2]{};
    static bool same(const area& a, const area& b) {
        return a.type == b.type && a.owner == b.owner && a.protection == b.protection && a.committed == b.committed;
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
        for (u32 i = 0; i + 1 < count_;) {
            if (areas_[i].end == areas_[i + 1].begin && same(areas_[i], areas_[i + 1])) {
                areas_[i].end = areas_[i + 1].end; remove(i + 1);
            } else ++i;
        }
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
        for (u32 i = 0; i < count_; ++i) if (areas_[i].begin <= address && address < areas_[i].end) return areas_[i];
        return {};
    }
    bool overlaps(u64 begin, u64 end) const {
        for (u32 i = 0; i < count_; ++i) {
            if (areas_[i].begin >= end) break;
            if (areas_[i].end > begin) return true;
        }
        return false;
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
        for (u32 i = 0; i < count_; ++i) {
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
        for (u32 i = 0; i < count_ && begin < end; ++i) {
            const auto& a = areas_[i];
            if (a.end <= begin) continue;
            if (a.begin > begin || a.type != type || a.owner != owner) return false;
            begin = a.end < end ? a.end : end;
        }
        return begin == end;
    }
    i64 insert(area value) {
        if (!valid(value.begin, value.end - value.begin) || value.end < value.begin ||
            (value.protection != 0 && value.protection != 1 && value.protection != 3 && value.protection != 5) ||
            (!value.committed && value.protection) ||
            (value.type == kind::guard && (value.committed || value.protection))) return -1;
        if (overlaps(value.begin, value.end)) return -7;
        u32 at = 0; while (at < count_ && areas_[at].begin < value.begin) ++at;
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
                     bool committed, bool preserve_commit, u32& output) const {
        if (!contains(begin, length, type, owner)) return -6;
        if ((protection != 0 && protection != 1 && protection != 3 && protection != 5) ||
            (!committed && protection) || (type == kind::guard && (committed || protection))) return -1;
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
            if (!preserve_commit) changed.committed = committed;
            append(changed);
            if (original.end > end) { auto suffix = original; suffix.begin = end; append(suffix); }
        }
        u32 anonymous = 0;
        for (u32 i = 0; i < output; ++i) if (staging_[i].type == kind::anonymous) ++anonymous;
        if (output > area_limit || anonymous > anonymous_limit || output - anonymous > other_limit) return -4;
        return 0;
    }

public:
    i64 check_change(u64 begin, u64 length, kind type, u64 owner, u8 protection, bool committed) const {
        u32 output = 0;
        return stage_change(begin, length, type, owner, protection, committed, false, output);
    }
    i64 change(u64 begin, u64 length, kind type, u64 owner, u8 protection,
               bool committed, bool preserve_commit = false) {
        u32 output = 0;
        const i64 result = stage_change(begin, length, type, owner, protection, committed, preserve_commit, output);
        if (result) return result;
        for (u32 i = 0; i < output; ++i) areas_[i] = staging_[i];
        count_ = output;
        return 0;
    }
    bool can_erase(u64 begin, u64 length, kind type, u64 owner = 0) const {
        if (!valid(begin, length)) return false;
        for (u32 i = 0; i < count_; ++i) {
            const auto& a = areas_[i];
            if (a.begin >= begin + length) break;
            if (a.end <= begin) continue;
            if (a.type != type || a.owner != owner) return false;
            if (a.begin < begin && a.end > begin + length && !capacity(type, 1)) return false;
        }
        return true;
    }
    i64 erase(u64 begin, u64 length, kind type, u64 owner = 0) {
        if (!valid(begin, length)) return -1;
        if (!can_erase(begin, length, type, owner)) return -4;
        const u64 end = begin + length;
        for (u32 i = 0; i < count_;) {
            auto& a = areas_[i];
            if (a.begin >= end) break;
            if (a.end <= begin) { ++i; continue; }
            if (a.begin >= begin && a.end <= end) remove(i);
            else if (a.begin >= begin) { a.begin = end; ++i; }
            else if (a.end <= end) { a.end = begin; ++i; }
            else { const auto old = a; a.end = begin;
                for (u32 j = count_; j > i + 1; --j) areas_[j] = areas_[j - 1];
                areas_[i + 1] = old; areas_[i + 1].begin = end; ++count_; i += 2;
            }
        }
        return 0;
    }
    // Publish only the transaction's owner class. Forced device revocation
    // can occur while an anonymous continuation yields; its live deletion
    // must survive publication of the unrelated anonymous address intervals.
    i64 replace_kind_from(const map& staged, kind type) {
        u32 live = 0, source = 0, output = 0;
        while (true) {
            while (live < count_ && areas_[live].type == type) ++live;
            while (source < staged.count_ && staged.areas_[source].type != type) ++source;
            if (live == count_ && source == staged.count_) break;
            area next{};
            if (source == staged.count_ || (live < count_ && areas_[live].begin < staged.areas_[source].begin))
                next = areas_[live++];
            else next = staged.areas_[source++];
            if (output && staging_[output - 1].end > next.begin) return -7;
            if (output && staging_[output - 1].end == next.begin && same(staging_[output - 1], next))
                staging_[output - 1].end = next.end;
            else {
                if (output == area_limit) return -4;
                staging_[output++] = next;
            }
        }
        u32 anonymous = 0;
        for (u32 i = 0; i < output; ++i) if (staging_[i].type == kind::anonymous) ++anonymous;
        if (anonymous > anonymous_limit || output - anonymous > other_limit) return -4;
        for (u32 i = 0; i < output; ++i) areas_[i] = staging_[i];
        count_ = output; return 0;
    }
    void erase_owner(kind type, u64 owner) {
        for (u32 i = 0; i < count_;) if (areas_[i].type == type && areas_[i].owner == owner) remove(i); else ++i;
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
