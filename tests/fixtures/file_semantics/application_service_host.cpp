// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Actual Files dispatcher, native application-region adapter and public SDK.
// Only the block provider and authenticated kernel/session transport are injected.
#define xos_file_fixture_external_syscall
#define main file_semantics_baseline_main
#include "file_semantics.cpp"
#undef main
#include <array>
#include <memory>
#include <xos/application_file.hpp>
#include "../../../src/user/services/application_files_service.hpp"
#include "../../../src/user/services/block_backend.hpp"

namespace {
namespace av = xos::user::application_volume;
namespace af = xos::application_file;
namespace service = xos::user::application_files;
constexpr u64 app_first = XOS_APPLICATION_VOLUME_START, app_blocks = XOS_APPLICATION_VOLUME_BLOCKS;
std::vector<u8> volatile_bytes(app_blocks * 4096), durable_bytes(app_blocks * 4096);
unsigned reads, writes, flushes, calls, assertions;
unsigned information_queries, quiesces, reopens;
i64 quiesce_result, reopen_result;
bool backend_available = true, backend_failed;
u32 caller;
unsigned lock_depth;
bool fail_flush;
enum class reply_fault { none, outer_length, outer_tail, version, reserved, result, length, identity, metadata };
reply_fault malformed;

void check(bool value, const char* why) { ++assertions; require(value, why); }
bool raw_read(void*, u64 block, u8* out) {
    if (block >= app_blocks) return false;
    std::memcpy(out, volatile_bytes.data() + block * 4096, 4096); return true;
}
bool raw_write(void*, u64 block, const u8* in) {
    if (block >= app_blocks) return false;
    std::memcpy(volatile_bytes.data() + block * 4096, in, 4096); return true;
}
bool raw_flush(void*) {
    ++flushes;
    if (fail_flush) { fail_flush = false; return false; }
    durable_bytes = volatile_bytes; return true;
}
af::request request_for(af::action action) {
    af::request out{}; out.version = af::version; out.size = sizeof(out);
    out.operation = static_cast<u16>(action); return out;
}
af::result raw_call(af::request inner) {
    file::client transport; af::response output{};
    if (transport.application_exchange(inner, output)) return af::result::transport_error;
    return static_cast<af::result>(output.result_code);
}
std::array<unsigned, 6> io_counts() {
    return {reads, writes, flushes, information_queries, quiesces, reopens};
}
}

namespace xos::user::block_backend {
block_observation::snapshot observe() {
    block_observation::snapshot out{};
    out.backend = block_observation::backend_virtio;
    out.flags = backend_failed ? block_observation::failed : block_observation::ready;
    return out;
}
i64 info(u64& sectors) {
    ++information_queries;
    return backend_available ? sdk::syscall(sys_block_info, reinterpret_cast<u64>(&sectors)) : block_error_no_device;
}
i64 query_geometry(geometry& out) {
    out = {};
    u64 sectors = 0;
    const i64 result = info(sectors);
    if (!result) out = {sectors, sector_bytes};
    return result;
}
i64 read(u64 sector, void* data, u32 count) {
    return backend_available ? sdk::syscall(sys_block_read, sector, reinterpret_cast<u64>(data), count) : block_error_no_device;
}
i64 write(u64 sector, const void* data, u32 count) {
    return backend_available ? sdk::syscall(sys_block_write, sector, reinterpret_cast<u64>(data), count) : block_error_no_device;
}
i64 sync() { return backend_available ? sdk::syscall(sys_block_sync) : block_error_no_device; }
bool read_only() { return false; }
i64 quiesce() {
    ++quiesces;
    check(!application_files::native_ready(), "application owner invalidated before device reset");
    backend_available = false;
    return quiesce_result;
}
i64 reopen(geometry& out) {
    ++reopens;
    out = {(app_first + app_blocks) * 8, 512};
    backend_available = !reopen_result;
    if (backend_available) backend_failed = false;
    return reopen_result;
}
}

namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    if (number == sys_block_info) {
        *reinterpret_cast<u64*>(first) = (app_first + app_blocks) * 8; return 0;
    }
    if (number == sys_block_read || number == sys_block_write) {
        check(third == 8 && first % 8 == 0 && first >= app_first * 8 &&
              first / 8 - app_first < app_blocks, "native I/O stays inside sealed 4KiB application region");
        if (number == sys_block_read) { ++reads;
            return raw_read(nullptr, first / 8 - app_first, reinterpret_cast<u8*>(second)) ? 0 : -1;
        }
        ++writes;
        return raw_write(nullptr, first / 8 - app_first, reinterpret_cast<const u8*>(second)) ? 0 : -1;
    }
    if (number == sys_block_sync) return raw_flush(nullptr) ? 0 : -1;
    if (number == sys_file_session) {
        if (first >= file::max_sessions) return -2;
        *reinterpret_cast<file_session_info*>(second) = kernel_sessions[first]; return 0;
    }
    if (number == sys_clock_monotonic) return 77;
    return 0;
}
}
extern "C" void xos_file_session_lock() { check(!lock_depth++, "one session lock"); }
extern "C" void xos_file_session_unlock() { check(lock_depth-- == 1, "release session lock"); }
// This fixture routes every call through the locked exchange, including on
// Mach-O where the optional fallback hook must resolve at link time.
extern "C" xos::u32 xos_file_request_id() { std::abort(); }
extern "C" xos::i64 xos_file_session_lock_until(xos::u64 deadline) {
    check(deadline == 1000, "original finite deadline enters session lock");
    xos_file_session_lock(); return 0;
}
extern "C" xos::i64 xos_file_session_exchange(const xos::file::request* input,
                                              xos::file::response* output) {
    check(lock_depth == 1, "application RPC owns session lock"); ++calls;
    file::request in = *input; in.magic = file::request_magic; in.version = file::abi_version;
    handle(in, *output, sessions[caller], caller);
    if (malformed == reply_fault::outer_length) --output->length;
    if (malformed == reply_fault::outer_tail) output->data[sizeof(af::response)] = 1;
    af::response inner{}; std::memcpy(&inner, output->data, sizeof(inner));
    if (malformed == reply_fault::version) ++inner.version;
    if (malformed == reply_fault::reserved) inner.reserved = 1;
    if (malformed == reply_fault::result) inner.result_code = static_cast<u32>(af::result::transport_error);
    if (malformed == reply_fault::length) inner.length = af::data_bytes + 1;
    if (malformed == reply_fault::identity) inner.identity.mount_generation = 0;
    if (malformed == reply_fault::metadata) inner.info.content_generation = 0;
    std::memcpy(output->data, &inner, sizeof(inner));
    return output->status_code;
}
extern "C" xos::i64 xos_file_session_exchange_until(const xos::file::request* input,
    xos::file::response* output, xos::u64 deadline) {
    check(deadline == 1000, "one finite deadline reaches transport");
    return xos_file_session_exchange(input, output);
}

int main(int argc, char** argv) {
    check(argc == 2, "recovery fixture image argument");
    FILE* image = std::fopen(argv[1], "rb");
    check(image != nullptr, "recovery image opened");
    std::fseek(image, 0, SEEK_END);
    original.resize(static_cast<size_t>(std::ftell(image)));
    std::rewind(image);
    check(std::fread(original.data(), 1, original.size(), image) == original.size(), "read recovery image");
    std::fclose(image);
    media = original;
    auto backing = std::make_unique<av::volume>(av::block_io{nullptr, app_blocks, raw_read, raw_write, raw_flush});
    const u8 uuid[16]{1, 2, 3, 4};
    check(backing->format(uuid) == av::status::ok, "format fixture through production core");
    auto files = std::make_unique<av::file_store>(*backing);
    check(files->initialize({1, 1}, 0770, 1) == av::status::ok, "initialize authenticated compatibility owner");
    files.reset(); backing.reset();
    mounted = false; recovery_failed = true;
    resource_bootstrap_channel = {23, 22};
    sessions[0] = client_session{101, 0, 22, 23, 0, false, {}};
    sessions[1] = client_session{102, 101, 24, 25, 0, false, {}};
    sessions[2] = client_session{103, 77, 26, 27, 0, false, {}};
    sessions[3] = client_session{104, 102, 28, 29, 0, false, {}};
    for (u32 i = 0; i < 4; ++i) {
        kernel_sessions[i].pid = sessions[i].pid;
        kernel_sessions[i].parent_pid = sessions[i].parent_pid;
        kernel_sessions[i].request_handle = sessions[i].request_handle;
        kernel_sessions[i].response_handle = sessions[i].response_handle;
    }
    service::native_start();
    auto client = std::make_unique<af::client>();
    check(client->set_deadline(1000), "set SDK deadline");
    u64 sequence = 0;
    check(client->state(sequence) == af::result::ok && sequence == 2 && !mounted,
          "application service works while FAT is unmounted");
    const auto initial_identity = client->identity();
    check(initial_identity.mount_generation && !std::memcmp(initial_identity.uuid, uuid, sizeof(uuid)),
          "wire exposes authenticated persistent UUID and mount generation");
    caller = 1;
    check(client->state(sequence) == af::result::denied && client->mount() == af::result::denied,
          "child gets no authority from parent identity alone");
    sessions[1].request_handle = 22;
    check(client->mount() == af::result::denied, "one bootstrap endpoint cannot authorize mount");
    sessions[1].request_handle = 24; sessions[1].response_handle = 23;
    check(client->mount() == af::result::denied, "other bootstrap endpoint cannot authorize mount");
    sessions[1].response_handle = 25;
    caller = 0;
    check(client->grant(103, af::authority_all) == af::result::denied, "only direct authenticated child can receive authority");
    check(client->grant(102, af::authority_read) == af::result::ok, "delegate explicit read authority");
    caller = 1;
    af::file_info info{};
    check(client->create("denied", 0640, info) == af::result::denied, "read grant cannot mutate");
    check(client->grant(104, af::authority_read) == af::result::denied, "nondelegable grant cannot be forwarded");
    caller = 0;
    check(client->grant(102, af::authority_all) == af::result::ok, "replace child authority");
    check(client->create("alpha", 0640, info) == af::result::ok && info.uid == 1 && info.gid == 1,
          "create uses trusted profile identity");
    const u64 identity = info.object_id;
    u32 opened = 0;
    check(client->open("alpha", af::access_read | af::access_write, opened, info) == af::result::ok, "open owned handle");
    u64 end = 0;
    constexpr u64 far = (1ULL << 32) + 4094;
    check(client->write(opened, far, "abcdef", 6, end) == af::result::ok && end == far + 6,
          "actual native wire preserves offsets beyond 4GiB");
    char bytes[16]{}; u32 actual = 0;
    const auto before_read = reads;
    check(client->read(opened, far - 2, bytes, 8, actual) == af::result::ok && actual == 8 &&
          bytes[0] == 0 && bytes[1] == 0 && !std::memcmp(bytes + 2, "abcdef", 6), "sparse holes read zero across pages");
    std::printf("APPLICATION_RPC_CROSS_PAGE_READS=%u\n", reads - before_read);
    check(reads - before_read == 11, "one verified nine-level path and two data pages per RPC");
    check(client->mount() == af::result::busy, "healthy mount cannot invalidate live descriptions");
    caller = 1;
    check(client->read(opened, far, bytes, 6, actual) == af::result::bad_handle, "knowing another session handle grants no access");
    caller = 0;
    check(client->clone(102, af::authority_all) == af::result::ok, "clone retains descriptions into verified child");
    check(client->chmod(opened, 0000) == af::result::ok, "change future open permissions");
    caller = 1;
    check(client->read(opened, far, bytes, 6, actual) == af::result::ok && !std::memcmp(bytes, "abcdef", 6),
          "inherited open keeps granted read access after chmod");
    u32 refused = 0;
    check(client->open("alpha", af::access_read, refused, info) == af::result::denied, "new open checks current permissions");
    caller = 0;
    check(client->chmod(opened, 0640) == af::result::ok, "restore owner permissions");
    check(client->rename("alpha", "renamed") == af::result::ok, "rename committed atomically");
    check(client->create("new", 0640, info) == af::result::ok && info.object_id > identity, "new object ID increases");
    const u64 replacement = info.object_id;
    check(client->rename("new", "renamed", true) == af::result::ok, "replace name while original is open");
    check(client->fstat(opened, info) == af::result::ok && info.object_id == identity &&
          (info.flags & af::info_unlinked), "old open retains original identity after replace");
    check(client->stat("renamed", info) == af::result::ok && info.object_id == replacement, "name resolves replacement identity");
    check(client->close(opened) == af::result::ok, "close parent retain");
    caller = 1;
    check(client->read(opened, far, bytes, 6, actual) == af::result::ok, "child retains unlinked bytes");
    caller = 0;
    check(client->grant(102, af::authority_read) == af::result::ok, "narrowing authority closes inherited handles");
    caller = 1;
    check(client->fstat(opened, info) == af::result::bad_handle, "revoked old token remains invalid");
    caller = 0;
    check(client->open("renamed", af::access_read | af::access_write, opened, info) == af::result::ok,
          "open replacement");
    check(client->write(opened, far, "persist", 7, end) == af::result::ok, "persist replacement data");
    check(client->truncate(opened, far + 3) == af::result::ok && client->truncate(opened, far + 7) == af::result::ok,
          "truncate and reextend");
    check(client->read(opened, far, bytes, 7, actual) == af::result::ok && actual == 7 &&
          !std::memcmp(bytes, "per\0\0\0\0", 7), "truncated tail never returns old data");
    const u32 old_token = opened;
    check(client->close(opened) == af::result::ok && client->sync() == af::result::ok, "last close and real barrier complete");
    check(client->mount() == af::result::ok, "new recovery epoch without live handles");
    const auto remounted_identity = client->identity();
    check(remounted_identity.mount_generation > initial_identity.mount_generation &&
          !std::memcmp(remounted_identity.uuid, uuid, sizeof(uuid)), "recovery advances mount generation but preserves UUID");
    check(client->fstat(old_token, info) == af::result::bad_handle, "mount invalidates old token");
    check(client->stat("renamed", info) == af::result::ok && info.object_id == replacement && info.size == far + 7,
          "cold metadata identity and full 64-bit size recover");
    caller = 1;
    check(client->state(sequence) == af::result::denied, "mount revokes previous authority grants");
    caller = 0;
    check(client->open("renamed", af::access_read, opened, info) == af::result::ok && opened > old_token,
          "fresh handle IDs never revive old token");
    check(client->read(opened, far, bytes, 7, actual) == af::result::ok && !std::memcmp(bytes, "per\0\0\0\0", 7),
          "cold content read uses actual block adapter");
    service::native_disconnect(101);
    check(client->fstat(opened, info) == af::result::bad_handle, "process disconnect retires all open handles");
    af::request invalid = request_for(af::action::state); invalid.data[9] = 1;
    check(raw_call(invalid) == af::result::invalid, "unused payload bytes rejected");
    file::request bad_outer = make_request(file::op::application_volume);
    bad_outer.length = sizeof(af::request); bad_outer.offset = 1;
    check(call(sessions[0], bad_outer).status_code == static_cast<i32>(file::status::invalid), "outer fields cannot smuggle identities or offsets");
    for (auto fault : {reply_fault::outer_length, reply_fault::outer_tail, reply_fault::version,
                       reply_fault::reserved, reply_fault::result, reply_fault::length, reply_fault::identity, reply_fault::metadata}) {
        malformed = fault; const auto saved = info;
        check(client->stat("renamed", info) == af::result::transport_error && !std::memcmp(&saved, &info, sizeof(info)),
              "SDK rejects malformed response without changing caller output");
    }
    malformed = reply_fault::none;
    const auto before = calls; fail_flush = true;
    check(client->sync() == af::result::outcome_unknown && calls == before + 1, "failed barrier is unknown and never automatically retried");
    check(client->state(sequence) == af::result::recovery_required, "uncertainty takes namespace offline");
    volatile_bytes = durable_bytes;
    check(client->mount() == af::result::ok && client->stat("renamed", info) == af::result::ok &&
          info.object_id == replacement, "explicit recovery restores durable namespace");

    check(client->open("renamed", af::access_read, opened, info) == af::result::ok &&
          client->grant(102, af::authority_read) == af::result::ok, "retain application owner before block recovery");
    const u32 prior_handle = opened;
    const auto prior_identity = client->identity();
    file::client administrator;
    check(administrator.set_deadline(1000), "storage recovery retains original deadline");
    const auto before_recovery = io_counts();
    caller = 1;
    check(administrator.recover_storage() == static_cast<i64>(file::status::access_denied) &&
          io_counts() == before_recovery, "unauthorized reset does not invalidate or operate the application owner");
    caller = 0;
    file::request invalid_recovery = make_request(file::op::storage_recover);
    check(call(sessions[0], invalid_recovery).status_code == static_cast<i32>(file::status::invalid) &&
          io_counts() == before_recovery, "reset without explicit invalidation has no effects");
    check(administrator.recover_storage() == static_cast<i64>(file::status::busy) &&
          io_counts() == before_recovery && service::native_ready() &&
          client->fstat(prior_handle, info) == af::result::ok,
          "healthy application consumer prevents reset even while FAT is unmounted");

    backend_failed = true;
    quiesce_result = block_error_io;
    check(administrator.recover_storage() == static_cast<i64>(file::status::io) &&
          quiesces == 1 && !reopens && !service::native_ready() &&
          client->state(sequence) == af::result::recovery_required,
          "unproved reset invalidates the application owner and leaves it offline");
    quiesce_result = 0;
    reopen_result = block_error_no_device;
    check(administrator.recover_storage() == static_cast<i64>(file::status::io) &&
          quiesces == 2 && reopens == 1 && !service::native_ready() &&
          client->state(sequence) == af::result::recovery_required,
          "failed fresh admission never restores old application state");
    reopen_result = 0;
    check(administrator.recover_storage() == 0 && quiesces == 3 && reopens == 2 && mounted && !recovery_failed,
          "fresh block admission and actual FatFs recovery succeed");
    if (!service::native_ready())
        check(client->mount() == af::result::ok, "explicit application remount after block recovery");
    check(client->state(sequence) == af::result::ok &&
          client->identity().mount_generation > prior_identity.mount_generation &&
          !std::memcmp(client->identity().uuid, prior_identity.uuid, sizeof(prior_identity.uuid)) &&
          client->fstat(prior_handle, info) == af::result::bad_handle,
          "new recovery epoch preserves UUID and refuses every old application handle");
    caller = 1;
    check(client->state(sequence) == af::result::denied, "block recovery also retires old authority grants");
    caller = 0;
    check(client->open("renamed", af::access_read, opened, info) == af::result::ok && opened > prior_handle &&
          client->close(opened) == af::result::ok, "fresh application open cannot reuse retired token");
    check(reads && writes && flushes && !lock_depth, "all native boundaries exercised and locks released");
    std::printf("F26_APPLICATION_SERVICE_PASS checks=%u authority native_region sparse64 retained_replace recovery sdk storage_reset\n", assertions);
}
