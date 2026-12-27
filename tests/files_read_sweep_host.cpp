// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../src/user/services/files_read_sweep.hpp"

#include <cassert>
#include <cstdio>

int main() {
    xos::user::files::read_sweep sweep;
    assert(sweep.visit(false));
    sweep.finish();
    assert(sweep.visit(false));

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
        // A disconnected slot remains subject to a kernel query. When it
        // makes no progress, even the very next pass must find replacements.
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
