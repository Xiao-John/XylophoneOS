// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/application_budget.hpp>
#include <xos/execution.hpp>
#include <xos/interactium_control.hpp>
#include <stdio.h>

using namespace xos;

int main() {
    interactium::desktop_controller control;
    sdk::spawn_options service_options{};
    service_options.prepare_child = interactium::desktop_controller::prepare_service;
    service_options.prepare_context = &control;
    const char* service_args[]{"interactiumd"};
    execution::launch_diagnostic diagnostic{};
    const auto service = execution::spawn_file_diagnosed("/usr/bin/compositor.elf", 1, service_args,
                                                          service_options, diagnostic);
    if (service <= 0 || control.await_service(service)) return 10;

    sdk::spawn_options options{};
    options.prepare_child = [](u64 child, void*) -> i64 {
        return sdk::syscall(sys_process_authority, child, static_cast<u64>(process_authority_mode::copy_from_caller));
    };
    application_budget::launch budget;
    budget.install(options);
    interactium::desktop_launch admission{control};
    admission.launcher = true;
    admission.install(options);
    const char* args[]{"/usr/bin/session.elf", "--mu1"};
    const auto launcher = execution::spawn_file_diagnosed(args[0], 2, args, options, diagnostic);
    admission.finish(launcher);
    if (launcher <= 0) return 11;

    const auto deadline = sdk::syscall(sys_clock_monotonic) + 45'000'000'000LL;
    for (;;) {
        interactium::control_wire::resource_response snapshot{};
        if (control.query_resources(snapshot)) return 12;
        if (snapshot.attached_grants.used == 4 && snapshot.windows.used == 4 && snapshot.sessions.used == 4) break;
        const auto now = sdk::syscall(sys_clock_monotonic);
        if (now < 0 || now >= deadline) return 13;
        (void)sdk::syscall(sys_sleep_until, static_cast<u64>(now) + 10'000'000);
    }
    printf("MU1_OWNER_FOUR_LIVE compositor=%lld launcher=%lld\n",
           static_cast<long long>(service), static_cast<long long>(launcher));
    process_status status{};
    if (sdk::syscall(sys_process_cancel, service) || sdk::wait(service, status) < 0 ||
        status.outcome != process_outcome::killed) return 14;
    printf("MU1_OWNER_COMPOSITOR_KILLED\n");
    if (sdk::wait(launcher, status) < 0 || status.outcome != process_outcome::exited) return 15;
    printf("MU1_OWNER_LAUNCHER_EXIT code=%lld\n", static_cast<long long>(status.code));
    return status.code == 2 ? 0 : 16;
}
