// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../src/user/programs/xypm_ghcr_deadline.hpp"
#include <stdint.h>
int main() {
    uint64_t deadline = 0;
    if (!xypm_ghcr_deadline::layer(0, 1, 100000000, deadline) || deadline != 601000000000ULL) return 1;
    if (!xypm_ghcr_deadline::layer(1, 8192, 100000000, deadline) || deadline != 601000000001ULL) return 2;
    if (!xypm_ghcr_deadline::layer(0, 8193, 100000000, deadline) || deadline != 602000000000ULL) return 3;
    if (xypm_ghcr_deadline::layer(0, 0, 100000000, deadline)) return 4;
    if (xypm_ghcr_deadline::layer(0, 100000001, 100000000, deadline)) return 5;
    if (xypm_ghcr_deadline::layer(-1, 1, 100000000, deadline)) return 6;
    if (xypm_ghcr_deadline::layer(INT64_MAX - 100, 1, 100000000, deadline)) return 7;
    return 0;
}
