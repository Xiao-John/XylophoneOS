// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Explicitly trusted non-GUI launcher, started with xsh interactium-session.
// Its private control channel is not inherited by the GUI applications.
#pragma once
#include <xos/execution.hpp>
#include <xos/file_abi.hpp>
#include <xos/sdk.hpp>
#include <xos/interactium_control.hpp>
#include <stdio.h>

namespace mobius::legacy {
struct app_entry {
    const char* path;
    const char* legacy_path = nullptr;
};

xos::i64 launch_app(xos::interactium::desktop_controller& controller, const app_entry& entry,
                    xos::u32 argc, const char** argv, bool desktop) {
    argv[0] = entry.path;
    xos::execution::launch_diagnostic diagnostic{};
    xos::sdk::spawn_options options{};
    xos::interactium::desktop_launch admission{controller, desktop ? xos::interactium::control_wire::client_role::desktop
                                                                : xos::interactium::control_wire::client_role::application};
    admission.install(options);
    const auto child = xos::execution::spawn_file_diagnosed(entry.path, argc, argv, options, diagnostic);
    admission.finish(child);
    if (entry.legacy_path == nullptr || diagnostic.stage != xos::execution::launch_stage::open ||
        child != static_cast<xos::i64>(xos::file::status::not_found)) {
        return child;
    }
    argv[0] = entry.legacy_path;
    const auto fallback = xos::sdk::spawn_file_options(entry.legacy_path, argc, argv, options);
    admission.finish(fallback);
    return fallback;
}

inline int run() {
    xos::interactium::desktop_controller controller;
    if (controller.adopt_launcher() != 0) {
        ::printf("SESSION_ADMISSION_DENIED\n"); return 5;
    }
    const app_entry apps[] = {
        {"/usr/bin/mobius.elf", "/bin/desktop.elf"},
        {"/bin/notes.elf"},
        {"/usr/bin/clarke.elf", "/bin/browser.elf"},
        {"/bin/studio.elf"},
    };
    char preferences[16]="16";const char *notice="";
    for (;;) {
        const char *args[]={nullptr,preferences,notice};
        const auto child=launch_app(controller,apps[0],3,args,true);
        if(child<0){::printf("SESSION_START_FAILED error=%lld\n",(long long)child);return 1;}
        xos::process_status status{};const auto result=xos::sdk::wait(static_cast<xos::u64>(child),status);
        if(result<0){::printf("SESSION_WAIT_FAILED error=%lld\n",(long long)result);return 2;}
        if(status.outcome!=xos::process_outcome::exited || status.code<16)return status.outcome==xos::process_outcome::exited && status.code==0?0:1;
        if(status.code>16+127*8+7){::printf("SESSION_REQUEST_REJECTED\n");return 3;}
        const int request=static_cast<int>(status.code-16),id=request%8,bits=request/8;
        if(id<1 || id>3 || bits>127){::printf("SESSION_REQUEST_REJECTED\n");return 3;}
        ::snprintf(preferences,sizeof(preferences),"%d",bits);
        const char *app_args[]={nullptr,preferences};
        const auto app=launch_app(controller,apps[id],id==3?2:1,app_args,false);
        if(app<0){::printf("SESSION_APP_FAILED app=%d error=%lld\n",id,(long long)app);notice="Application could not start. See serial diagnostics.";continue;}
        ::printf("SESSION_APP_STARTED app=%d pid=%lld\n",id,(long long)app);
        if(xos::sdk::wait(static_cast<xos::u64>(app),status)<0)return 4;
        ::printf("SESSION_APP_ENDED app=%d kind=%u code=%lld\n",id,unsigned(status.outcome),(long long)status.code);
        notice=status.outcome==xos::process_outcome::exited && status.code==0 ? "Application closed. Welcome back." : "Application ended with an error. See serial diagnostics.";
    }
}

} // namespace mobius::legacy
