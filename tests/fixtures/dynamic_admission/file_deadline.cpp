// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/file_client.hpp>
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>
#include <cassert>
#include <cstdio>
#include <cstring>
using namespace xos;
namespace {
file::request request;
u32 write_reply;
u64 now = 100, observed_deadline = 0;
u32 sends = 0, waits = 0, receives = 0, sleeps = 0, yields = 0, clocks = 0;
constexpr u32 delayed_replies = 9000;
const char* scenario;
bool mode(const char* value) { return std::strcmp(scenario, value) == 0; }
bool unbounded() { return std::strncmp(scenario, "unbounded_", 10) == 0; }
bool delayed() { return mode("unbounded_delayed_commit") || mode("unbounded_legacy_commit"); }
bool invalid_reply(const char* value) {
    return mode(value) || (unbounded() && std::strcmp(scenario + 10, value) == 0);
}

void write_requests(file::client& client) {
    constexpr u32 handle = 0x12345678, offset = 0xffff0000;
    constexpr u32 full = file::request_data_size;
    u8 bytes[full + 2];
    for (u32 i = 0; i < sizeof(bytes); ++i) bytes[i] = static_cast<u8>(i % 255 + 1);
    // Seed a nonempty name, then reuse the same packet across shrinking writes.
    assert(client.begin_replace("/before", full) == 0);
    u32 sequence = sends;
    constexpr u32 lengths[] = {full, full - 1, 17, 1, 0};
    for (u32 length : lengths) {
        const u8* data = length ? bytes + 1 : nullptr;
        const auto check = [&](file::op operation, u32 expected_handle, u64 expected_offset) {
            file::request expected{};
            expected.magic = file::request_magic;
            expected.version = file::abi_version;
            expected.operation = static_cast<u16>(operation);
            expected.request_id = ++sequence;
            expected.handle = expected_handle;
            expected.offset = expected_offset;
            expected.length = length;
            if (length) std::memcpy(expected.data, data, length);
            assert(std::memcmp(&expected, &request, sizeof(request)) == 0);
        };
        write_reply = length;
        assert(client.write(handle, data, length) == length);
        check(file::op::write, handle, 0);
        data = length ? bytes + 2 : nullptr;
        assert(client.write_at(handle, data, length, offset) == length);
        check(file::op::write_at, handle, offset);
        write_reply = 0;
        data = length ? bytes : nullptr;
        assert(client.chunk_replace(offset, data, length) == 0);
        check(file::op::replace_chunk, 0, offset);
    }

    constexpr i64 invalid = static_cast<i64>(file::status::invalid);
    constexpr i64 io = static_cast<i64>(file::status::io);
    assert(client.write(handle, bytes, full + 1) == invalid);
    assert(client.write_at(handle, nullptr, 1, offset) == invalid);
    assert(client.chunk_replace(file::fat32_max_file_bytes, bytes, 1) == invalid);
    assert(sends == sequence);
    write_reply = 3;
    assert(client.write(handle, bytes, 4) == 3);
    assert(client.write_at(handle, bytes, 4, offset) == 3);
    assert(client.write(handle, bytes, 2) == io);
    assert(client.write_at(handle, bytes, 2, offset) == io);
    write_reply = 0;
    assert(client.write(handle, bytes, 1) == 0);
    assert(client.write_at(handle, bytes, 1, offset) == io);
    assert(sends == sequence + 6 && receives == sends);
}
}
namespace xos::sdk {
i64 syscall(u64 number, u64 a, u64 b, u64 c) {
    if (number == 6) return 77;
    if (number == 22) { auto* handles = reinterpret_cast<u32*>(a); handles[0] = 100; handles[1] = 101; return 0; }
    if (number == 46) { ++clocks; assert(!unbounded()); return static_cast<i64>(now++); }
    if (number == 47) { ++sleeps; now = a; return 0; }
    if (number == 3) { assert(mode("unbounded_legacy_commit")); ++yields; return 0; }
    if (number == 4) {
        assert(a == 100 && c == sizeof(request));
        request = *reinterpret_cast<const file::request*>(b);
        assert(request.request_id == ++sends);
        if (delayed() && sends == 1) assert(request.operation == static_cast<u16>(file::op::replace_commit));
        return mode("send_failure") ? -1 : 0;
    }
    if (number == 5) {
        assert(a == 101 && c == sizeof(file::response));
        ++receives;
        if (unbounded()) {
            if (delayed() && sends == 1 && receives <= delayed_replies) return process_error_would_block;
            if ((mode("unbounded_ready") && !waits) ||
                std::strncmp(scenario, "unbounded_wait_", 15) == 0) return process_error_would_block;
            if (mode("unbounded_closed")) return -1;
            if (mode("unbounded_recv_zero")) return 0;
            if (mode("unbounded_recv_unknown")) return -99;
        }
        if (mode("timeout") || mode("legacy_timeout") || ((mode("ready") || mode("at_deadline")) && !waits)) return -3;
        if (mode("closed")) return -1;
        auto& response = *reinterpret_cast<file::response*>(b);
        response = {};
        response.magic = file::response_magic;
        response.version = file::abi_version;
        response.request_id = request.request_id;
        response.value = write_reply;
        if (invalid_reply("bad_magic")) response.magic = 0;
        if (invalid_reply("bad_version")) ++response.version;
        if (invalid_reply("bad_sequence")) ++response.request_id;
        if (invalid_reply("bad_size")) return 1;
        if (invalid_reply("oversized_reply")) return sizeof(response) + 1;
        if (invalid_reply("bad_status")) response.status_code = -17;
        if (invalid_reply("positive_status")) response.status_code = 1;
        if (invalid_reply("bad_length")) response.length = sizeof(response.data) + 1;
        if (invalid_reply("bad_name")) response.name_length = sizeof(response.name);
        if (mode("unbounded_service_would_block") && sends == 1)
            response.status_code = static_cast<i32>(file::status::would_block);
        return sizeof(response);
    }
    if (number == sys_ipc_wait) {
        assert(a == 101 && b == 4);
        ++waits;
        if (observed_deadline) assert(observed_deadline == c); else observed_deadline = c;
        if (unbounded()) {
            assert(c == thread_deadline_infinite && sends == 1 && request.request_id == 1);
            assert(waits <= delayed_replies + 1);
            if (mode("unbounded_legacy_commit")) return process_error_invalid;
            if (mode("unbounded_wait_denied")) return process_error_denied;
            if (mode("unbounded_wait_broken")) return pipe_error_broken;
            if (mode("unbounded_wait_timeout")) return thread_error_timeout;
            if (mode("unbounded_wait_unknown")) return -99;
            if (mode("unbounded_wait_positive")) return 1;
            return 0;
        }
        if (mode("timeout")) return -13;
        if (mode("legacy_timeout")) return -2;
        if (mode("at_deadline")) now = c;
        return 0;
    }
    std::printf("unexpected syscall %llu\n", static_cast<unsigned long long>(number));
    assert(false); return -1;
}
}
int main(int argc, char** argv) {
    assert(argc == 2); scenario = argv[1];
    file::client first, second;
    assert(first.init() && second.init());
    assert(!first.set_deadline(1ULL << 63));
    if (unbounded()) {
        // Both calls begin with the real client's default zero deadline. The
        // delayed cases use the mutating commit operation and one request ID
        // throughout more empty observations than the former polling limit.
        const i64 result = delayed() ? first.commit_replace() : first.ping();
        const u32 initial_sends = sends;
        const bool success = delayed() || mode("unbounded_ready") || mode("unbounded_immediate");
        if (success || mode("unbounded_service_would_block")) {
            assert(result == (success ? 0 : static_cast<i64>(file::status::would_block)));
            assert(sends == 1);
            if (delayed()) {
                assert(receives == delayed_replies + 1 && waits == delayed_replies);
                assert(yields == (mode("unbounded_legacy_commit") ? delayed_replies : 0));
            } else {
                assert(waits == (mode("unbounded_ready") ? 1u : 0u));
                assert(yields == 0);
            }
            assert(second.ping() == 0 && sends == 2);
        } else {
            assert(result == static_cast<i64>(file::status::io) && sends == 1);
            const u32 received_before = receives;
            assert(first.init() && second.init());
            assert(first.abort_replace() == static_cast<i64>(file::status::io));
            assert(second.ping() == static_cast<i64>(file::status::io));
            assert(sends == 1 && receives == received_before && yields == 0);
            assert(waits == (std::strncmp(scenario, "unbounded_wait_", 15) == 0 ? 1u : 0u));
        }
        assert(!clocks && !sleeps);
        std::printf("PASS native_file_reply %s initial_sends=%u total_sends=%u waits=%u receives=%u yields=%u\n",
                    scenario, initial_sends, sends, waits, receives, yields);
        return 0;
    }
    const bool expired = mode("expired"), ready = mode("ready"), ordinary = mode("ordinary");
    assert(first.set_deadline(expired ? 1 : 1000000));
    const auto result = first.ping();
    const bool timeout = expired || mode("timeout") || mode("legacy_timeout") || mode("at_deadline");
    assert(result == (timeout ? file::transport_timeout : ready || ordinary ? 0 : -7));
    if (expired) {
        assert(!sends && first.set_deadline(2000000));
        assert(first.ping() == 0 && second.ping() == 0 && sends == 2);
    } else if (ready || ordinary) {
        assert(second.ping() == 0 && sends == 2);
        assert(waits == (ready ? 1U : 0U));
    } else {
        assert(sends == 1 && first.init() && second.init());
        assert(first.set_deadline(0));
        assert(first.ping() == -7 && second.ping() == -7 && sends == 1);
    }
    if (mode("legacy_timeout")) assert(sleeps && waits && observed_deadline == 1000000);
    if (ordinary) write_requests(first);
    std::printf("PASS native_file_deadline %s\n", scenario);
}
