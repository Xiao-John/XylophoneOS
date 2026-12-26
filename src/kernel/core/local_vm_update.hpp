// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/memory.hpp>
#include <xos/platform.hpp>

namespace xos {
// Synchronous owner-local mutation. Continuations and copyout keep the same
// identity-bound record in their own persistent state instead of this scope.
class local_vm_scope {
    local_vm_update update_{};
    memory_result result_;
public:
    explicit local_vm_scope(u64 root) : result_(begin_local_vm_update(root, update_)) {}
    ~local_vm_scope() { if (!end_local_vm_update(update_)) arch::halt(); }
    local_vm_scope(const local_vm_scope&) = delete;
    local_vm_scope& operator=(const local_vm_scope&) = delete;
    bool ready() const { return result_ == memory_result::none; }
    memory_result result() const { return result_; }
};
}
