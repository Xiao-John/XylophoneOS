// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "block_backend.hpp"
#if XOS_BLOCK_NVME_INSTANCE
#include "../drivers/nvme_block.hpp"
#else
#include "../drivers/virtio_block.hpp"
#endif

#if XOS_BLOCK_VIRTIO_INSTANCE || XOS_BLOCK_NVME_INSTANCE
#if XOS_BLOCK_VIRTIO_INSTANCE && XOS_BLOCK_NVME_INSTANCE
#error "Select exactly one sealed userspace block backend"
#endif
namespace xos::user::block_backend {
namespace {
#if XOS_BLOCK_NVME_INSTANCE
namespace selected = nvme_block;
#else
namespace selected = virtio_block;
#endif
selected::driver storage;
bool attempted = false;
bool quiesced = false;
i64 error(i64 result) {
    if (!result) return 0;
    if (result == device_invalid) return block_error_invalid;
    if (result == device_denied) return block_error_denied;
    if (result == device_no_device || result == device_closed) return block_error_no_device;
    if (result == device_timeout) return block_error_timeout;
    // An in-flight timeout may already have modified storage. Files must fail
    // the operation, never present it as a safe retry or a successful sync.
    return block_error_io;
}
}
block_observation::snapshot observe() { return storage.observe(); }
i64 query_geometry(geometry& out) {
    out = {};
    if (!attempted) {
        attempted = true;
        const i64 result = storage.open(selected::native_transport());
        if (result) return error(result);
    }
    const i64 result = storage.check();
    if (result) return error(result);
    out = {storage.sectors(), storage.logical_block_bytes()};
    return 0;
}
i64 info(u64& sectors) {
    geometry current{};
    const i64 result = query_geometry(current);
    sectors = current.sectors;
    return result;
}
i64 read(u64 sector, void* data, u32 count) { return error(storage.read(sector, data, count)); }
i64 write(u64 sector, const void* data, u32 count) { return error(storage.write(sector, data, count)); }
i64 sync() { return error(storage.flush()); }
bool read_only() { return storage.read_only(); }
i64 quiesce() {
    attempted = true; // ordinary geometry queries cannot claim a closed disk
    quiesced = true;
    return error(storage.close());
}
i64 reopen(geometry& out) {
    out = {};
    if (!quiesced) return block_error_denied;
    const i64 result = storage.reopen(selected::native_transport());
    if (result) return error(result);
    quiesced = false;
    out = {storage.sectors(), storage.logical_block_bytes()};
    return 0;
}
}
#endif
