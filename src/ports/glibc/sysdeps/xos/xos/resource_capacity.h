/* SPDX-License-Identifier: Apache-2.0 */
#ifndef XOS_RESOURCE_CAPACITY_H
#define XOS_RESOURCE_CAPACITY_H 1
#include <xos/resource_profile.h>
/* System/SDK builds may select smaller budgets. These are admission ceilings,
   not eager allocations or ABI record sizes. Build matching system components
   together; applications retain the existing request and handle layouts. */
#ifndef XOS_PROCESS_CAPACITY
# define XOS_PROCESS_CAPACITY 64
#endif
#ifndef XOS_SYSTEM_THREAD_CAPACITY
# define XOS_SYSTEM_THREAD_CAPACITY 256
#endif
#ifndef XOS_DESCRIPTOR_CAPACITY
# define XOS_DESCRIPTOR_CAPACITY 256
#endif
/* Files protocol handles also serve native clients that do not use libc FDs. */
#ifndef XOS_FILE_HANDLE_CAPACITY
# define XOS_FILE_HANDLE_CAPACITY XOS_DESCRIPTOR_CAPACITY
#endif
/* Independent opens and content pins consume a service-wide description.
   Preserve the historical FD-derived default without coupling explicit quotas. */
#ifndef XOS_FILE_DESCRIPTION_CAPACITY
# define XOS_FILE_DESCRIPTION_CAPACITY (XOS_DESCRIPTOR_CAPACITY * 4)
#endif
#ifndef XOS_VMA_ANONYMOUS_CAPACITY
# define XOS_VMA_ANONYMOUS_CAPACITY 256
#endif
#ifndef XOS_VMA_OTHER_CAPACITY
# define XOS_VMA_OTHER_CAPACITY 512
#endif
#define XOS_CONFIGURABLE_THREAD_CAPACITY 32
/* Explicit sys52 mode 2 selects a separate high-address worker arena. */
#define XOS_EXTENDED_THREAD_CAPACITY 128
/* Files owns at most this many distinct inodes globally; aliases do not
   consume another FatFs lock. This is independent of per-process FDs. */
#ifndef XOS_FILE_OBJECT_CAPACITY
# define XOS_FILE_OBJECT_CAPACITY 256
#endif
#if XOS_PROCESS_CAPACITY < 8 || XOS_PROCESS_CAPACITY > 256
# error "process capacity must be in 8..256"
#endif
#if XOS_SYSTEM_THREAD_CAPACITY < 32 || XOS_SYSTEM_THREAD_CAPACITY > 1024
# error "system thread capacity must be in 32..1024"
#endif
#if XOS_DESCRIPTOR_CAPACITY < 32 || XOS_DESCRIPTOR_CAPACITY > 512 || XOS_DESCRIPTOR_CAPACITY % 32
# error "descriptor capacity must be a multiple of 32 in 32..512"
#endif
#if XOS_FILE_HANDLE_CAPACITY < 32 || XOS_FILE_HANDLE_CAPACITY > 512
# error "Files handle capacity must be in 32..512"
#endif
#if XOS_FILE_DESCRIPTION_CAPACITY < 32 || XOS_FILE_DESCRIPTION_CAPACITY > 2048
# error "Files description capacity must be in 32..2048"
#endif
#if XOS_FILE_OBJECT_CAPACITY < 32 || XOS_FILE_OBJECT_CAPACITY > 512
# error "file object capacity must be in 32..512"
#endif
#if XOS_VMA_ANONYMOUS_CAPACITY < 32 || XOS_VMA_ANONYMOUS_CAPACITY > 4096
# error "anonymous VMA capacity must be in 32..4096"
#endif
#if XOS_VMA_OTHER_CAPACITY < 32 || XOS_VMA_OTHER_CAPACITY > 4096
# error "other VMA capacity must be in 32..4096"
#endif
#endif
