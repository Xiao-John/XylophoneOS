// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::loader {
// Bounded random access shared by boot, pinned-file and dynamic readers. The
// transport owns authentication, deadlines and any cursor policy. It returns
// the actual number of bytes copied, or its unchanged native error. Valid short
// replies advance only by the bytes received; EOF and oversized replies fail.
template <typename read_some>
i64 read_chunks(u64 size, u64 offset, u8* destination, u32 length, u32 maximum,
                read_some read, i64 malformed) {
    if (!maximum || malformed >= 0 || offset > size || length > size - offset ||
        (length && !destination)) { return malformed < 0 ? malformed : -1; }
    u32 done = 0;
    while (done < length) {
        const u32 remaining = length - done;
        const u32 amount = remaining < maximum ? remaining : maximum;
        const i64 received = read(offset + done, destination + done, amount);
        if (received < 0) { return received; }
        if (received == 0 || static_cast<u64>(received) > amount) { return malformed; }
        done += static_cast<u32>(received);
    }
    return 0;
}

inline constexpr u32 aligned_page_bytes = 4096;

// The caller owns the scratch buffer and publishes it only after success.
// At or beyond EOF, an aligned request leaves the scratch untouched.
template <typename read_some>
i64 read_aligned_page(u64 size, u64 offset, u8 (&scratch)[aligned_page_bytes],
                      u32 maximum, read_some read, i64 invalid, i64 malformed) {
    if (offset % aligned_page_bytes) return invalid;
    if (offset >= size) return 0;
    const u64 remaining = size - offset;
    const u32 valid = remaining < aligned_page_bytes ? static_cast<u32>(remaining) : aligned_page_bytes;
    const i64 result = read_chunks(size, offset, scratch, valid, maximum, read, malformed);
    if (result < 0) return result;
    for (u32 i = valid; i < aligned_page_bytes; ++i) scratch[i] = 0;
    return valid;
}
}
