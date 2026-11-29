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
}
