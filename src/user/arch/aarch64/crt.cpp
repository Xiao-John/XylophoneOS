// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/sdk.hpp>

using callback = void (*)();
extern "C" {
extern callback __preinit_array_start[], __preinit_array_end[];
extern callback __init_array_start[], __init_array_end[];
extern callback __fini_array_start[], __fini_array_end[];
int xos_user_main(const xos::startup_info*);
}
namespace {
callback callbacks[64];
xos::u32 count;
}

extern "C" int atexit(callback function) {
    if (!function || count == sizeof(callbacks) / sizeof(callbacks[0])) return -1;
    callbacks[count++] = function;
    return 0;
}
extern "C" int xos_native_entry(const xos::startup_info* startup) {
    for (auto f = __preinit_array_start; f != __preinit_array_end; ++f) (*f)();
    for (auto f = __init_array_start; f != __init_array_end; ++f) (*f)();
    const int status = xos_user_main(startup);
    while (count) callbacks[--count]();
    for (auto f = __fini_array_end; f != __fini_array_start;) (*--f)();
    return status;
}
