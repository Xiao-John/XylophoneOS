// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/sdk.hpp>
#include <xos/device.hpp>
#include <xos/file_client.hpp>
#include <xos/thread_abi.hpp>

using namespace xos;
namespace {
constexpr u32 payload_bytes = 8193;
u8 expected[payload_bytes], received[payload_bytes];
bool authority_checks() {
    device_output out{};
    if (device::bootstrap_claim(out) != device_denied || out.token || out.address) return false;
    device_request request{};
    request.version = 1; request.size = sizeof(request); request.operation = device_operation::bootstrap_claim;
    request.output_address = reinterpret_cast<u64>(&out); request.output_length = sizeof(out);
    auto call = [&]() { return sdk::syscall(sys_device, reinterpret_cast<u64>(&request)); };
    request.object_token = 1;
    if (call() != device_invalid) return false;
    request.object_token = 0; request.input_address = reinterpret_cast<u64>(&out); request.input_length = 8;
    if (call() != device_invalid) return false;
    request.input_address = 0; request.input_length = 0; request.output_length -= 8;
    if (call() != device_invalid) return false;
    request.output_length = sizeof(out); request.deadline_ns = 1;
    if (call() != device_invalid) return false;
    request.deadline_ns = 0; request.flags = 1;
    return call() == device_invalid;
}
int failure(const char* stage) { sdk::print("BLOCK_BACKEND_FAIL "); sdk::print(stage); sdk::print("\n"); return 1; }
}
extern "C" int xos_user_main(const startup_info* startup) {
    if (!startup || startup->argc != 2) return failure("arguments");
    const auto* argv = reinterpret_cast<const char* const*>(startup->argv);
    const bool write = sdk::equal(argv[1], "write"), verify = sdk::equal(argv[1], "verify");
    const bool readonly = sdk::equal(argv[1], "readonly");
    if (!write && !verify && !readonly) return failure("mode");
    if (!authority_checks()) return failure("ordinary_process_authority");
    sdk::print("BLOCK_BACKEND_AUTHORITY_PASS\n");
    for (u32 index = 0; index < payload_bytes; ++index) expected[index] = static_cast<u8>(index * 29 + index / 509 + 7);
    file::client files;
    if (!files.set_deadline(static_cast<u64>(sdk::syscall(sys_clock_monotonic)) + 30000000000ull) || !files.init())
        return failure("files_init");
    if (write && (files.replace("/blkproof.bin", expected, payload_bytes) != 0 || files.sync() != 0))
        return failure("write_sync");
    if (readonly) {
        expected[0] ^= 0xff;
        const i64 denied = files.replace("/blkproof.bin", expected, payload_bytes);
        expected[0] ^= 0xff;
        if (denied != static_cast<i64>(file::status::read_only_volume))
            return failure("readonly_write_denied");
        if (files.sync() != 0) return failure("readonly_real_flush");
    }
    u32 bytes = 0;
    if (files.read_all("/blkproof.bin", received, payload_bytes, bytes) != 0 || bytes != payload_bytes)
        return failure("read_size");
    for (u32 index = 0; index < payload_bytes; ++index)
        if (received[index] != expected[index]) return failure("read_bytes");
    if (files.block_bench(16384) != static_cast<i64>(file::status::access_denied))
        return failure("ordinary_block_bench_authority");
    sdk::print(write ? "BLOCK_BACKEND_WRITE_PASS\n" : readonly ?
               "BLOCK_BACKEND_READONLY_PASS unchanged_bytes real_flush\n" : "BLOCK_BACKEND_REBOOT_READ_PASS\n");
    return 0;
}
