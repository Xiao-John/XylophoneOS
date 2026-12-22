// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "application_files_service.hpp"
#include "block_backend.hpp"
#include <xos/sdk.hpp>

#if XOS_APPLICATION_VOLUME_BLOCKS
namespace xos::user::application_files {
namespace {
constexpr u64 first_block = XOS_APPLICATION_VOLUME_START;
constexpr u64 block_count = XOS_APPLICATION_VOLUME_BLOCKS;
static_assert(block_count >= 67 && first_block <= ~u64{0} / 8 &&
              block_count <= ~u64{0} / 8 - first_block);
bool region_ready;
bool open_region() {
    u64 sectors = 0;
    return block_backend::info(sectors) == 0 && !block_backend::read_only() &&
        sectors % 8 == 0 && first_block <= sectors / 8 && block_count <= sectors / 8 - first_block;
}
bool read(void*, u64 block, u8* bytes) {
    return region_ready && block < block_count &&
        block_backend::read((first_block + block) * 8, bytes, 8) == 0;
}
bool write(void*, u64 block, const u8* bytes) {
    return region_ready && block < block_count &&
        block_backend::write((first_block + block) * 8, bytes, 8) == 0;
}
bool flush(void*) { return region_ready && block_backend::sync() == 0; }
bool lookup(void*, u64 pid, actor& out) {
    for (u32 index = 0; index < file::max_sessions; ++index) {
        file_session_info peer{};
        if (sdk::syscall(sys_file_session, index, reinterpret_cast<u64>(&peer)) == 0 &&
            peer.pid == pid && peer.request_handle && peer.response_handle) {
            out = {peer.pid, peer.parent_pid, index, false};
            return true;
        }
    }
    return false;
}
constinit storage::volume volume({nullptr, block_count, read, write, flush});
constinit service files(volume, {nullptr, lookup});
wire::request incoming;
wire::response outgoing;
bool zero(const void* data, u32 size) {
    const auto* bytes = static_cast<const u8*>(data);
    for (u32 i = 0; i < size; ++i) if (bytes[i]) return false;
    return true;
}
}
bool native_ready() { return region_ready && files.mounted(); }
void native_suspend() { region_ready = false; files.invalidate(); }
storage::status native_recover() {
    native_suspend();
    region_ready = open_region();
    if (!region_ready) return storage::status::io_error;
    const auto result = files.mount();
    if (result != storage::status::ok) native_suspend();
    return result;
}
void native_start() { (void)native_recover(); }
void native_disconnect(u64 pid) { files.disconnect(pid); }
void native_request(actor source, const file::request& in, file::response& out) {
    out = {};
    out.magic = file::response_magic; out.version = file::abi_version; out.request_id = in.request_id;
    if (in.handle || in.flags || in.reserved || in.offset || in.name_length ||
        in.length != sizeof(incoming) || !zero(in.name, sizeof(in.name)) ||
        !zero(in.data + sizeof(incoming), sizeof(in.data) - sizeof(incoming))) {
        out.status_code = static_cast<i32>(file::status::invalid);
        return;
    }
    __builtin_memcpy(&incoming, in.data, sizeof(incoming));
    // Invalid or already-admitted mount requests must not touch the device.
    // The service still checks authority and refuses a healthy retained mount.
    if (source.bootstrap && !region_ready && incoming.version == wire::version &&
        incoming.size == sizeof(incoming) &&
        incoming.operation == static_cast<u16>(wire::action::mount) &&
        zero(&incoming.flags, sizeof(incoming) - __builtin_offsetof(wire::request, flags))) {
        region_ready = open_region();
        if (!region_ready) files.invalidate();
    }
    files.dispatch(source, incoming, outgoing);
    out.length = sizeof(outgoing);
    __builtin_memcpy(out.data, &outgoing, sizeof(outgoing));
}
}
#endif
