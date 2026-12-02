/* SPDX-License-Identifier: Apache-2.0 */
#ifndef XOS_STARTUP_FD_CAPACITY_H
#define XOS_STARTUP_FD_CAPACITY_H 1

/* Optional ELF .xos.fd receiver metadata. Startup v3 wire stays the same. */
#define XOS_STARTUP_FD_CAPACITY_MAGIC 0x3150434446534f58ULL
#define XOS_STARTUP_FD_CAPACITY_VERSION 1U
#define XOS_STARTUP_FD_LEGACY_LIMIT 32U

typedef struct xos_startup_fd_capacity {
    __UINT64_TYPE__ magic;
    __UINT32_TYPE__ version, size;
    __UINT32_TYPE__ rows, fd_slots, object_slots, reserved;
} xos_startup_fd_capacity;

#if defined(__cplusplus)
static_assert(sizeof(xos_startup_fd_capacity) == 32);
#else
_Static_assert(sizeof(xos_startup_fd_capacity) == 32, "startup FD capacity");
#endif
#endif
