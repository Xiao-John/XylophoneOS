// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::user::files {
// Large launches alternate positioned reads and VM work with no requests.
// Between complete enumerations skip only empty slots. Every known slot is
// queried from the kernel before accepting a request, including a reused slot.
class read_sweep {
    static constexpr u32 maximum_active_passes = 7;
    u32 remaining_ = 0;
    bool known_ = false;
    bool mixed_ = false;

public:
    bool visit(bool known) {
        known_ |= known;
        return known || remaining_ == 0;
    }

    void served(bool positioned_progress) {
        if (positioned_progress) {
            known_ = true;
        } else {
            // Resume discovery immediately after an unrelated request or
            // failed read. In particular, startup can introduce new children.
            mixed_ = true;
            remaining_ = 0;
        }
    }

    void finish() {
        if (!known_ || mixed_) remaining_ = 0;
        else if (remaining_) --remaining_;
        else remaining_ = maximum_active_passes;
        known_ = mixed_ = false;
    }
};
}
