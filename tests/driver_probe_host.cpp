// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "driver_probe.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {
using namespace xos;
using driver_probe::kind;
constexpr u64 service_pid = 123, deadline = 3 * thread_tick_ns + 1;
enum class fault { none, delayed, rejected, absent, peer, malformed, late, lost, send_failed, handshake_lost, clock };
struct scenario {
    fault issue;
    u64 now = 1;
    u32 attempts = 0, closed = 0, sends = 0;
    const char* name = nullptr;
    bool stopping = false;
} test{};

i64 reply(u64 address) {
    const bool malformed = test.issue == fault::malformed;
    if (!std::strcmp(test.name, net2::service_name)) {
        auto& data = *reinterpret_cast<net2::message*>(address);
        data = {};
        data.version = net2::version; data.sequence = 1;
        data.action = net2::operation::information;
        net2::information info{1, 0, 12, 24, 1024, 2, 0, u32(malformed)};
        data.length = sizeof(info);
        std::memcpy(data.data, &info, sizeof(info));
        return net2::header_bytes + sizeof(info);
    }
    if (!std::strcmp(test.name, net::service_name)) {
        auto& data = *reinterpret_cast<net::message*>(address);
        data = {};
        data.version = net::version; data.sequence = 1;
        data.action = test.stopping ? net::operation::stop : net::operation::information;
        if (test.stopping && test.issue == fault::rejected) data.result = device_denied;
        data.length = test.stopping ? 0 : malformed ? 5 : 6;
        return net::header_bytes + data.length;
    }
    auto& data = *reinterpret_cast<pcm::message*>(address);
    data = {};
    data.revision = pcm::version; data.sequence = test.sends;
    data.action = test.sends == 1 ? pcm::operation::information :
                  test.stopping ? pcm::operation::stop : pcm::operation::status;
    data.object = malformed && test.sends == 2 ? 89 : 88;
    if (test.stopping && test.issue == fault::rejected) data.result = pcm::denied;
    if (test.stopping) return pcm::header_bytes;
    pcm::snapshot info{48000, 2, 1, 2048, 1, 4, 0, 0, 0, 0, 0, data.object};
    data.frames = sizeof(info);
    std::memcpy(data.data, &info, sizeof(info));
    return pcm::header_bytes + sizeof(info);
}
}

namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    switch (number) {
    case sys_clock_monotonic: return test.issue == fault::clock ? -1 : i64(test.now);
    case sys_sleep_until:
        assert(first > test.now && first <= deadline);
        test.now = first;
        return 0;
    case sys_ipc_name:
        assert(first == u64(ipc_name_action::connect));
        ++test.attempts;
        if (test.issue == fault::absent || (test.issue == fault::delayed && test.attempts == 1))
            return ipc_error_name_not_found;
        test.name = reinterpret_cast<const char*>(second);
        *reinterpret_cast<ipc_channel*>(third) = {41, 42};
        return 0;
    case sys_ipc_endpoint:
        if (first == u64(ipc_endpoint_action::close)) { ++test.closed; return 0; }
        assert(first == u64(ipc_endpoint_action::query_peer));
        *reinterpret_cast<u64*>(third) = test.issue == fault::peer && second == 42 ? service_pid + 1 : service_pid;
        return 0;
    case 4:
        assert(first == 41);
        ++test.sends;
        if (!std::strcmp(test.name, pcm::service_name)) {
            const auto& request = *reinterpret_cast<const pcm::message*>(second);
            assert(third == pcm::header_bytes && request.deadline == deadline && request.sequence == test.sends);
            assert(request.object == (test.sends == 1 ? 0 : 88));
            test.stopping = request.action == pcm::operation::stop;
        } else if (!std::strcmp(test.name, net::service_name)) {
            const auto& request = *reinterpret_cast<const net::message*>(second);
            assert(third == net::header_bytes && request.sequence == 1);
            test.stopping = request.action == net::operation::stop;
        }
        return test.issue == fault::send_failed && test.stopping ? ipc_error_broken : 0;
    case sys_ipc_wait:
        assert(first == 42 && second == u64(ipc_wait_mode::receive_until) && third == deadline);
        if ((test.issue == fault::lost && test.stopping) || test.issue == fault::handshake_lost)
            return thread_error_timeout;
        return 0;
    case 5:
        assert(first == 42);
        if (test.issue == fault::late) test.now = deadline;
        return reply(second);
    default: assert(false); return -1;
    }
}
}

int main() {
    using namespace xos::driver_probe;
    assert(check(kind::net_raw, 0, deadline) == process_error_invalid);
    assert(check(kind::net_raw, service_pid, thread_deadline_infinite) == process_error_invalid);
    assert(check(static_cast<kind>(99), service_pid, deadline) == process_error_invalid);
    assert(!test.attempts);
    for (const auto mode : {kind::net_stack, kind::net_raw, kind::pcm_output}) {
        const bool audio = mode == kind::pcm_output;
        const u32 sends = audio ? 2 : 1;
        test = {fault::delayed};
        assert(!check(mode, service_pid, deadline) && test.attempts == 2 && test.closed == 2 && test.sends == sends);
        test = {fault::absent};
        assert(check(mode, service_pid, deadline) < 0 && test.now == deadline && !test.sends);
        test = {fault::clock};
        assert(check(mode, service_pid, deadline) < 0 && !test.attempts);
        test = {fault::peer};
        assert(check(mode, service_pid, deadline) < 0 && test.closed == 2 && !test.sends);
        for (const auto issue : {fault::malformed, fault::late}) {
            test = {issue};
            assert(check(mode, service_pid, deadline) < 0 && test.closed == 2);
        }
        bool submitted = false;
        test = {fault::none};
        assert(!stop(mode, service_pid, deadline, submitted) && submitted && test.closed == 2 && test.sends == sends);
        bool rejected = false;
        test = {fault::rejected};
        assert(stop(mode, service_pid, deadline, submitted, &rejected) < 0 && submitted && rejected);
        test = {fault::lost};
        assert(stop(mode, service_pid, deadline, submitted, &rejected) < 0 && submitted && !rejected && test.sends == sends && test.closed == 2);
        test = {fault::send_failed};
        assert(stop(mode, service_pid, deadline, submitted) < 0 && !submitted && test.closed == 2);
        test = {fault::peer};
        assert(stop(mode, service_pid, deadline, submitted) < 0 && !submitted && !test.sends && test.closed == 2);
    }
    test = {fault::handshake_lost};
    bool submitted = true;
    assert(stop(kind::pcm_output, service_pid, deadline, submitted) == pcm::timeout && !submitted && test.sends == 1);
    std::puts("driver_probe_host: net2, raw, PCM authentication, deadlines and stop outcomes passed");
}
