// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <stdint.h>

static uint64_t word = 0x4090;
#ifdef XOS_D1_LARGE_BSS
static uint64_t scratch[4097 * 512];
#else
static uint64_t scratch[1024];
#endif
static uint64_t *const word_pointer = &word;

__attribute__((visibility("default")))
uint64_t d1_entry(uint64_t delta)
{
    uint64_t *target = *(uint64_t *const volatile *)&word_pointer;
    uint64_t index = delta & 1023;
#ifdef XOS_D1_LARGE_BSS
    /* Exercise the end of the large LOAD while retaining the same result. */
    index += sizeof(scratch) / sizeof(scratch[0]) - 1024;
#endif
    uint64_t previous = scratch[index];
    uint64_t result = *target + previous + delta;
    *target = result;
    scratch[index] = delta;
    return result;
}
