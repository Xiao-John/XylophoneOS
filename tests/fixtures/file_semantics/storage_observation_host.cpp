// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Production Files dispatcher and SDK, with an instrumented block provider.
#define xos_file_fixture_external_syscall
#define main file_semantics_baseline_main
#include "file_semantics.cpp"
#undef main
#include <xos/file_client.hpp>
#include <xos/device_abi.hpp>

namespace {
block_observation::snapshot backend_sample{};
user::block_backend::geometry backend_geometry{128, 4096};
unsigned observations, geometry_queries, raw_reads, raw_writes, raw_flushes;
unsigned quiesces, reopens;
i64 quiesce_result, reopen_result;
u32 last_read_count;
i64 read_result;
u32 caller_session;
enum class reply_fault { none, old_service, length, version, flags, counts, geometry, result, tail };
reply_fault fault;
}
namespace xos::user::block_backend {
block_observation::snapshot observe() { ++observations; return backend_sample; }
i64 query_geometry(geometry& out) { ++geometry_queries; out = backend_geometry; return 0; }
i64 info(u64& out) { out = backend_geometry.sectors; return 0; }
i64 read(u64 sector, void* output, u32 count) {
    ++raw_reads; last_read_count = count;
    const u32 alignment = backend_geometry.logical_block_bytes / 512;
    require(count && count <= 8 && sector % alignment == 0 && count % alignment == 0 &&
            sector < backend_geometry.sectors && count <= backend_geometry.sectors - sector,
            "production benchmark issues only bounded aligned requests");
    if (!read_result) std::memset(output, 0, count * 512);
    return read_result;
}
i64 write(u64, const void*, u32) { ++raw_writes; return block_error_io; }
i64 sync() { ++raw_flushes; return 0; }
bool read_only() { return false; }
i64 quiesce() { ++quiesces; return quiesce_result; }
i64 reopen(geometry& out) { ++reopens; out = backend_geometry; return reopen_result; }
}
namespace xos::sdk {
i64 syscall(u64 number, u64, u64, u64) {
    return number == sys_clock_monotonic ? 77 : 0;
}
}
extern "C" void xos_file_session_lock() {}
extern "C" void xos_file_session_unlock() {}
// Mach-O needs the fallback symbol. Only the full session exchange is valid here.
extern "C" xos::u32 xos_file_request_id() { std::abort(); }
extern "C" xos::i64 xos_file_session_lock_until(xos::u64) { return 0; }
extern "C" xos::i64 xos_file_session_exchange(const xos::file::request* input,
                                              xos::file::response* output) {
    request request = *input;
    request.magic = request_magic; request.version = abi_version;
    handle(request, *output, sessions[caller_session], caller_session);
    if (fault == reply_fault::old_service) return static_cast<i64>(status::invalid);
    if (fault == reply_fault::length) --output->length;
    storage_snapshot sample{};
    std::memcpy(&sample, output->data, sizeof(sample));
    if (fault == reply_fault::version) ++sample.version;
    if (fault == reply_fault::flags) sample.flags |= 0x80000000;
    if (fault == reply_fault::counts) sample.completed = sample.submitted + 1;
    if (fault == reply_fault::geometry) sample.logical_block_bytes = 0;
    if (fault == reply_fault::result) sample.last_result = -100;
    std::memcpy(output->data, &sample, sizeof(sample));
    if (fault == reply_fault::tail) output->data[sizeof(sample)] = 1;
    return output->status_code;
}
extern "C" xos::i64 xos_file_session_exchange_until(const xos::file::request* input,
                                                    xos::file::response* output, xos::u64 deadline) {
    require(deadline != 0, "storage query retains finite SDK deadline");
    return xos_file_session_exchange(input, output);
}

int main(int argc, char** argv) {
    require(argc == 2, "recovery fixture image argument");
    FILE* image = std::fopen(argv[1], "rb");
    require(image != nullptr, "recovery image opened");
    std::fseek(image, 0, SEEK_END);
    original.resize(static_cast<size_t>(std::ftell(image)));
    std::rewind(image);
    require(std::fread(original.data(), 1, original.size(), image) == original.size(), "read recovery image");
    std::fclose(image);
    mounted = false; recovery_failed = true;
    resource_bootstrap_channel = {23, 22};
    sessions[0] = client_session{101, 0, 22, 23, 0, false, {}};
    sessions[1] = client_session{102, 101, 22, 24, 0, false, {}};
    backend_sample.backend = block_observation::backend_virtio;
    backend_sample.flags = block_observation::counters_known | block_observation::geometry_known |
        block_observation::failed | block_observation::result_known | block_observation::close_result_known;
    backend_sample.sectors = 128; backend_sample.logical_block_bytes = 4096;
    backend_sample.queue_capacity = 8; backend_sample.available_index = 4; backend_sample.used_index = 3;
    backend_sample.submitted = 4; backend_sample.completed = 3; backend_sample.failures = 2;
    backend_sample.flush_submitted = 2; backend_sample.flush_completed = 1;
    backend_sample.reset_attempts = 2; backend_sample.reset_completed = 1;
    backend_sample.last_result = backend_sample.last_close_result = device_unknown;

    const request query = make_request(op::storage_snapshot);
    require(call(sessions[1], query).status_code == static_cast<i32>(status::access_denied) && !observations,
            "request endpoint alone does not authorize storage diagnostics");
    sessions[1].request_handle = 25; sessions[1].response_handle = 23;
    require(call(sessions[1], query).status_code == static_cast<i32>(status::access_denied) && !observations,
            "response endpoint alone does not authorize storage diagnostics");
    request invalid = query; invalid.data[sizeof(invalid.data) - 1] = 1;
    require(call(sessions[0], invalid).status_code == static_cast<i32>(status::invalid) && !observations,
            "nonempty observation request is rejected before sampling");
    file::client client{}; require(client.set_deadline(1000), "set storage query deadline");
    storage_snapshot output{};
    require(client.query_storage(output) == 0 && output.version == 1 && output.size == 128 &&
            output.sampled_at_ns == 77 && output.logical_block_bytes == 4096 &&
            output.submitted == 4 && output.completed == 3 && output.failures == 2 &&
            output.last_close_result == device_unknown && (output.flags & storage_failed) &&
            !geometry_queries && !raw_reads && !raw_writes && !raw_flushes,
            "failed unmounted backend remains observable without any storage operation");
    const auto saved = output;
    caller_session = 1;
    require(client.query_storage(output) == static_cast<i64>(status::access_denied) &&
            !std::memcmp(&output, &saved, sizeof(output)), "SDK refusal preserves prior output");
    caller_session = 0;
    for (const auto injected : {reply_fault::old_service, reply_fault::length, reply_fault::version,
                               reply_fault::flags, reply_fault::counts, reply_fault::geometry,
                               reply_fault::result, reply_fault::tail}) {
        fault = injected;
        const i64 expected = static_cast<i64>(injected == reply_fault::old_service ? status::invalid : status::io);
        require(client.query_storage(output) == expected && !std::memcmp(&output, &saved, sizeof(output)),
                "malformed or old-service response preserves SDK output");
    }
    fault = reply_fault::none;
    backend_sample.backend = block_observation::backend_nvme;
    require(client.query_storage(output) == 0 && output.backend == storage_backend_nvme &&
            output.logical_block_bytes == 4096, "native SDK accepts the explicit NVMe provider kind");
    backend_sample = {};
    backend_sample.backend = block_observation::backend_ata;
    require(client.query_storage(output) == 0 && output.backend == storage_backend_ata && !output.flags &&
            !output.sectors && !geometry_queries, "ATA diagnostics report unobserved rather than fake zeros as health");
    std::puts("F27_STORAGE_OBSERVATION_PASS authority wire_validation failed_backend no_io");

    request bench = make_request(op::block_bench);
    bench.length = 1;
    const auto reads_before_denial = raw_reads;
    const auto geometry_before_denial = geometry_queries;
    auto response = call(sessions[1], bench);
    require(response.status_code == static_cast<i32>(status::access_denied) &&
            raw_reads == reads_before_denial && geometry_queries == geometry_before_denial,
            "ordinary benchmark request is denied before geometry or raw reads");
    response = call(sessions[0], bench);
    require(response.status_code == 0 && response.value == 1 && raw_reads == 1 && last_read_count == 8,
            "one requested byte reads a complete 4KiB logical block");
    bench.length = 4097;
    response = call(sessions[0], bench);
    require(response.status_code == 0 && response.value == 4097 && raw_reads == 3,
            "nonaligned benchmark tail uses a second complete 4KiB block");
    backend_geometry.sectors = 8;
    response = call(sessions[0], bench);
    require(response.status_code == static_cast<i32>(status::no_space) && raw_reads == 3,
            "rounded extent is checked before any disk read");
    backend_geometry = {128, 512};
    bench.length = 513;
    response = call(sessions[0], bench);
    require(response.status_code == 0 && response.value == 513 && last_read_count == 2,
            "512-byte benchmark behavior remains compatible");
    const auto before = raw_reads;
    read_result = block_error_io;
    response = call(sessions[0], bench);
    require(response.status_code == static_cast<i32>(status::io) && raw_reads == before + 1 &&
            !raw_writes && !raw_flushes, "read failure never causes retry, write, or flush");
    std::puts("F27_STORAGE_BENCH_PASS logical_4k rounded_tail bounds legacy_512");

    reset_media();
    sessions[0] = client_session{101, 0, 22, 23, 0, false, {}};
    sessions[1] = client_session{102, 101, 22, 24, 0, false, {}};
    request recovery = make_request(op::storage_recover);
    recovery.flags = storage_recovery_invalidate_handles;
    require(call(sessions[1], recovery).status_code == static_cast<i32>(status::access_denied) && !quiesces,
            "recovery requires both authenticated bootstrap endpoints");
    request bad = recovery; bad.flags = 0;
    require(call(sessions[0], bad).status_code == static_cast<i32>(status::invalid) && !quiesces,
            "invalidation must be explicit");
    require(client.recover_storage() == static_cast<i64>(status::busy) && !quiesces,
            "healthy mounted volume cannot be discarded by reset");
    seed_file("recover.txt", "kept", 4);
    const auto opened = open_path(sessions[0], "recover.txt", file::read_write);
    require(opened.status_code == 0, "open recovery fixture");
    const u32 generation_before = generations[0], inode_before = next_file_inode;
    backend_sample.flags = block_observation::failed;
    recovery_failed = true;
    require(client.recover_storage() == 0 && quiesces == 1 && reopens == 1 && mounted && !recovery_failed,
            "real FatFs remount and recovery complete after fresh admission");
    require(!find_open(sessions[0], opened.handle) && generations[0] == generation_before &&
            next_file_inode >= inode_before && read_file("recover.txt") == "kept",
            "old handles invalidated without replay and identity counters never rewind");
    const auto fresh = open_path(sessions[0], "recover.txt", file::read_only);
    require(fresh.status_code == 0 && fresh.handle > opened.handle, "new handle cannot revive old ID");
    recovery_failed = true; quiesce_result = block_error_io;
    require(client.recover_storage() == static_cast<i64>(status::io) && quiesces == 2 && reopens == 1 &&
            !mounted && recovery_failed && !find_open(sessions[0], fresh.handle),
            "unproved reset invalidates handles and never attempts reclaim");
    quiesce_result = 0; reopen_result = block_error_no_device;
    require(client.recover_storage() == static_cast<i64>(status::io) && !mounted && recovery_failed,
            "new grant denial never restores old mount");
    reopen_result = 0; backend_geometry.logical_block_bytes = 4096;
    require(client.recover_storage() == static_cast<i64>(status::not_supported) && !mounted,
            "4Kn never enters the fixed512 FAT adapter");
    std::puts("F27_STORAGE_RECOVERY_PASS bootstrap invalidation fresh_mount no_replay quarantine");
}
