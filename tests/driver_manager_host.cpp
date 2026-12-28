// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "driver_manager.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {
using namespace xos;
using namespace xos::driver;
constexpr u64 child_id = 123, controller = 21, token = 812345, channel = 701;
enum class fault { none, grant, channel_open, start, send, revoke, wait, stop_reply, rejected, delayed_exit };
struct scenario {
    const profile* spec;
    fault issue;
    bool building = false, exited = false, collected = false;
    u32 grants = 0, opens = 0, sends = 0, kills = 0, closes = 0, revokes = 0, waits = 0;
    u32 stop_requests = 0, endpoint_closes = 0;
    u64 now = 100;
} test{};

slot& launch_test(const profile& spec, fault issue, u32 image = 7) {
    owned = {};
    test = {&spec, issue};
    auto& item = &spec == &output ? owned.pcm : &spec == &probe ? owned.probe : owned.net;
    assert(owned.begin(item, &spec == &output ? 57 : 41, spec.mode));
    spawn(item, spec, image);
    return item;
}

i64 handle_device(const device_request& request) {
    if (request.operation == device_operation::revoke) {
        assert(request.object_token == token && !test.building && !test.revokes);
        ++test.revokes;
        if (test.issue == fault::revoke) return device_io;
        return test.issue == fault::start ? device_stale : 0;
    }
    assert(test.building && !test.grants && request.operation == device_operation::grant);
    ++test.grants;
    assert(request.input_length == sizeof(device_grant_input) && request.output_length == sizeof(device_output));
    const auto& input = *reinterpret_cast<const device_grant_input*>(request.input_address);
    const bool audio = test.spec == &output;
    assert(input.process_object == child_id && input.device_instance == (audio ? 57 : 41));
    const u64 required = device_right_query | device_right_mmio | device_right_dma;
    assert(input.rights == (audio ? required : required | device_right_irq));
    if (test.issue == fault::grant) return device_denied;
    reinterpret_cast<device_output*>(request.output_address)->token = token;
    return 0;
}

i64 handle_send(u64 handle, u64 data, u64 size) {
    if (handle == 90) {
        const auto& request = *reinterpret_cast<const net::message*>(data);
        assert(size == net::header_bytes && request.action == net::operation::stop);
        ++test.stop_requests;
        return 0;
    }
    assert(handle == channel && !test.building && test.opens && !test.sends);
    ++test.sends;
    if (test.spec == &output) {
        const auto& message = *reinterpret_cast<const pcm::bootstrap*>(data);
        assert(size == sizeof(message) && message.revision == pcm::version && message.grant == token);
    } else {
        const auto& message = *reinterpret_cast<const net::bootstrap*>(data);
        assert(size == sizeof(message) && message.version == net::version && message.grant == token);
    }
    return test.issue == fault::send || test.issue == fault::revoke || test.issue == fault::wait
        ? ipc_error_broken : 0;
}
}

namespace xos::sdk {
extern "C" i64 xos_launch_wait_hook(u64 child, process_status* status, u32 flags) {
    return syscall(sys_process_wait, child, reinterpret_cast<u64>(status), flags);
}

bool equal(const char* a, const char* b) { return !std::strcmp(a, b); }

i64 spawn_image_options(u32 image, u32 argc, const char* const* argv, const spawn_options& options) {
    assert(image == 7 && options.stdio[0] == -2 && !options.grant_spawn && !options.delegate_spawn_depth);
    assert(equal(argv[0], test.spec->image) && argc == (test.spec->argument ? 2 : 1));
    if (argc == 2) assert(equal(argv[1], test.spec->argument));
    assert(options.prepare_child && options.prepare_context);
    test.building = true;
    const i64 result = options.prepare_child(child_id, options.prepare_context);
    test.building = false;
    if (result) return result;
    return test.issue == fault::start ? process_error_state : i64(child_id);
}

i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    switch (number) {
    case sys_device: return handle_device(*reinterpret_cast<const device_request*>(first));
    case 6: return controller;
    case sys_channel:
        if (first == u64(channel_action::close)) {
            assert(!test.building && second == channel && !test.closes);
            ++test.closes;
            return test.issue == fault::start ? process_error_denied : 0;
        } else {
            assert(first == u64(channel_action::create) && test.building && test.grants && !test.opens);
            ++test.opens;
            const auto& request = *reinterpret_cast<const channel_create*>(second);
            assert(request.sender_pid == controller && request.receiver_pid == child_id);
            assert(request.capacity == (test.spec == &output ? sizeof(pcm::bootstrap) : sizeof(net::bootstrap)));
            return test.issue == fault::channel_open ? process_error_resources : i64(channel);
        }
    case 4: return handle_send(first, second, third);
    case 10:
        assert(first == child_id && test.sends && !test.kills);
        ++test.kills;
        test.exited = true;
        return 0;
    case sys_process_wait:
        assert(first == child_id && (third == process_wait_nonblocking || !third));
        ++test.waits;
        if (test.issue == fault::wait || test.collected) return process_error_denied;
        if (!test.exited) return process_error_would_block;
        test.collected = true;
        *reinterpret_cast<process_status*>(second) = {1, test.kills ? process_outcome::killed : process_outcome::exited,
                                                     child_id, test.kills ? -9 : 0, 0, 0, 0};
        return 0;
    case sys_clock_monotonic: return i64(test.now);
    case sys_sleep_until:
        assert(first > test.now && first <= 2000000100);
        test.now = first;
        return 0;
    case sys_ipc_name:
        assert(first == u64(ipc_name_action::connect) && equal(reinterpret_cast<const char*>(second), net::service_name));
        *reinterpret_cast<ipc_channel*>(third) = {90, 91};
        return 0;
    case sys_ipc_endpoint:
        if (first == u64(ipc_endpoint_action::close)) { ++test.endpoint_closes; return 0; }
        assert(first == u64(ipc_endpoint_action::query_peer));
        *reinterpret_cast<u64*>(third) = child_id;
        return 0;
    case sys_ipc_wait:
        assert(first == 91 && second == u64(ipc_wait_mode::receive_until) && third == 2000000100);
        return test.issue == fault::stop_reply ? thread_error_timeout : 0;
    case 5: {
        assert(first == 91 && test.stop_requests == 1);
        auto& response = *reinterpret_cast<net::message*>(second);
        response = {};
        response.version = net::version;
        response.sequence = 1;
        response.action = net::operation::stop;
        if (test.issue == fault::rejected) response.result = device_denied;
        else test.exited = test.issue != fault::delayed_exit;
        return net::header_bytes;
    }
    default: assert(false); return -1;
    }
}
}

int main() {
    for (const auto* spec : {&raw, &stack, &output, &probe}) {
        auto& item = launch_test(*spec, fault::none);
        assert(item.state == phase::starting && item.pid == child_id);
        assert(test.grants && test.opens && test.sends && !test.closes && !test.revokes);
        process_status status{};
        assert(wait_child(child_id, status, true) == process_error_would_block && item.active());
        test.exited = true;
        assert(!wait_child(child_id, status, true) && item.state == phase::exited);
        assert(item.status.pid == child_id && !item.pid && test.collected);
        refresh_exit(item);
        assert(test.waits == 2);
    }
    const auto& missing = launch_test(raw, fault::none, 0);
    assert(missing.state == phase::failed && sdk::equal(missing.stage, "image") && !test.grants);
    const auto& denied = launch_test(output, fault::grant);
    assert(denied.result == device_denied && sdk::equal(denied.stage, "grant") && !test.opens && !test.revokes);
    const auto& opening = launch_test(stack, fault::channel_open);
    assert(opening.result == process_error_resources && sdk::equal(opening.stage, "channel"));
    assert(test.revokes && !test.closes && !test.sends);
    const auto& starting = launch_test(raw, fault::start);
    assert(starting.state == phase::failed && starting.result == process_error_state && !starting.cleanup_pending);
    assert(test.revokes && test.closes && !test.kills && !test.sends);
    for (const auto issue : {fault::send, fault::revoke, fault::wait}) {
        auto& item = launch_test(raw, issue);
        assert(test.kills && test.revokes && test.closes && test.waits == 1);
        assert(item.result == ipc_error_broken && sdk::equal(item.stage, "bootstrap"));
        assert(item.cleanup_pending == (issue == fault::revoke));
        assert(item.awaiting_exit == (issue == fault::wait));
        assert(item.state == (issue == fault::send ? phase::failed : phase::uncertain));
        if (issue != fault::wait) assert(test.collected && item.status.code == -9 && !item.pid);
        if (issue == fault::revoke) assert(item.revoke_result == device_io);
        if (item.cleanup_pending || item.awaiting_exit) assert(!owned.begin(owned.pcm, 41, output.mode));
        if (issue == fault::wait) {
            assert(item.wait_result == process_error_denied && item.pid == child_id);
            test.issue = fault::none;
            process_status status{};
            assert(!wait_child(child_id, status, false));
            assert(!item.cleanup_pending && !item.awaiting_exit && !item.pid && item.state == phase::failed);
            assert(item.result == ipc_error_broken && sdk::equal(item.stage, "bootstrap"));
            assert(owned.begin(owned.pcm, 41, output.mode));
        }
    }
    auto& retry = launch_test(raw, fault::none);
    test.issue = fault::wait;
    assert(!refresh_exit(retry) && retry.state == phase::uncertain);
    test.issue = fault::rejected;
    assert(refresh_exit(retry) && retry.can_check());
    stop(retry);
    assert(!retry.stop_pending && retry.can_check() && sdk::equal(retry.stage, "stop_rejected"));
    assert(test.stop_requests == 1 && retry.result == device_denied);
    auto& stopped = launch_test(raw, fault::none);
    stop(stopped);
    assert(stopped.state == phase::exited && test.stop_requests == 1 && test.collected);
    auto& delayed = launch_test(raw, fault::delayed_exit);
    stop(delayed);
    assert(delayed.state == phase::uncertain && delayed.stop_accepted && test.now == 2000000100);
    stop(delayed);
    assert(test.stop_requests == 1 && !test.collected);
    test.exited = true;
    refresh_exit(delayed);
    assert(delayed.state == phase::exited && test.collected);
    auto& item = launch_test(raw, fault::stop_reply);
    stop(item);
    assert(item.stop_pending && item.state == phase::uncertain && item.result == device_timeout);
    assert(sdk::equal(item.stage, "stop_reply") && test.stop_requests == 1 && test.endpoint_closes == 2);
    stop(item);
    assert(test.stop_requests == 1 && !owned.begin(owned.net, 41, raw.mode));
    test.exited = true;
    refresh_exit(item);
    assert(item.state == phase::exited && item.stop_pending && test.collected && !item.pid);
    std::puts("driver_manager_host: grants, bootstrap, rollback, exit collection and stop replay passed");
}
