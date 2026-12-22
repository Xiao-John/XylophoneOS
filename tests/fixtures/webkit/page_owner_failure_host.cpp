// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <pthread.h>

namespace {

enum class failure { guard, create, destroy, join };
failure selected;
int destroyed;
int started;
int joined;
pthread_mutex_t held = PTHREAD_MUTEX_INITIALIZER;

int set_guard(pthread_attr_t* attributes, size_t size)
{
    if (selected == failure::guard)
        return EINVAL;
    return pthread_attr_setguardsize(attributes, size);
}

int create_thread(pthread_t* thread, const pthread_attr_t* attributes,
    void* (*entry)(void*), void* argument)
{
    size_t stack = 0;
    size_t guard = 0;
    if (pthread_attr_getstacksize(attributes, &stack) || stack != 1024 * 1024
        || pthread_attr_getguardsize(attributes, &guard) || guard < 4096)
        std::_Exit(90);
    if (selected == failure::create)
        return EAGAIN;
    return pthread_create(thread, attributes, entry, argument);
}

int destroy_attributes(pthread_attr_t* attributes)
{
    ++destroyed;
    const int error = pthread_attr_destroy(attributes);
    return selected == failure::destroy ? EINVAL : error;
}

int join_thread(pthread_t thread, void** result)
{
    if (selected == failure::join)
        return EINVAL;
    ++joined;
    return pthread_join(thread, result);
}

int page_main(int, char**)
{
    ++started;
    if (selected == failure::join)
        pthread_mutex_lock(&held);
    return 0;
}

}

// Inject failures only at the entry point's pthread calls.
#define pthread_attr_setguardsize set_guard
#define pthread_create create_thread
#define pthread_attr_destroy destroy_attributes
#define pthread_join join_thread
#include "../../../src/ports/webkit/threading/page_owner.hpp"
#undef pthread_join
#undef pthread_attr_destroy
#undef pthread_create
#undef pthread_attr_setguardsize

int main(int argc, char** argv)
{
    const failure cases[] = { failure::guard, failure::create, failure::destroy };
    for (auto mode : cases) {
        selected = mode;
        destroyed = started = joined = 0;
        const int expected = mode == failure::destroy ? 1 : 0;
        if (clarke::run_page_owner(page_main, argc, argv) != clarke::page_owner_setup_failed
            || destroyed != 1 || started != expected || joined != expected)
            return 91;
    }

    // The owner cannot finish while the launcher holds this lock. A failed
    // join must terminate the process without returning or calling atexit.
    selected = failure::join;
    if (pthread_mutex_lock(&held) || std::atexit([] { std::_Exit(92); }))
        return 93;
    clarke::run_page_owner(page_main, argc, argv);
    return 94;
}
