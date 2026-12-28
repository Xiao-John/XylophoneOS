// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "session_catalog.hpp"
#include "../../user/programs/xypm_native.hpp"

namespace mobius::catalog {
namespace {
using namespace xypm_native;
constexpr unsigned metadata_limit = 1u << 20;
constexpr const char* database = "/var/lib/xypm/db.json";
constexpr const char* index_path = "/var/lib/xypm/index.tsv";

struct package {
    const char* id;
    const char* hash;
    value* manifest;
};
struct workspace {
    char bytes[metadata_limit];
    package packages[package_limit];
    const char* owners[max_members];
    char declaration[4096];
};

bool same(const char* a, const char* b) { return ::strcmp(a, b) == 0; }

void fingerprint(const void* data, unsigned length, char (&output)[65]) {
    sha256 hash;
    hash.update(data, length);
    uint8_t bytes[32];
    hash.finish(bytes);
    hex_digest(bytes, output);
}

bool readable(source files, const char* path, void* data, unsigned limit, unsigned length, const char* hash) {
    char observed[65];
    unsigned size = 0;
    if (files.read(files.context, path, data, limit, size) != result::present || size != length || size > limit)
        return false;
    fingerprint(data, size, observed);
    return same(observed, hash);
}

bool recovered(source files) {
    static constexpr const char* markers[] = {
        "/var/lib/xypm/transaction", "/var/lib/xypm/transaction_commit", "/var/lib/xypm/txdata",
        "/var/lib/xpm/db.json", "/var/lib/xpm/index.tsv", "/var/lib/xpkg/db.json", "/var/lib/xpkg/index.tsv"
    };
    for (const auto* path : markers) {
        unsigned size = 0;
        if (files.read(files.context, path, nullptr, 0, size) != result::absent) return false;
    }
    return true;
}

// Compare the serialized database projection as a stream. Backslashes and
// control bytes in upstream versions use xypm's canonical TSV escaping.
struct index_view {
    const char* data;
    unsigned left;
    void take(char c) {
        require(left && *data == c, "Package index differs from the installed database");
        ++data;
        --left;
    }
    void column(const char* input, char separator) {
        static constexpr char hex[] = "0123456789abcdef";
        for (; *input; ++input) {
            const auto byte = static_cast<unsigned char>(*input);
            if (byte == '\\') take('\\');
            if (byte < 32 || byte == 127) {
                take('\\'); take('x'); take(hex[byte >> 4]); take(hex[byte & 15]);
            } else take(*input);
        }
        take(separator);
    }
};

value* member(value* manifest, const char* path) {
    for (auto* file = field(manifest, "files")->child; file; file = file->next)
        if (same(field(file, "path")->text, path)) return file;
    return nullptr;
}
bool matches(value* file, const char* role, unsigned length, const char* hash) {
    return file && same(field(file, "role")->text, role) &&
           field(file, "size")->number == length && same(field(file, "sha256")->text, hash);
}

void discover(source files, const package& item, const approval* approved, unsigned count,
              snapshot& output, workspace& work) {
    char path[258];
    ::snprintf(path, sizeof(path), "/usr/share/%s/mobius.json", item.id);
    auto* declaration = member(item.manifest, path + 1);
    if (!declaration) return;
    auto& app = output.entries[output.count++];
    ::memcpy(app.id, item.id, ::strlen(item.id) + 1);
    app.program = nullptr;
    app.has_icon = false;
    app.status = state::not_approved;
    for (unsigned i = 0; i < count; ++i) {
        const auto& pin = approved[i];
        if (!same(item.id, pin.id) || !same(item.hash, pin.package)) continue;
        app.status = state::modified;
        if (field(item.manifest, "revision")->number != pin.revision ||
            !matches(declaration, "data", pin.declaration_bytes, pin.declaration_hash) ||
            !matches(member(item.manifest, pin.executable), "executable", pin.elf_bytes, pin.elf_hash) ||
            !readable(files, path, work.declaration, sizeof(work.declaration), pin.declaration_bytes,
                      pin.declaration_hash)) return;
        ::snprintf(path, sizeof(path), "/%s", pin.executable);
        unsigned size = 0;
        if (files.read(files.context, path, nullptr, 0, size) != result::present || size != pin.elf_bytes)
            return;
        if (*pin.icon_hash) {
            ::snprintf(path, sizeof(path), "/usr/share/%s/mobius.rgba", pin.id);
            app.has_icon = matches(member(item.manifest, path + 1), "data", icon_bytes, pin.icon_hash) &&
                           readable(files, path, app.pixels, icon_bytes, icon_bytes, pin.icon_hash);
        }
        app.status = state::available;
        app.program = &pin;
        return;
    }
}

int compare_package(const void* left, const void* right) {
    return ::strcmp(static_cast<const package*>(left)->id, static_cast<const package*>(right)->id);
}
int compare_owner(const void* left, const void* right) {
    return compare_fold(*static_cast<const char* const*>(left), *static_cast<const char* const*>(right));
}

void inspect(source files, const char* profile, const approval* approved, unsigned count,
             snapshot& output, workspace& work) {
    require(recovered(files), "Package recovery required");
    unsigned length = 0;
    const auto loaded = files.read(files.context, database, work.bytes, metadata_limit, length);
    if (loaded == result::absent) {
        require(files.read(files.context, index_path, nullptr, 0, length) == result::absent &&
                recovered(files), "Incomplete package database");
        return;
    }
    require(loaded == result::present && length && length <= metadata_limit, "Cannot read package database");
    char before[65];
    fingerprint(work.bytes, length, before);
    json_parser parser(work.bytes, length);
    auto* db = parser.parse();
    static constexpr const char* keys[] = {"format_version", "target_profile", "packages",
                                           "created_directories", "index_sha256"};
    exact_fields(db, keys, 5);
    require(need(db, "format_version", kind::number)->number == 1, "Unsupported package database");
    require(same(need(db, "target_profile", kind::string)->text, profile), "Installed SDK profile differs");
    const auto* binding = need(db, "index_sha256", kind::string)->text;
    require(hash_text(binding), "Invalid installed index digest");
    unsigned dirs = 0;
    for (auto* d = need(db, "created_directories", kind::array)->child; d; d = d->next)
        require(++dirs <= max_members * 4 && d->type == kind::string && directory_path(d->text),
                "Invalid installed directory");
    unsigned packages = 0, owned = 0;
    for (auto* p = need(db, "packages", kind::object)->child; p; p = p->next) {
        require(packages < package_limit && identifier(p->key), "Invalid installed package name or count");
        static constexpr const char* fields[] = {"sha256", "manifest"};
        exact_fields(p, fields, 2);
        auto& row = work.packages[packages++];
        row = {p->key, need(p, "sha256", kind::string)->text, need(p, "manifest", kind::object)};
        validate_manifest(row.manifest);
        require(hash_text(row.hash) && same(field(row.manifest, "id")->text, row.id) &&
                same(field(row.manifest, "target_profile")->text, profile), "Package identity differs");
        for (auto* f = field(row.manifest, "files")->child; f; f = f->next) {
            require(owned < max_members, "Too many installed files");
            work.owners[owned++] = field(f, "path")->text;
        }
    }
    ::qsort(work.owners, owned, sizeof(work.owners[0]), compare_owner);
    for (unsigned i = 1; i < owned; ++i)
        require(!ascii_equal_fold(work.owners[i - 1], work.owners[i]), "Duplicate package file ownership");
    ::qsort(work.packages, packages, sizeof(package), compare_package);
    unsigned size = 0;
    require(files.read(files.context, index_path, work.bytes, metadata_limit, size) == result::present &&
            size && size <= metadata_limit, "Cannot read package index");
    char index_hash[65];
    fingerprint(work.bytes, size, index_hash);
    require(same(binding, index_hash), "Package index digest differs");
    index_view view{work.bytes, size};
    view.column("xypm-index-v1", '\n');
    for (unsigned i = 0; i < packages; ++i) {
        auto& p = work.packages[i];
        char revision[24];
        ::snprintf(revision, sizeof(revision), "%llu",
                   static_cast<unsigned long long>(field(p.manifest, "revision")->number));
        view.column(p.id, '\t');
        view.column(field(p.manifest, "upstream_version")->text, '\t');
        view.column(revision, '\t');
        view.column(p.hash, '\t');
        view.column(profile, '\n');
        discover(files, p, approved, count, output, work);
    }
    require(view.left == 0, "Package index has extra rows");
    require(readable(files, database, work.bytes, metadata_limit, length, before) &&
            readable(files, index_path, work.bytes, metadata_limit, size, index_hash) &&
            recovered(files), "Package database changed during refresh");
}
}

const char* scan(source files, const char* profile, const approval* choices, unsigned count, snapshot& output) {
    output.count = 0;
    if (!files.read || !profile || !choices || count > 16 || xypm_native::error_target ||
        xypm_native::json_arena[0]) return "Invalid catalogue configuration";
    auto* work = static_cast<workspace*>(::malloc(sizeof(workspace)));
    if (!work) return "Insufficient memory for application list";
    // xypm's native parser uses a process-local arena and a setjmp error
    // target. No C++ object requiring destruction crosses this parse scope.
    jmp_buf on_error;
    xypm_native::error_target = &on_error;
    const char* error = nullptr;
    if (setjmp(on_error) == 0) inspect(files, profile, choices, count, output, *work);
    else error = xypm_native::last_error;
    xypm_native::error_target = nullptr;
    ::free(xypm_native::json_arena[0]);
    xypm_native::json_arena[0] = nullptr;
    ::free(work);
    if (error) output.count = 0;
    return error;
}
}
