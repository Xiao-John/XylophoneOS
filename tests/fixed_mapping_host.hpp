// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <sys/mman.h>

// Darwin treats a non-fixed address as a hint. Each caller requires the
// exact address before using the mapping, without clobbering a live one.
#if defined(MAP_FIXED_NOREPLACE)
inline constexpr int host_no_replace = MAP_FIXED_NOREPLACE;
#elif defined(__APPLE__)
inline constexpr int host_no_replace = 0;
#else
#error "Host needs non-destructive fixed mapping support"
#endif
