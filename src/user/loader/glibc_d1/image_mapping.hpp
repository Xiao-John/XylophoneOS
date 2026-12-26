// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include <xos/elf.hpp>

namespace xos::glibc_d1 {
inline constexpr u32 mapped_image_max_loads = 64;
struct mapped_image {
    // The entry and LOAD coordinates are relative to bias.
    u64 bias, entry;
    const elf::segment* loads;
    u32 load_count;
};

// Resolve bytes at the matching file and virtual coordinates in one readable
// LOAD. The caller must validate the layout and map it before dereferencing.
inline const void* mapped_file_address(const mapped_image& image, u64 offset, u64 address, u64 bytes) {
    for (u32 index = 0; index < image.load_count; ++index) {
        const auto& load = image.loads[index];
        if ((load.permissions & map_read) != 0 && address >= load.address
            && bytes <= load.file_bytes && address - load.address <= load.file_bytes - bytes
            && offset >= load.offset && address - load.address == offset - load.offset) {
            return reinterpret_cast<const void*>(image.bias + address);
        }
    }
    return nullptr;
}

struct image_map_budget { u64 reservation_bytes, committed_bytes; };
struct file_slice { u64 address, file_offset, bytes; }; // Relative to image bias.
struct image_allocation { u64 start, bytes; u64 tail_start = 0, tail_bytes = 0; };
enum class image_map_error { none, layout, budget, reserve, commit, read, protect };

struct image_map_result {
    image_map_error error;
    i64 vm_error;
    // A nonzero rollback error requires termination of the bootstrap process.
    i64 rollback_error;
};

// Map a trusted, already verified layout, reading only the held object that
// supplied it. LOADs must be sorted and page-disjoint. The caller remains
// responsible for identity, ELF metadata, p_align above one page, the same
// read-only pin, relocation and RELRO. This operation is not runtime-ready.
// Call before starting another thread or running code from the image. The
// allocation must be empty and is filled only after all protections succeed.
image_map_result map_verified_image(const mapped_image& layout, u64 file_size,
                                    elf::read_exact_fn read, void* context,
                                    image_map_budget budget, image_allocation& allocation);

// Releases the whole reservation, including holes. On failure the caller
// retains the reservation and the native VM error is returned unchanged.
// A multi-batch release may have decommitted part of the image. The caller
// must not resume object execution after starting its release.
i64 release_image(image_allocation& allocation);

// Only the complete file-backed interior pages of one pure R LOAD are
// eligible. The caller owns the pager region and keeps it bound independently
// of both anonymous reservations.
bool valid_file_slice(const mapped_image& layout, const file_slice& slice);
image_map_result map_verified_split_image(const mapped_image& layout, u64 file_size,
    elf::read_exact_fn read, void* context, image_map_budget budget,
    const file_slice& slice, image_allocation& allocation);
}
