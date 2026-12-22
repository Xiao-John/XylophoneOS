// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstring>
#include <xos/sdk.hpp>

namespace {
int mode;
}
namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    assert(number == sys_process_stats && second == process_stats_limits && third == 0);
    auto& request = *reinterpret_cast<resource_limits*>(first);
    assert(request.version == 1 && request.size == sizeof(request) && request.reserved == 0);
    if (mode == 0) return process_error_denied;
    if (mode == 1) {
        // An old kernel ignores mode 1 for a supervisor and writes mode 0.
        const process_stats legacy{1, 64, 0, 0};
        std::memcpy(&request, &legacy, sizeof(legacy));
        return 0;
    }
    request.processes = 64; request.system_threads = 256;
    request.completions = 128; request.process_threads = 4;
    request.pid = 99; request.image_generation = 7;
    return 0;
}
}
int main() {
    xos::resource_limits result{};
    std::memset(&result, 0xa5, sizeof(result));
    const auto untouched = result;
    assert(xos::sdk::query_resource_limits(result) == xos::process_error_denied);
    assert(!std::memcmp(&result, &untouched, sizeof(result)));
    mode = 1;
    assert(xos::sdk::query_resource_limits(result) == xos::process_error_invalid);
    assert(!std::memcmp(&result, &untouched, sizeof(result)));
    mode = 2;
    assert(xos::sdk::query_resource_limits(result) == 0 && result.pid == 99 &&
           result.image_generation == 7 && result.processes == 64 && result.process_threads == 4);
}
