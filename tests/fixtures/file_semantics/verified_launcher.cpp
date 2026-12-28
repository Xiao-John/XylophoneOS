// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/execution.hpp>
#include <xos/file_client.hpp>
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>
#include "verified_input.hpp"

namespace {
using namespace xos;
u32 reads, reads_after_digest, snapshots;
u64 next_byte;
bool contiguous = true;

// Each of the image and the hello child fits independently. Their combined
// charge cannot fit the narrower domain, so a snapshot would prevent launch.
constexpr u64 image_pages = (u64{expected_image.size} + 4095) / 4096;
constexpr u64 spare_pages = image_pages < 48 ? 48 : image_pages;

i64 narrow_budget(u64 child, void*) {
    process_budget_snapshot state{};
    if (sdk::query_process_budget(child, state) != 0) return process_error_state;
    const process_budget_vector limits{2, state.attributed.pages + spare_pages, 2, 2, 0, 0};
    const auto result = sdk::set_process_budget(child, limits);
    if (result) return result;
    return sdk::syscall(sys_process_authority, child,
                        static_cast<u64>(process_authority_mode::copy_from_caller));
}

int run_limited() {
    const char* args[]{"/launcher.elf", "limited"};
    sdk::spawn_options options{};
    options.prepare_child = narrow_budget;
    const auto child = sdk::spawn_file_options(args[0], 2, args, options);
    if (child <= 0) return 10;
    process_status status{};
    if (sdk::wait(static_cast<u64>(child), status) != 0 ||
        status.outcome != process_outcome::exited) return 11;
    return status.code == 0 ? 0 : 13;
}
}

// Link the real SDK with --wrap on both positioned readers. Forward every
// call unchanged, including any second pass over ELF segments.
using snapshot_reader = xos::i64(xos::file::client*, xos::u32, void*, xos::u32, xos::u64,
                                 xos::file::pin_snapshot_source&);
extern "C" snapshot_reader original_snapshot __asm__("__real_" XOS_SNAPSHOT_SYMBOL);
extern "C" snapshot_reader observe_snapshot __asm__("__wrap_" XOS_SNAPSHOT_SYMBOL);
extern "C" xos::i64 observe_snapshot(xos::file::client* client, xos::u32 handle, void* output,
                                    xos::u32 length, xos::u64 offset, xos::file::pin_snapshot_source& source) {
    const auto result = original_snapshot(client, handle, output, length, offset, source);
    contiguous = contiguous && offset == next_byte && result == length && length;
    ++reads;
    ++snapshots;
    if (result > 0) next_byte += static_cast<xos::u64>(result);
    return result;
}
extern "C" xos::i64 original_read_at(xos::file::client*, xos::u32, void*, xos::u32, xos::u64)
    __asm__("__real_" XOS_READ_AT_SYMBOL);
extern "C" xos::i64 observe_read_at(xos::file::client*, xos::u32, void*, xos::u32, xos::u64)
    __asm__("__wrap_" XOS_READ_AT_SYMBOL);

extern "C" xos::i64 observe_read_at(xos::file::client* client, xos::u32 handle, void* output,
                                   xos::u32 length, xos::u64 offset) {
    const auto result = original_read_at(client, handle, output, length, offset);
    if (next_byte == expected_image.size) {
        ++reads_after_digest;
        return result;
    }
    contiguous = contiguous && offset == next_byte && result == length && length;
    ++reads;
    if (result > 0) next_byte += static_cast<xos::u64>(result);
    return result;
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace xos;
    if (!startup || startup->argc != 2 || !startup->argv) return 1;
    auto path = reinterpret_cast<const char* const*>(startup->argv)[1];
    if (sdk::equal(path, "budget")) return run_limited();
    const bool limited = sdk::equal(path, "limited");
    if (limited) {
        process_budget_snapshot state{};
        if (sdk::query_process_budget(sdk::pid(), state) != 0 ||
            state.owner_pid != sdk::pid() || state.limits.pages != state.usage.pages + spare_pages) return 12;
        path = "/good.elf";
    }
    const bool correct = sdk::equal(path, "/good.elf");
    if (!correct && !sdk::equal(path, "/altered.elf")) return 2;
    process_stats global{};
    if (sdk::syscall(sys_process_stats, reinterpret_cast<u64>(&global)) != process_error_denied) return 3;
    thread_stats before{}, after{};
    if (sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&before)) != 0) return 4;
    const char* args[]{path};
    const sdk::spawn_options options{};
    const auto child = execution::spawn_verified_file(path, 1, args, options, expected_image);
    if (correct) {
        if (child <= 0) {
            sdk::print("VERIFIED_LAUNCH_ERROR ");
            sdk::signed_decimal(child);
            sdk::print("\n");
            return 5;
        }
        process_status status{};
        if (sdk::wait(static_cast<u64>(child), status) != 0 ||
            status.outcome != process_outcome::exited || status.code != 0) return 6;
    } else if (child != process_error_denied) return 7;
    if (sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&after)) != 0 ||
        before.process_user_pages != after.process_user_pages) return 8;
    const bool bulk = !limited && expected_image.size >= file::pin_snapshot_bytes;
    const auto chunk = bulk ? file::pin_snapshot_bytes : file::response_data_size;
    if (!contiguous || next_byte != expected_image.size || (reads_after_digest != 0) != limited ||
        reads != (expected_image.size + chunk - 1) / chunk || snapshots != (bulk ? reads : 0)) return 9;
    sdk::print("VERIFIED_IO digest_reads="); sdk::decimal(reads);
    sdk::print(" digest_bytes="); sdk::decimal(next_byte);
    sdk::print(" followup_reads="); sdk::decimal(reads_after_digest);
    sdk::print(" snapshots="); sdk::decimal(snapshots); sdk::print("\n");
    if (limited) sdk::print("VERIFIED_STREAM budget\n");
    else sdk::print(correct ? "VERIFIED_SINGLE_PASS accepted\n" : "VERIFIED_SINGLE_PASS denied\n");
    return 0;
}
