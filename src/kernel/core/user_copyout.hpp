// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/memory.hpp>
#include <xos/platform.hpp>

namespace xos {
// The owner authorizes an absent page independently of its page-table state.
// A successful reserve holds one pending page until settle transfers or returns it.
struct user_copyout_lazy {
    void* context;
    bool (*writable)(void*, u64);
    bool (*reserve)(void*);
    void (*settle)(void*, u32, bool publish);
};

// A syscall stages COW replacements and eligible fresh pages before consuming
// input or publishing output. Records live outside the 4 KiB kernel stack.
struct user_copyout {
    static constexpr u32 capacity = 64;
    u64 space = 0;
    u32 count = 0;
    memory_result failure = memory_result::none;
    user_write_page pages[capacity]{};

private:
    user_copyout_lazy lazy{};
    u32 lazy_credits = 0;
    local_vm_update publication{};

    void finish(bool publish) {
        if (lazy_credits) lazy.settle(lazy.context, lazy_credits, publish);
        lazy_credits = 0;
        lazy = {};
        count = 0;
        space = 0;
        if (!end_local_vm_update(publication)) arch::halt();
    }

public:
    void rollback() {
        for (u32 i = 0; i < count; ++i) {
            const auto& page = pages[i];
            if (!page.replacement) continue;
            (void)release_user_page(page.replacement);
            if (!page.mapping) vm_prune_empty_page_tables_in(space, page.address);
        }
        finish(false);
    }

    void reset() { rollback(); failure = memory_result::none; }

    memory_result reject(memory_result result) {
        rollback();
        failure = result;
        return result;
    }

    // first/last are already checked, inclusive page addresses in this owner.
    memory_result prepare(u64 owner, u64 first, u64 last, const user_copyout_lazy* eligible = nullptr) {
        if (count && space != owner) return reject(memory_result::invalid);
        const u32 previous = count;
        space = owner;
        for (u64 address = first; address <= last; address += page_size) {
            bool staged = false;
            for (u32 i = 0; i < count; ++i) {
                if (pages[i].address == address) { staged = true; break; }
            }
            if (staged) { continue; }
            user_write_page page{};
            const auto result = inspect_user_write_in(owner, address, page);
            if (result == memory_result::not_mapped && eligible && eligible->writable &&
                eligible->reserve && eligible->settle && eligible->writable(eligible->context, address) &&
                vm_empty_user_leaf_in(owner, address, false)) {
                if (lazy.writable && (lazy.context != eligible->context || lazy.writable != eligible->writable ||
                    lazy.reserve != eligible->reserve || lazy.settle != eligible->settle)) {
                    return reject(memory_result::invalid);
                }
                lazy = *eligible;
                page = {address, 0, 0};
            } else if (result != memory_result::none) {
                return reject(result);
            }
            if (!page.address) continue;
            if (count == capacity) { return reject(memory_result::out_of_memory); }
            pages[count++] = page;
        }
        // The complete logical range and all new credits must fit before
        // allocating data pages or preparing page tables for this range.
        if (count && !publication.root) {
            const auto admitted = begin_local_vm_update(owner, publication);
            if (admitted != memory_result::none) return reject(admitted);
        }
        for (u32 i = previous; i < count; ++i) {
            if (pages[i].mapping) continue;
            if (!lazy.reserve(lazy.context)) return reject(memory_result::out_of_memory);
            ++lazy_credits;
        }
        for (u32 i = previous; i < count; ++i) {
            auto& page = pages[i];
            if (page.mapping) {
                const auto result = stage_user_write(page);
                if (result != memory_result::none) return reject(result);
                continue;
            }
            const auto allocated = allocate_user_page(&page.replacement);
            if (allocated != memory_result::none) return reject(allocated);
            const auto prepared = vm_prepare_page_in(owner, page.address);
            if (prepared != memory_result::none) return reject(prepared);
        }
        return memory_result::none;
    }

    memory_result commit() {
        for (u32 i = 0; i < count; ++i) {
            const auto& page = pages[i];
            const bool unchanged = page.mapping
                ? user_write_unchanged_in(space, page)
                : lazy.writable(lazy.context, page.address) && user_page_references(page.replacement) == 1 &&
                  vm_empty_user_leaf_in(space, page.address, true);
            if (!unchanged) return reject(memory_result::invalid);
        }
        for (u32 i = 0; i < count; ++i) {
            auto& page = pages[i];
            if (page.mapping) {
                publish_user_write_in(space, page);
            } else if (vm_install_page_in(space, page.address, page.replacement,
                                          vm_page_protection::read_write) != memory_result::none) {
                // Publication follows complete validation under the syscall gate.
                arch::halt();
            }
        }
        finish(true);
        return memory_result::none;
    }
};
}
