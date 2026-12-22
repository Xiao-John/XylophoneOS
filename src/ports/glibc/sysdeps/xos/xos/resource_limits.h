/* SPDX-License-Identifier: Apache-2.0 */
#ifndef XOS_RESOURCE_LIMITS_H
#define XOS_RESOURCE_LIMITS_H 1

/* sys21 mode 1 is an explicit read-only extension. Mode 0 keeps the original
   supervisor-only process_stats layout. Counts below concern this process;
   system-wide values are admission ceilings, never reservations. */
#define XOS_RESOURCE_LIMITS_VERSION 1
#define XOS_RESOURCE_LIMITS_MODE 1
#define XOS_RESOURCE_THREADS_ENABLED 1
#define XOS_RESOURCE_THREADS_FIXED 2
#define XOS_RESOURCE_CLOSING 4
#define XOS_RESOURCE_EXTENDED_THREADS 8
struct xos_resource_limits {
    __UINT32_TYPE__ version, size;
    __UINT64_TYPE__ reserved;
    __UINT32_TYPE__ processes, system_threads, completions, process_threads;
    __UINT32_TYPE__ process_pages, owned_pages, owned_threads, flags;
    __UINT64_TYPE__ pid, image_generation;
};
#ifdef __cplusplus
static_assert(sizeof(struct xos_resource_limits) == 64);
#else
_Static_assert(sizeof(struct xos_resource_limits) == 64, "resource limits ABI");
#endif
#endif
