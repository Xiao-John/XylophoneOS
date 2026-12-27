// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "linux_descriptors.hpp"

namespace xos::mwh {

// Keep only the caller's vector layout across a park. The ring makes the
// whole transfer decision before copying, even for a wrapped atomic write.
class linux_pipe_vectors {
    struct element { u64 address, length; };
    static_assert(sizeof(element) == 16);
    element elements_[16]{};
    u32 count_ = 0;

public:
    i64 load(u64 address, u64 count, socket_copy copy, u64& length) {
        constexpr u64 upper = u64{1} << 47;
        if (count > 16) return -22;
        const auto bytes = count * sizeof(element);
        if (bytes && (!address || address >= upper || bytes > upper - address ||
                      copy(address, elements_, bytes, false) != static_cast<i64>(bytes))) return -14;
        length = 0;
        count_ = static_cast<u32>(count);
        for (u32 i = 0; i < count_; ++i) {
            const auto& part = elements_[i];
            if (part.length > 0x7fffffffffffffffULL - length) return -22;
            if (part.length && (!part.address || part.address >= upper || part.length > upper - part.address))
                return -14;
            length += part.length;
        }
        return 0;
    }

    i64 transfer(linux_description& endpoint, bool write, u64 length, socket_copy copy) const {
        auto transfer_part = [&](u64 offset, void* buffer, u64 amount, bool to_user) -> i64 {
            u64 done = 0;
            for (u32 i = 0; i < count_ && done < amount; ++i) {
                const auto& part = elements_[i];
                if (offset >= part.length) {
                    offset -= part.length;
                    continue;
                }
                const auto room = part.length - offset;
                const auto bytes = room < amount - done ? room : amount - done;
                if (copy(part.address + offset, static_cast<u8*>(buffer) + done, bytes, to_user) !=
                    static_cast<i64>(bytes)) return -14;
                offset = 0;
                done += bytes;
            }
            return static_cast<i64>(done);
        };
        return endpoint.is_socket() ? endpoint.socket_transfer_parts(write, length, transfer_part)
                                    : endpoint.pipe_transfer_parts(write, length, transfer_part);
    }
};
}
