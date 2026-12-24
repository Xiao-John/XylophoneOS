// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cstdio>
#include <cstring>
#include <xos/text.hpp>

namespace {
using namespace xos;
using namespace xos::text;

u32 reference_width(u32 c) {
    if (c == 0 || width_contains(c, width_data::combining)) { return 0; }
    return width_contains(c, width_data::wide) ? 2 : 1;
}

// Forward decoding fixes the original boundaries even for malformed input.
erase_result scan(const char* data, u32 size) {
    erase_result last{};
    for (u32 i = 0; i < size;) {
        decoded unit{};
        const auto status = decode(data + i, size - i, unit);
        if (status == decode_status::incomplete) { return {i, 0}; }
        const bool valid = status == decode_status::ok;
        last = {i, valid ? reference_width(unit.codepoint) : 1};
        i += valid ? unit.bytes : 1;
    }
    return last;
}

// Five bytes include a full four-byte scalar plus an extra continuation.
unsigned cases;
bool check(char (&data)[5], u32 size) {
    const auto expected = scan(data, size);
    const auto actual = erase_last(data, size);
    if (actual.size != expected.size || actual.columns != expected.columns) {
        std::fprintf(stderr, "erase_last expected (%u,%u), got (%u,%u) for",
                     expected.size, expected.columns, actual.size, actual.columns);
        for (u32 i = 0; i < size; ++i) { std::fprintf(stderr, " %02x", unsigned(u8(data[i]))); }
        std::fputc('\n', stderr);
        return false;
    }
    ++cases;
    if (size == sizeof(data)) { return true; }
    constexpr u8 alphabet[] = {0, 'x', 0x80, 0x84, 0x90, 0x9f, 0xa0, 0xbf, 0xc0, 0xc2,
                               0xcc, 0xe0, 0xe1, 0xed, 0xf0, 0xf4, 0xf5, 0xff};
    for (u8 byte : alphabet) {
        data[size] = static_cast<char>(byte);
        if (!check(data, size + 1)) { return false; }
    }
    return true;
}
}

int main(int argc, char** argv) {
    const bool dump = argc == 2 && std::strcmp(argv[1], "--dump-widths") == 0;
    char data[5]{};
    if (!check(data, 0)) { return 1; }
    for (unsigned c = 0; c <= 0x10ffff; ++c) {
        const auto columns = xos::text::width(c);
        if (columns != reference_width(c)) {
            std::fprintf(stderr, "width mismatch at U+%04X\n", c);
            return 1;
        }
        if (dump) { std::putchar(columns); }
    }
    std::fprintf(stderr, "PASS: %u UTF-8 erase cases and all code point widths (host)\n", cases);
}
