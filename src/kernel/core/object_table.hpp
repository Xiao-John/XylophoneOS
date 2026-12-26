// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/memory.hpp>

// A distinct placement tag avoids a dependency on hosted <new>.
namespace xos { struct object_storage { void* address; }; }
inline void* operator new(__SIZE_TYPE__, xos::object_storage storage) noexcept { return storage.address; }

namespace xos {
// The directory is bounded policy; records are owned allocations, not a BSS
// array. Object addresses remain stable until explicit release. The caller
// serializes allocation/publication/reaping (the single-CPU syscall gate).
template<class T, u32 limit> class object_table {
    T* slots_[limit]{};
    static constexpr u32 pages = (sizeof(T) + page_size - 1) / page_size;
public:
    static constexpr u32 capacity = limit;
    T* get(u32 index) const { return index < limit ? slots_[index] : nullptr; }
    bool ensure(u32 index) {
        if (index >= limit) return false;
        if (slots_[index]) return true;
        u64 physical = 0;
        if (allocate_kernel_pages(pages, &physical) != memory_result::none) return false;
        T* value = new (object_storage{physical_pointer(physical)}) T{};
        slots_[index] = value;
        return true;
    }
    T& operator[](u32 index) { return *slots_[index]; }
    const T& operator[](u32 index) const { return *slots_[index]; }
    u32 index_of(const T* value) const {
        for (u32 index = 0; index < limit; ++index)
            if (slots_[index] == value && value) return index;
        return limit;
    }
    template<class F> T* find_free(F available) {
        u32 vacant = limit;
        for (u32 index = 0; index < limit; ++index) {
            if (slots_[index]) { if (available(*slots_[index])) return slots_[index]; }
            else if (vacant == limit) vacant = index;
        }
        return vacant < limit && ensure(vacant) ? slots_[vacant] : nullptr;
    }
    void release(u32 index) {
        if (index >= limit || !slots_[index]) return;
        T* old = slots_[index];
        slots_[index] = nullptr;
        old->~T();
        (void)release_kernel_pages(physical_address(old), pages);
    }
    template<class F> void collect(F unused) {
        for (u32 index = 0; index < limit; ++index)
            if (slots_[index] && unused(*slots_[index])) release(index);
    }
    struct iterator {
        object_table* owner;
        u32 index;
        void skip() { while (index < limit && !owner->slots_[index]) ++index; }
        T& operator*() const { return *owner->slots_[index]; }
        iterator& operator++() { ++index; skip(); return *this; }
        bool operator!=(const iterator& other) const { return index != other.index; }
    };
    iterator begin() { iterator first{this, 0}; first.skip(); return first; }
    iterator end() { return {this, limit}; }
};

template<class T, u32 limit> u32 slot_index(const object_table<T, limit>& table, const T* value) {
    return table.index_of(value);
}
// Host fixtures can retain small explicit tables while extracting the same
// lifecycle functions from production. There is no pointer subtraction across
// independently allocated production objects.
template<class T, __SIZE_TYPE__ limit> u32 slot_index(const T (&table)[limit], const T* value) {
    return static_cast<u32>(value - table);
}
}
