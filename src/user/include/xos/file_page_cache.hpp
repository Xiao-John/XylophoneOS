// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include <xos/execution.hpp>
#include <xos/file_client.hpp>

namespace xos::file_page_cache {
inline constexpr char helper_path[] = "/usr/bin/file_page_cache";
inline constexpr u32 max_ranges = 4;
inline constexpr u32 max_pages = 8;

struct range {
    u64 address;       // Zero selects an available virtual address.
    u64 file_offset;   // Page aligned.
    u64 bytes;         // Exact readable bytes, with zero padding in the last page.
    u32 source_handle; // Owned readable Files handle, without a writable alias.
};

struct stats {
    u64 hits, misses, fills, evictions;
    u32 resident_pages;
};

class mapping {
public:
    mapping() = default;
    ~mapping();
    mapping(const mapping&) = delete;
    mapping& operator=(const mapping&) = delete;

    // With the legacy SDK, construct from the main thread before starting
    // workers, with child construction authority. Authenticate the installed
    // helper with a caller-supplied image receipt. Startup/fault deadlines are
    // monotonic. This object and its Files/loader clients supply no locking:
    // serialize start/sample/unmap/close and all uses of the supplied client.
    // Workers may access established mappings; stop their accesses before
    // unmap/close. The helper remains single-threaded.
    i64 start(file::client& files, const execution::image_receipt& helper,
              const range* ranges, u32 count, u64 deadline_ns);
    u64 address(u32 index) const { return index < max_ranges ? ranges_[index].address : 0; }
    u64 provider_pid() const { return child_; }
    i64 unmap(u32 index);
    i64 sample(stats& output, u64 deadline_ns) const;
    // Release all ranges and reap the owned provider. The last unmap lets it exit.
    i64 close();

private:
    struct mapped_range { u64 address, length; };
    mapped_range ranges_[max_ranges]{};
    u64 child_ = 0;
    u64 control_ = 0;
};
}
