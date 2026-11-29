/* SPDX-License-Identifier: Apache-2.0 */
#ifndef XOS_PUBLIC_RESOURCE_H
#define XOS_PUBLIC_RESOURCE_H 1
#include <xos/resource_limits.h>

/* Return the running kernel's limits, not the SDK's build-time defaults.
   A successful query grants no authority and reserves no capacity. Independent
   process-tree/service budgets still apply. Preserve OUTPUT on failure and
   return the raw native status without changing errno. */
static __inline__ long
xos_query_resource_limits (struct xos_resource_limits *output)
{
  if (output == 0)
    return -2;
  struct xos_resource_limits request = { 0 };
  request.version = XOS_RESOURCE_LIMITS_VERSION;
  request.size = sizeof request;
  long result;
  __asm__ volatile ("int $0x80" : "=a" (result)
                    : "a" (21L), "D" (&request), "S" (1L), "d" (0L)
                    : "memory", "cc");
  if (result == 0)
    {
      /* Older supervisor sys21 accepted ignored arguments and wrote only
         its 16-byte legacy result. Do not silently accept that as mode 1. */
      if (request.version != XOS_RESOURCE_LIMITS_VERSION
          || request.size != sizeof request || request.reserved != 0
          || request.pid == 0 || request.image_generation == 0
          || request.processes == 0 || request.system_threads == 0
          || request.process_threads == 0)
        return -2;
      *output = request;
    }
  return result;
}
#endif
