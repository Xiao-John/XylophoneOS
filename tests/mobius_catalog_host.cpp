// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "session_catalog.hpp"
#include "mobius_approved.hpp"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <sys/stat.h>

namespace {
using namespace mobius::catalog;
struct store {
    const char* root;
    const char* change;
    unsigned visits = 0;
};

result read_member(void* context, const char* path, void* bytes, unsigned limit, unsigned& size) {
    auto& fs = *static_cast<store*>(context);
    const std::string full = std::string(fs.root) + path;
    const bool change = std::strcmp(path, fs.change) == 0 && ++fs.visits == 2;
    if (change && !bytes) return result::present;
    struct stat info{};
    if (stat(full.c_str(), &info)) return errno == ENOENT ? result::absent : result::error;
    if (!S_ISREG(info.st_mode) || info.st_size < 0 || info.st_size > 0x7fffffff) return result::error;
    size = static_cast<unsigned>(info.st_size);
    if (!bytes) return result::present;
    if (size > limit) return result::error;
    auto* input = std::fopen(full.c_str(), "rb");
    if (!input) return result::error;
    const auto got = std::fread(bytes, 1, size, input);
    if (std::fclose(input) || got != size) return result::error;
    if (change && size) static_cast<unsigned char*>(bytes)[0] ^= 1;
    return result::present;
}
}

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    auto listing = std::make_unique<snapshot>();
    for (int run = 0; run < 2; ++run) {
        store fs{argv[1], argv[2]};
        const char* error = scan({&fs, read_member}, expected_profile, approved,
                                 sizeof(approved) / sizeof(approved[0]), *listing);
        if (error && listing->count) return 3;
        if (!run) continue;
        if (error) {
            std::printf("error %s\n", error);
            return 0;
        }
        std::printf("ok %u\n", listing->count);
        for (unsigned i = 0; i < listing->count; ++i) {
            const auto& app = listing->entries[i];
            std::printf("%s %u %u", app.id, unsigned(app.status), unsigned(app.has_icon));
            if (app.program) {
                const auto& pin = *app.program;
                std::printf(" %u %s %s", pin.revision, pin.label, pin.executable);
                for (unsigned n = 0; n < pin.argc; ++n) std::printf(" [%s]", pin.arguments[n]);
                if (app.has_icon && (app.pixels[0] != 0x3c || app.pixels[4095] != 0xff)) return 4;
            }
            std::puts("");
        }
    }
}
