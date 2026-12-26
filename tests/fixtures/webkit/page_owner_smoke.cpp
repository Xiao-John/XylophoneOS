// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <cstdint>
#include <cstdio>
#if defined(__APPLE__)
#include <unistd.h>
#endif

namespace {

pthread_t launcher;
pthread_key_t owner_key;
int cleanups;
int expected_result;
char path[] = "/page.html";
char program[] = "page.elf";
char* arguments[] = { program, path, nullptr };

bool stack_matches()
{
    const auto self = pthread_self();
#if defined(__APPLE__)
    // Darwin's reported range can include up to one page of alignment
    // padding. The host test checks the exact requested size before launch.
    const auto end = reinterpret_cast<std::uintptr_t>(pthread_get_stackaddr_np(self));
    const auto size = pthread_get_stacksize_np(self);
    if (size < 1024 * 1024 || size - 1024 * 1024 >= static_cast<size_t>(getpagesize()))
        return false;
    const auto begin = end - size;
#else
    pthread_attr_t attributes;
    if (pthread_getattr_np(self, &attributes))
        return false;
    void* base = nullptr;
    size_t size = 0;
    size_t guard = 0;
    const bool valid = !pthread_attr_getstack(&attributes, &base, &size)
        && !pthread_attr_getguardsize(&attributes, &guard) && guard >= 4096;
    if (pthread_attr_destroy(&attributes) || !valid || !base || size != 1024 * 1024)
        return false;
    const auto begin = reinterpret_cast<std::uintptr_t>(base);
#endif
    const auto here = reinterpret_cast<std::uintptr_t>(&self);
    return here >= begin && here - begin < size;
}

void cleanup(void* token)
{
    if (token == path && !pthread_equal(launcher, pthread_self()))
        ++cleanups;
}

int page_main(int argc, char** argv)
{
    if (argc != 2 || argv != arguments || argv[1] != path || argv[2]
        || pthread_equal(launcher, pthread_self()) || !stack_matches()
        || pthread_setspecific(owner_key, path))
        return 21;
    if (expected_result == clarke::page_owner_no_result)
        pthread_exit(nullptr);
    return expected_result;
}

}

int main()
{
    launcher = pthread_self();
    if (pthread_key_create(&owner_key, cleanup))
        return 1;
    const int outcomes[] = { 0, 11, clarke::page_owner_no_result, 0 };
    int completed = 0;
    for (int outcome : outcomes) {
        expected_result = outcome;
        const int actual = clarke::run_page_owner(page_main, 2, arguments);
        ++completed;
        if (actual != outcome || cleanups != completed || pthread_getspecific(owner_key)) {
            std::fprintf(stderr, "page owner case=%d result=%d cleanups=%d\n", completed, actual, cleanups);
            return 2;
        }
    }
    if (pthread_key_delete(owner_key))
        return 3;
    std::puts("CLARKE_PAGE_OWNER_PASS stack=1048576 cleanups=4");
    return 0;
}
