// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Host regression for xypm digest text validation and decoding.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "../../../src/user/programs/xypm_native.hpp"

static int failures;

static void expect_valid(const char* text, uint8_t first, uint8_t last) {
    uint8_t digest[32]{};
    if (!xypm_native::parse_hex_digest(text, digest) || digest[0] != first || digest[31] != last) {
        std::fprintf(stderr, "FAIL valid digest: %s\n", text);
        ++failures;
    }
}

static void expect_invalid(const char* text) {
    uint8_t digest[32]{};
    if (xypm_native::parse_hex_digest(text, digest)) {
        std::fprintf(stderr, "FAIL invalid digest accepted: %s\n", text);
        ++failures;
    }
}

int main() {
    expect_valid("0000000000000000000000000000000000000000000000000000000000000000", 0x00, 0x00);
    expect_valid("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", 0x01, 0xef);
    expect_invalid("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcde");
    expect_invalid("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0");
    expect_invalid("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdeg");
    expect_invalid("0123456789ABCDEF0123456789abcdef0123456789abcdef0123456789abcdef");
    expect_invalid(nullptr);
    if (failures != 0) return 1;
    std::puts("XYPm_DIGEST_CASES_PASSED=7");
    return 0;
}
