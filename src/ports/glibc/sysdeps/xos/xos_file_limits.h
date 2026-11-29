/* SPDX-License-Identifier: Apache-2.0 */
#ifndef XOS_GLIBC_FILE_LIMITS_H
#define XOS_GLIBC_FILE_LIMITS_H 1

/* All libc routes (file, console, terminal, pipe and socket) use this table.
   This is a private libc capacity, not a new kernel or files-service ABI. */
#include "xos/resource_capacity.h"
enum { xos_file_descriptor_limit = XOS_DESCRIPTOR_CAPACITY,
       xos_file_object_limit = XOS_DESCRIPTOR_CAPACITY };

#endif
