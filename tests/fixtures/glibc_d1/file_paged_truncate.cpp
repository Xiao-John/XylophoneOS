// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/file_client.hpp>
#include <xos/sdk.hpp>

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace xos;
    if (startup->argc != 2) return 1;
    const auto args = reinterpret_cast<const char* const*>(startup->argv);
    file::client files{};
    u32 size = 0, flags = 0, original = 0, handle = 0, version = 0;
    if (!files.init() || files.stat_info(args[1], size, flags, original) || !size || !original ||
        files.open(args[1], file::write_only | file::open_truncate, handle, size, version)) return 2;
    u32 truncated = 0;
    if (files.fstat(handle, size, flags, truncated) || size || original != truncated ||
        files.close(handle)) return 3;
    sdk::print("F22_D1_DATA_TRUNCATED ");
    sdk::decimal(truncated);
    sdk::print("\n");
    return 0;
}
