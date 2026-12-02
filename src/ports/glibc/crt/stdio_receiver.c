/* SPDX-License-Identifier: Apache-2.0 */
#include <xos/resource_capacity.h>
#include <xos/startup_fd_capacity.h>

/* Force the libc startup FD receiver into each opted-in executable. */
extern const unsigned int __xos_file_startup_capabilities
    __attribute__((visibility("hidden")));

__attribute__((used, retain))
static const void *const file_runtime = &__xos_file_startup_capabilities;

__attribute__((used, section(".xos.exec")))
static const struct { unsigned long long magic; unsigned int version, size; }
receiver = { 0x3349424143455858ULL, 3, 16 };

__attribute__((used, section(".xos.fd"), aligned(8)))
static const xos_startup_fd_capacity fd_capacity = {
    XOS_STARTUP_FD_CAPACITY_MAGIC, XOS_STARTUP_FD_CAPACITY_VERSION,
    sizeof(xos_startup_fd_capacity), XOS_DESCRIPTOR_CAPACITY, XOS_DESCRIPTOR_CAPACITY,
    XOS_DESCRIPTOR_CAPACITY, 0
};
