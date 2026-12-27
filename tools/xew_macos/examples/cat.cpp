// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// A standalone XOS SDK example. Copy fd 0 to fd 1, including NUL bytes.
#include <xos/sdk.hpp>

extern "C" int xos_user_main(const xos::startup_info* start) {
    using namespace xos;
    if (!start || start->argc != 1) {
        sdk::print("usage: cat (standard input only)\n", 2);
        return 2;
    }
    u8 block[4096];
    for (;;) {
        const i64 n = sdk::read(0, block, sizeof(block));
        if (n == process_error_would_block) { sdk::yield(); continue; }
        if (!n) return 0;
        if (n < 0 || n > static_cast<i64>(sizeof(block))) return 1;
        for (i64 done = 0; done < n;) {
            const i64 sent = sdk::write(1, block + done, n - done);
            if (sent == process_error_would_block) { sdk::yield(); continue; }
            if (sent <= 0 || sent > n - done) return 1;
            done += sent;
        }
    }
}
