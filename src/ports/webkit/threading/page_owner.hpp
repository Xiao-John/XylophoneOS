// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include <cstdio>
#include <cstdlib>
#include <pthread.h>

namespace clarke {

// A page process enters WebCore exactly once. The 128 KiB startup stack is
// only large enough for JSC's soft reserve. Use the same stack as XOS jsc.
inline constexpr int page_owner_setup_failed = 12;
inline constexpr int page_owner_join_failed = 13;
inline constexpr int page_owner_no_result = 14;

inline int run_page_owner(int (&page_main)(int, char**), int argc, char** argv)
{
    struct invocation {
        int (*entry)(int, char**);
        int argc;
        char** argv;
        int result;
    } call { page_main, argc, argv, page_owner_no_result };

    pthread_attr_t attributes;
    int error = pthread_attr_init(&attributes);
    if (error) {
        std::fprintf(stderr, "ClarkE page owner attributes failed (%d)\n", error);
        return page_owner_setup_failed;
    }

    pthread_t thread;
    error = pthread_attr_setstacksize(&attributes, 1024 * 1024);
    if (!error)
        error = pthread_attr_setguardsize(&attributes, 4096);
    if (!error) {
        error = pthread_create(&thread, &attributes, [](void* argument) -> void* {
            auto& page = *static_cast<invocation*>(argument);
            page.result = page.entry(page.argc, page.argv);
            return argument;
        }, &call);
    }
    const int destroy_error = pthread_attr_destroy(&attributes);
    if (error) {
        std::fprintf(stderr, "ClarkE page owner startup failed (%d)\n", error);
        return page_owner_setup_failed;
    }

    void* completed = nullptr;
    // A failed join leaves the worker free to access call and argv. Never
    // unwind this stack or run process destructors with a live page.
    if (pthread_join(thread, &completed))
        std::_Exit(page_owner_join_failed);
    if (completed != &call)
        return page_owner_no_result;
    if (destroy_error) {
        std::fprintf(stderr, "ClarkE page owner attribute cleanup failed (%d)\n", destroy_error);
        return page_owner_setup_failed;
    }
    return call.result;
}

}
