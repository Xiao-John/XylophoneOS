// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

namespace mobius::catalog {
inline constexpr unsigned package_limit = 64;
inline constexpr unsigned icon_bytes = 32 * 32 * 4;

struct approval {
    const char *id, *package, *label, *executable, *declaration_hash, *elf_hash, *icon_hash;
    unsigned revision, declaration_bytes, elf_bytes, argc;
    const char* arguments[7];
};

enum class state { available, not_approved, modified };
struct entry {
    char id[81];
    state status;
    const approval* program;
    bool has_icon;
    unsigned char pixels[icon_bytes];
};
struct snapshot {
    unsigned count;
    entry entries[package_limit];
};

enum class result { present, absent, error };
// With a null destination, probe for existence and size without reading file bytes.
struct source {
    void* context;
    result (*read)(void*, const char*, void*, unsigned, unsigned&);
};

// Single-threaded per process. A failure invalidates the entire snapshot.
// Only pointers to immutable build-time approvals survive a successful scan.
const char* scan(source files, const char* profile, const approval* choices, unsigned count, snapshot& output);
const char* installed(snapshot& output);
const approval* resolve(const char* id, unsigned char digest[32]);
}
