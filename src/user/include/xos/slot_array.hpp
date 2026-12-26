// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <stdlib.h>

namespace xos {
// Process-owned chunks. Growth never relocates an object or a mutex held by
// another thread. Callers serialize ensure() with their table lock. Chunks are
// retained for reuse until process teardown; they contain no remote handles.
template<class T, int limit, int chunk_size = 32> class slot_array {
    static_assert(limit >= chunk_size && limit % chunk_size == 0);
    T initial_[chunk_size]{};
    T* chunks_[limit / chunk_size]{};
    int capacity_ = chunk_size;
public:
    int capacity() const { return __atomic_load_n(&capacity_, __ATOMIC_ACQUIRE); }
    bool ensure(int index) {
        if (index < 0 || index >= limit) return false;
        while (index >= capacity()) {
            const int previous = capacity();
            auto* next = static_cast<T*>(malloc(sizeof(T) * chunk_size));
            if (!next) return false;
            for (int i = 0; i < chunk_size; ++i) next[i] = T{};
            chunks_[previous / chunk_size] = next;
            __atomic_store_n(&capacity_, previous + chunk_size, __ATOMIC_RELEASE);
        }
        return true;
    }
    T& operator[](int index) { return index < chunk_size ? initial_[index] : chunks_[index / chunk_size][index % chunk_size]; }
    const T& operator[](int index) const { return index < chunk_size ? initial_[index] : chunks_[index / chunk_size][index % chunk_size]; }
    struct iterator {
        slot_array* owner;
        int index;
        T& operator*() const { return (*owner)[index]; }
        iterator& operator++() { ++index; return *this; }
        bool operator!=(const iterator& other) const { return index != other.index; }
    };
    iterator begin() { return {this, 0}; }
    iterator end() { return {this, capacity()}; }
};
}
