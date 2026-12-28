// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../src/user/services/files_read_sweep.hpp"

#include <cassert>
#include <cstdio>

int main() {
    xos::user::files::read_sweep sweep;
    assert(sweep.visit(false));
    sweep.finish();
    assert(sweep.visit(false));

    // With live but idle sessions we still query every live slot on every
    // pass. A new client in an empty slot waits for at most seven skips.
    for (unsigned pass = 0; pass < 40; ++pass) {
        assert(sweep.visit(false) == (pass % 8 == 0));
        assert(sweep.visit(true));
        sweep.finish();
    }

    // Continuous readers, including a completely full table, cannot starve
    // discovery of a client which appeared just after its slot was checked.
    for (unsigned pass = 0; pass < 40; ++pass) {
        assert(sweep.visit(false) == (pass % 8 == 0));
        for (unsigned slot = 0; slot < 64; ++slot) {
            assert(sweep.visit(true));
            sweep.served(true);
        }
        sweep.finish();
    }
    for (unsigned cycle = 0; cycle < 20; ++cycle) {
        assert(sweep.visit(false));
        sweep.served(true);
        sweep.finish();
        assert(sweep.visit(true) && !sweep.visit(false));
        // A disconnected or replaced session resumes discovery immediately.
        sweep.served(false);
        assert(sweep.visit(false));
        sweep.finish();
        assert(sweep.visit(false));
        sweep.served(true);
        sweep.finish();
        assert(!sweep.visit(false));
        // A failed/other request restores discovery immediately, even when
        // another reader in the same pass succeeds before or after it.
        if (cycle % 2) sweep.served(true);
        sweep.served(false);
        assert(sweep.visit(false));
        if (!(cycle % 2)) sweep.served(true);
        sweep.finish();
        assert(sweep.visit(false));
    }
    std::puts("PASS Files read sweep discovery bound, idle, disconnect and mixed passes");
}
