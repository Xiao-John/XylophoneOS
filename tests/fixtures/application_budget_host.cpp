// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/application_budget.hpp>
#include <xos/elf.hpp>
#include <xos/file_client.hpp>
#include <xos/interactium_control_abi.hpp>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>

namespace fixture {
using namespace xos;
constexpr u32 image_id = 7;
constexpr u64 child_id = 19;
std::array<u8, 4224> image{};
file::response reply{};
u32 creates, maps, starts, aborts, budgets, copies, terminals, grants, desktops, revokes;
i64 budget_error, copy_error, terminal_error, desktop_error, start_error;
bool root_live;
void reset() {
    creates = maps = starts = aborts = budgets = copies = terminals = grants = desktops = revokes = 0;
    budget_error = copy_error = terminal_error = desktop_error = start_error = 0; root_live = false;
}
void put(u32 offset, u64 value, u32 count) {
    for (u32 i = 0; i < count; ++i) image[offset + i] = static_cast<u8>(value >> (8 * i));
}
}
namespace xos::user::shell_terminal {
i64 prepare_application(u64 child, void*) {
    using namespace fixture;
    assert(child == child_id && root_live && copies == 1 && !starts);
    ++terminals; return terminal_error;
}
}
namespace xos::interactium {
// The remote desktop authorization RPC is a seam. Its production callback
// composition below is extracted verbatim, including failure cleanup.
struct desktop_controller {
    i64 authorize(u64 child, control_wire::client_role, u64& generation) {
        using namespace fixture; assert(child == child_id && root_live && !starts);
        ++desktops; generation = 4; return desktop_error;
    }
    i64 attach_launcher(u64 child, u64& generation) { return authorize(child, control_wire::client_role::application, generation); }
    i64 revoke(u64 child, u64 generation) { assert(child == fixture::child_id && generation == 4); ++fixture::revokes; return 0; }
    i64 detach_launcher() { ++fixture::revokes; return 0; }
};
#include "application_desktop_prepare.inc"
}
namespace fixture {
using namespace xos::sdk;
#include "application_launch_prepare.inc"

i64 run(bool inherit, bool terminal, bool desktop, bool driver = false, bool boot = true) {
    spawn_options options{};
    options.grant_spawn = driver;
    launch_prepare_ctx context{terminal};
    if (inherit || terminal) { options.prepare_child = launch_prepare_child; options.prepare_context = &context; }
    application_budget::launch root;
    root.install(options);
    interactium::desktop_controller controller;
    interactium::desktop_launch admission{controller};
    if (desktop) admission.install(options);
    const char* arguments[] = {"budget-host"};
    const i64 child = boot ? spawn_image_options(image_id, 1, arguments, options)
        : spawn_buffer_options("budget-host", image.data(), image.size(), 1, arguments, options);
    if (desktop) admission.finish(child);
    return child;
}
}
namespace xos::sdk {
u16 target_elf_machine() { return elf::machine_x86_64; }
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    using namespace fixture;
    switch (number) {
    case sys_image_info: {
        assert(first == image_id); auto& result = *reinterpret_cast<image_info*>(second);
        result = {}; result.size = image.size(); std::memcpy(result.name, "budget-host", 12); return 0;
    }
    case sys_image_read: {
        assert(first == image_id); const auto& request = *reinterpret_cast<image_read_request*>(second);
        assert(request.offset <= image.size() && request.length <= image.size() - request.offset);
        std::memcpy(reinterpret_cast<void*>(request.destination), image.data() + request.offset, request.length);
        return request.length;
    }
    case sys_process_create: ++creates; return child_id;
    case sys_process_map: assert(first == child_id && !starts); ++maps; return 0;
    case sys_process_grant: assert(first == child_id && second == 1 && !starts); ++grants; return 0;
    case sys_process_authority: {
        assert(first == child_id && creates == 1 && maps && !starts);
        if (second == static_cast<u64>(process_authority_mode::budget_set)) {
            assert(!budgets && !copies && !terminals && !desktops);
            const auto& request = *reinterpret_cast<const process_budget_config*>(third);
            assert(request.version == process_budget_version && request.size == sizeof(request) && !request.reserved);
            assert(request.limits.processes <= XOS_PROCESS_CAPACITY && request.limits.processes >= 3 &&
                   request.limits.threads <= XOS_SYSTEM_THREAD_CAPACITY &&
                   request.limits.pages >= u64{process_max_pages} * 3 && request.limits.names <= 8 &&
                   request.limits.pipes <= process_max_pipes);
            ++budgets; root_live = !budget_error; return budget_error;
        }
        assert(second == static_cast<u64>(process_authority_mode::copy_from_caller) && root_live && !third);
        ++copies; return copy_error;
    }
    case sys_process_start:
        assert(first == child_id && root_live && budgets == 1 && maps);
        if (start_error) return start_error;
        ++starts; return 0;
    case sys_process_abort:
        assert(first == child_id && !starts); ++aborts; root_live = false; return 0;
    case sys_process_stdio: return 0;
    case sys_ipc_handles: reinterpret_cast<u32*>(first)[0] = 12; reinterpret_cast<u32*>(first)[1] = 13; return 0;
    case 6: return 42;
    case 4: {
        const auto& request = *reinterpret_cast<const file::request*>(second);
        assert(first == 12 && third == sizeof(request) && request.operation == static_cast<u32>(file::op::cwd_set));
        reply = {}; reply.magic = file::response_magic; reply.version = file::abi_version; reply.request_id = request.request_id;
        return 0;
    }
    case 5: assert(first == 13 && third == sizeof(reply)); *reinterpret_cast<file::response*>(second) = reply; return sizeof(reply);
    case sys_handle_write: return third;
    default: std::fprintf(stderr, "unexpected syscall %llu\n", static_cast<unsigned long long>(number)); assert(false); return -1;
    }
}
}
int main() {
    using namespace fixture;
    image[0] = 0x7f; image[1] = 'E'; image[2] = 'L'; image[3] = 'F'; image[4] = 2; image[5] = image[6] = 1;
    put(16, 2, 2); put(18, 62, 2); put(20, 1, 4); put(24, process_user_begin + 4096, 8); put(32, 64, 8);
    put(52, 64, 2); put(54, 56, 2); put(56, 1, 2); put(64, 1, 4); put(68, map_read | map_execute, 4);
    put(80, process_user_begin, 8); put(96, image.size(), 8); put(104, 8192, 8); put(112, 4096, 8);
    for (u32 mode = 0; mode < 6; ++mode) {
        reset(); const bool inherit = mode == 1 || mode == 2; const bool terminal = mode == 2;
        const bool desktop = mode == 3 || mode == 4; const bool driver = mode == 5;
        assert(run(inherit, terminal, desktop, driver, mode % 2 == 0) == child_id);
        assert(budgets == 1 && starts == 1 && !aborts && root_live && copies == (inherit ? 1u : 0u) &&
               terminals == (terminal ? 1u : 0u) && desktops == (desktop ? 1u : 0u) && grants == (driver ? 1u : 0u));
    }
    std::puts("PASS application root: real loader maps before budget and starts after budget; plain, inherited, terminal, driver and desktop authority preserved");
    for (const i64 error : {process_error_resources, process_error_denied, process_error_invalid}) {
        reset(); budget_error = error;
        assert(run(true, true, true) == error && budgets == 1 && aborts == 1 && !starts && !root_live);
        assert(!copies && !terminals && !desktops && !revokes);
    }
    for (u32 failure = 0; failure < 4; ++failure) {
        reset();
        if (failure == 0) copy_error = process_error_denied;
        else if (failure == 1) terminal_error = process_error_resources;
        else if (failure == 2) desktop_error = process_error_denied;
        else start_error = process_error_resources;
        assert(run(true, true, true) < 0 && budgets == 1 && aborts == 1 && !starts && !root_live);
        assert(revokes == (failure == 3 ? 1u : 0u));
    }
    std::puts("PASS application root: no unbudgeted fallback, prior hooks skipped on budget refusal, real loader abort and desktop cleanup on later failure");
}
