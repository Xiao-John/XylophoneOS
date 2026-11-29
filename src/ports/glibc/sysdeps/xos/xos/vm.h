/* SPDX-License-Identifier: Apache-2.0 */
#ifndef XOS_PUBLIC_VM_H
#define XOS_PUBLIC_VM_H 1
#include <stdint.h>

/* sys67 operation 6. Limits describe this kernel's admission policy; they
   do not grant physical pages. Hidden PROT_NONE backing remains committed. */
struct xos_vm_capacity_info
{
  uint32_t version, size;
  uint32_t anonymous_limit, anonymous_used, other_limit, other_used;
  uint64_t page_size, arena_begin, arena_end;
  uint64_t maximum_reservation, maximum_reserved, maximum_alignment, maximum_page_batch;
  uint64_t anonymous_reserved_bytes, anonymous_committed_bytes;
  uint64_t other_reserved_bytes, other_committed_bytes;
  uint64_t map_storage_bytes, reserved;
};
#ifdef __cplusplus
static_assert (sizeof (struct xos_vm_capacity_info) == 128, "XOS VM capacity ABI");
#else
_Static_assert (sizeof (struct xos_vm_capacity_info) == 128, "XOS VM capacity ABI");
#endif

#if !defined __x86_64__ || defined __ILP32__
# error "XOS VM query requires x86-64 LP64"
#endif
/* Raw native status, without changing errno: 0 success; -1 unsupported or
   invalid; -2 bad output; -4 COW preparation resources; -8 closing. An older
   kernel rejects operation 6; callers must not invent default live counts. */
static __inline__ int64_t
xos_vm_capacity (struct xos_vm_capacity_info *output)
{
  struct {
    uint32_t version, size, operation, flags;
    uint64_t address, length, alignment;
    uint32_t protection, reserved0;
    uint64_t reserved1, reserved2;
  } request = { 1, 64, 6, 0, (uintptr_t) output, sizeof (*output), 0, 0, 0, 0, 0 };
  int64_t result;
  __asm__ volatile ("int $0x80" : "=a" (result)
                    : "a" (67L), "D" (&request), "S" (0L), "d" (0L)
                    : "memory", "cc");
  return result;
}
#endif
