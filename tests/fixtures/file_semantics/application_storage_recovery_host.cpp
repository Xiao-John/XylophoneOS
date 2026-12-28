// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Actual Files dispatcher, native region adapter, service and SDK. Only the
// block provider and authenticated kernel/session transport are injected.
#include "ff.h"
unsigned recovery_fat_mounts;
FRESULT recovery_f_mount(FATFS* volume, const TCHAR* path, BYTE immediate) {
    if (volume && immediate) ++recovery_fat_mounts;
    return f_mount(volume, path, immediate);
}
#define f_mount recovery_f_mount
#define xos_file_fixture_external_syscall
#define main file_semantics_baseline_main
#include "file_semantics.cpp"
#undef main
#undef f_mount
#include <memory>
#include <xos/application_file.hpp>
#include "../../../src/user/services/application_files_service.hpp"

namespace {
namespace av = xos::user::application_volume;
namespace af = xos::application_file;
namespace afs = xos::user::application_files;
constexpr u64 app_first = XOS_APPLICATION_VOLUME_START, app_blocks = XOS_APPLICATION_VOLUME_BLOCKS;
std::vector<u8> volatile_bytes(app_blocks * 4096), durable_bytes(app_blocks * 4096);
unsigned queries, raw_reads, raw_writes, raw_flushes, quiesces, reopens, assertions;
unsigned lock_depth;
u32 caller, fat_token;
bool backend_open = true, backend_failed, fail_read, quarantined;
i64 stop_error, reopen_error;
user::block_backend::geometry backend_geometry{(app_first + app_blocks) * 8, app_first ? 512u : 4096u};
void check(bool value, const char* why) { ++assertions; require(value, why); }
bool raw_read(void*, u64 block, u8* out) {
    if (block >= app_blocks) return false;
    std::memcpy(out, volatile_bytes.data() + block * 4096, 4096); return true;
}
bool raw_write(void*, u64 block, const u8* in) {
    if (block >= app_blocks) return false;
    std::memcpy(volatile_bytes.data() + block * 4096, in, 4096); return true;
}
bool raw_flush(void*) { durable_bytes = volatile_bytes; return true; }
av::block_io backing_io() { return {nullptr, app_blocks, raw_read, raw_write, raw_flush}; }
struct io_count {
    unsigned query, read, write, flush, stop, reopen;
    bool operator==(const io_count&) const = default;
};
io_count counts() { return {queries, raw_reads, raw_writes, raw_flushes, quiesces, reopens}; }
u64 load64(const u8* bytes) {
    u64 value = 0;
    for (u32 i = 0; i < 8; ++i) value |= u64(bytes[i]) << (8 * i);
    return value;
}
u64 first_data_block() {
    auto root = std::make_unique<av::volume>(backing_io());
    check(root->recover() == av::status::ok, "inspect independently validated checkpoint");
    std::vector<u8> catalog(av::max_snapshot_bytes); u64 length = 0;
    check(root->read_snapshot(catalog.data(), catalog.size(), length) == av::status::ok &&
          length >= 216 && catalog[8] == 3, "fixture uses production paged catalog v3");
    u64 block = load64(catalog.data() + 64 + 112);
    for (u32 depth = 0; depth < 9; ++depth) {
        check(block < app_blocks && block != 0, "bounded persistent index path");
        block = load64(volatile_bytes.data() + block * 4096 + 64);
    }
    check(block < app_blocks && block != 0, "bounded actual payload block");
    return block;
}
}
namespace xos::user::block_backend {
block_observation::snapshot observe() {
    block_observation::snapshot sample{};
    sample.backend = block_observation::backend_nvme;
    sample.flags = backend_failed ? block_observation::failed : block_observation::ready;
    return sample;
}
i64 query_geometry(geometry& out) {
    ++queries; out = {};
    if (!backend_open || backend_failed) return block_error_io;
    out = backend_geometry; return 0;
}
i64 info(u64& sectors) { geometry value{}; const i64 result = query_geometry(value); sectors = value.sectors; return result; }
i64 read(u64 sector, void* out, u32 count) {
    ++raw_reads;
    check(count == 8 && sector % 8 == 0 && sector >= app_first * 8 && sector / 8 - app_first < app_blocks,
          "native reads are full aligned 4KiB blocks within the sealed region");
    return backend_open && !backend_failed && !fail_read &&
        raw_read(nullptr, sector / 8 - app_first, static_cast<u8*>(out)) ? 0 : block_error_io;
}
i64 write(u64 sector, const void* in, u32 count) {
    ++raw_writes;
    check(count == 8 && sector % 8 == 0 && sector >= app_first * 8 && sector / 8 - app_first < app_blocks,
          "native writes are full aligned 4KiB blocks within the sealed region");
    return backend_open && !backend_failed &&
        raw_write(nullptr, sector / 8 - app_first, static_cast<const u8*>(in)) ? 0 : block_error_io;
}
i64 sync() { ++raw_flushes; return backend_open && !backend_failed && raw_flush(nullptr) ? 0 : block_error_io; }
bool read_only() { return false; }
i64 quiesce() {
    ++quiesces;
    check(!afs::native_ready() && !mounted && recovery_failed,
          "all consumers are offline before stopping the device");
    check(!fat_token || !find_open(sessions[0], fat_token), "old FAT handle retired before stop");
    backend_open = false;
    if (stop_error) quarantined = true;
    return stop_error;
}
i64 reopen(geometry& out) {
    ++reopens; out = {};
    check(!backend_open && !afs::native_ready(), "fresh admission follows stopped consumers");
    if (quarantined || reopen_error) return block_error_io;
    backend_open = true; backend_failed = false; out = backend_geometry; return 0;
}
}
namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64) {
    if (number == sys_clock_monotonic) return 77;
    if (number == sys_file_session) {
        if (first >= file::max_sessions) return -2;
        *reinterpret_cast<file_session_info*>(second) = kernel_sessions[first];
    }
    return 0;
}
}
extern "C" void xos_file_session_lock() { check(!lock_depth++, "one SDK session lock"); }
extern "C" void xos_file_session_unlock() { check(lock_depth-- == 1, "release SDK session lock"); }
// Mach-O needs the fallback symbol. Only the full session exchange is valid here.
extern "C" xos::u32 xos_file_request_id() { std::abort(); }
extern "C" xos::i64 xos_file_session_lock_until(xos::u64 deadline) {
    check(deadline == 1000, "finite recovery deadline enters lock"); xos_file_session_lock(); return 0;
}
extern "C" xos::i64 xos_file_session_exchange(const xos::file::request* input, xos::file::response* output) {
    check(lock_depth == 1, "SDK exchange holds session lock");
    file::request request = *input; request.magic = request_magic; request.version = abi_version;
    handle(request, *output, sessions[caller], caller); return output->status_code;
}
extern "C" xos::i64 xos_file_session_exchange_until(const xos::file::request* input,
    xos::file::response* output, xos::u64 deadline) {
    check(deadline == 1000, "finite recovery deadline reaches transport");
    return xos_file_session_exchange(input, output);
}
int main(int argc, char** argv) {
    check(argc == 2, "FAT prefix fixture argument");
    if constexpr (app_first != 0) {
        FILE* image = std::fopen(argv[1], "rb"); check(image != nullptr, "open FAT fixture");
        std::fseek(image, 0, SEEK_END); media.resize(static_cast<size_t>(std::ftell(image))); std::rewind(image);
        check(std::fread(media.data(), 1, media.size(), image) == media.size(), "load real FAT prefix");
        std::fclose(image);
        check(media.size() == app_first * 4096, "FAT fixture and sealed prefix agree");
    }
    auto root = std::make_unique<av::volume>(backing_io());
    const u8 uuid[16]{1, 2, 3, 4};
    check(root->format(uuid) == av::status::ok, "format test media through production core");
    auto store = std::make_unique<av::file_store>(*root);
    check(store->initialize({1, 1}, 0770, 1) == av::status::ok, "initialize real application catalog");
    store.reset(); root.reset();
    mounted = false; recovery_failed = true;
    resource_bootstrap_channel = {23, 22};
    sessions[0] = client_session{101, 0, 22, 23, 0, false, {}};
    sessions[1] = client_session{102, 101, 24, 25, 0, false, {}};
    for (u32 i = 0; i < 2; ++i) {
        kernel_sessions[i].pid = sessions[i].pid; kernel_sessions[i].parent_pid = sessions[i].parent_pid;
        kernel_sessions[i].request_handle = sessions[i].request_handle;
        kernel_sessions[i].response_handle = sessions[i].response_handle;
    }
    afs::native_start(); check(afs::native_ready(), "native application region mounted without FAT");
    auto client = std::make_unique<af::client>(); auto control = std::make_unique<file::client>();
    check(client->set_deadline(1000) && control->set_deadline(1000), "set both SDK deadlines");
    af::file_info metadata{}; u32 old_handle = 0; u64 position = 0, sequence = 0;
    check(client->create("kept", 0640, metadata) == af::result::ok &&
          client->open("kept", af::access_read | af::access_write, old_handle, metadata) == af::result::ok &&
          client->write(old_handle, 0, "kept", 4, position) == af::result::ok &&
          client->clone(102, af::authority_all) == af::result::ok, "persist data and retain parent/child ownership");
    const auto old_identity = client->identity();
    const auto healthy = counts();
    check(control->recover_storage() == static_cast<i64>(status::busy) && counts() == healthy &&
          afs::native_ready() && !mounted, "healthy app-only consumer refuses reset without I/O or invalidation");
    check(client->fstat(old_handle, metadata) == af::result::ok &&
          client->identity().mount_generation == old_identity.mount_generation, "busy preserves live handle and epoch");
    af::request malformed{}; malformed.version = af::version; malformed.size = sizeof(malformed); malformed.mode = 1;
    malformed.operation = static_cast<u16>(af::action::mount); af::response reply{};
    const auto invalid_before = counts();
    check(control->application_exchange(malformed, reply) == 0 &&
          reply.result_code == static_cast<u32>(af::result::invalid) && counts() == invalid_before &&
          afs::native_ready(), "invalid mount cannot query hardware or take a healthy consumer offline");
    caller = 1; check(client->state(sequence) == af::result::ok, "busy preserved child authority"); caller = 0;

    backend_failed = true;
    const unsigned writes_before = raw_writes, flushes_before = raw_flushes, mounts_before = recovery_fat_mounts;
    check(control->recover_storage() == 0 && afs::native_ready() && !recovery_failed &&
          mounted == (app_first != 0) && quiesces == 1 && reopens == 1,
          "one stop and fresh admission recover exactly the configured consumers");
    check(raw_writes == writes_before && raw_flushes == flushes_before + 1 &&
          recovery_fat_mounts == mounts_before + (app_first != 0),
          "fresh root recovery uses its real barrier without replaying an old write or probing absent FAT");
    check(client->state(sequence) == af::result::ok && client->identity().mount_generation > old_identity.mount_generation &&
          !std::memcmp(client->identity().uuid, uuid, sizeof(uuid)), "fresh epoch preserves persistent UUID");
    check(client->fstat(old_handle, metadata) == af::result::bad_handle, "old parent token never revives");
    caller = 1; check(client->state(sequence) == af::result::denied, "fresh recovery revokes child authority"); caller = 0;
    u32 fresh_handle = 0; char data[8]{}; u32 actual = 0;
    check(client->open("kept", af::access_read, fresh_handle, metadata) == af::result::ok && fresh_handle > old_handle &&
          client->read(fresh_handle, 0, data, 4, actual) == af::result::ok && actual == 4 && !std::memcmp(data, "kept", 4),
          "new handle reads original committed bytes");

    const u64 damaged = first_data_block() * 4096;
    volatile_bytes[damaged] ^= 1;
    check(client->read(fresh_handle, 0, data, 4, actual) == af::result::corrupt && !afs::native_ready(),
          "payload hash failure makes service offline even when the volume root is valid");
    check(client->state(sequence) == af::result::recovery_required, "corrupt cached consumer cannot remain healthy");
    volatile_bytes[damaged] ^= 1;
    check(client->mount() == af::result::ok && afs::native_ready() &&
          client->fstat(fresh_handle, metadata) == af::result::bad_handle,
          "explicit remount after repaired media revokes corrupt retained handle");
    check(client->open("kept", af::access_read, fresh_handle, metadata) == af::result::ok &&
          client->read(fresh_handle, 0, data, 4, actual) == af::result::ok && !std::memcmp(data, "kept", 4),
          "recovery actually revalidates and rereads repaired content");
    if constexpr (app_first != 0) {
        seed_file("fat-kept", "fat", 3); const auto opened = open_path(sessions[0], "fat-kept", file::read_only);
        check(opened.status_code == 0, "open existing FAT consumer"); fat_token = opened.handle;
    }

    backend_failed = true; reopen_error = block_error_io;
    const auto denied = counts();
    check(control->recover_storage() == static_cast<i64>(status::io) && !afs::native_ready() && !mounted &&
          recovery_failed && quiesces == denied.stop + 1 && reopens == denied.reopen + 1 && raw_reads == denied.read,
          "fresh claim failure leaves every consumer offline without reading old media");
    reopen_error = 0; fail_read = true;
    const auto corrupt_mount = counts();
    check(control->recover_storage() == static_cast<i64>(status::io) && !afs::native_ready() && !mounted &&
          recovery_failed && !backend_open && quiesces == corrupt_mount.stop + 2 &&
          reopens == corrupt_mount.reopen + 1 && raw_reads > corrupt_mount.read,
          "post-admission volume error closes the fresh backend and suspends both consumers");
    check(raw_writes == corrupt_mount.write && raw_flushes == corrupt_mount.flush + 1,
          "failed read permits only the root-recovery barrier, never old writes or a cleanup flush");
    const auto offline = counts();
    check(client->state(sequence) == af::result::recovery_required && counts() == offline,
          "ordinary state cannot silently reopen a failed recovery");
    malformed.version = af::version; malformed.mode = 1;
    check(control->application_exchange(malformed, reply) == 0 &&
          reply.result_code == static_cast<u32>(af::result::invalid) && counts() == offline,
          "malformed offline mount cannot open a region before field validation");
    fail_read = false;
    check(control->recover_storage() == 0 && afs::native_ready() && backend_open,
          "later explicit administrative recovery uses a fresh successful admission");
    backend_failed = true; stop_error = block_error_io;
    const auto uncertain = counts();
    check(control->recover_storage() == static_cast<i64>(status::io) && !afs::native_ready() && !mounted &&
          recovery_failed && quarantined && quiesces == uncertain.stop + 1 && reopens == uncertain.reopen &&
          raw_reads == uncertain.read && raw_writes == uncertain.write && raw_flushes == uncertain.flush,
          "unproved stop never attempts fresh claim or any I/O");
    check(!lock_depth, "all SDK locks released");
    std::printf("APPLICATION_STORAGE_RECOVERY_PASS checks=%u layout=%s healthy_busy no_io revoke fresh_epoch corrupt_offline failure_closed no_replay\n",
                assertions, app_first ? "fat512+application" : "application4kn");
}
