/* SPDX-License-Identifier: Apache-2.0 */
#ifndef XOS_PUBLIC_THREAD_H
#define XOS_PUBLIC_THREAD_H 1
#include <stdint.h>
#include <xos/resource_capacity.h>
/* Select the native process thread budget before the first pthread_create.
   LIMIT includes the initial thread and lies in 4..32. Repeating the same
   selection is idempotent; the first successful worker reservation fixes it. Legacy
   pthread programs still select four. Return the raw native status: 0 on
   success, -2 invalid request, -6 incompatible enabled/closing state, -11 bad
   memory, -18 an occupied arena. This call does not change errno. */
static __inline__ long
xos_thread_configure (unsigned int limit)
{
  struct { uint32_t version, size; uint64_t reserved;
           uint32_t limit, reserved2; } request = { 1, 24, 0, limit, 0 };
  long result;
  __asm__ volatile ("int $0x80" : "=a" (result)
                    : "a" (52L), "D" (&request), "S" (1L), "d" (0L)
                    : "memory", "cc");
  return result;
}
/* Explicit high-arena profile. LIMIT includes the initial thread and lies in
   4..128. Legacy xos_thread_configure remains mode 1 and 4..32. */
static __inline__ long
xos_thread_configure_extended (unsigned int limit)
{
  struct { uint32_t version, size; uint64_t reserved;
           uint32_t limit, reserved2; } request = { 1, 24, 0, limit, 0 };
  long result;
  __asm__ volatile ("int $0x80" : "=a" (result)
                    : "a" (52L), "D" (&request), "S" (2L), "d" (0L)
                    : "memory", "cc");
  return result;
}
#endif
