// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Native consumer: link with matching glibc native support; guest execution is separate.
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <xos/mixed_wait.hpp>
#include <xos/mixed_wait_fd.hpp>
#include <xos/ipc_v1.hpp>
#include <xos/thread_abi.hpp>

using namespace xos;
namespace mw = xos::mixed_wait;
namespace {
u64 clock_now() { return static_cast<u64>(sdk::syscall(sys_clock_monotonic)); }
struct request_context { u64 endpoint; i64 result = -1; };
void* send_request(void* opaque) {
    auto& input = *static_cast<request_context*>(opaque);
    const u64 payload = 17;
    u64 reply = 0;
    ipc_v1_call request{};
    request.handle = input.endpoint; request.deadline_ns = clock_now() + 1000000000;
    request.send_buffer = reinterpret_cast<u64>(&payload); request.send_length = sizeof(payload);
    request.reply_buffer = reinterpret_cast<u64>(&reply); request.reply_capacity = sizeof(reply);
    input.result = ipc_v1::call(request);
    if (!input.result && (request.reply_length_out != sizeof(reply) || reply != 23)) input.result = -1;
    return nullptr;
}
struct cancellation_context { mw::context* wait; u64 id; i64 result = -1; };
struct notification_context { u64 signal; i64 result = -1; };
struct pipe_context { int descriptor; i64 result = -1; };
void* write_pipe(void* opaque) {
    auto& input = *static_cast<pipe_context*>(opaque);
    input.result = sdk::syscall(sys_sleep_until, clock_now() + 1000000);
    if (!input.result) {
        const char byte = 'q'; input.result = write(input.descriptor, &byte, 1) == 1 ? 0 : -1;
    }
    return nullptr;
}
void* signal_notification(void* opaque) {
    auto& input = *static_cast<notification_context*>(opaque);
    input.result = sdk::syscall(sys_sleep_until, clock_now() + 1000000);
    if (!input.result) input.result = ipc_v1::notification_signal(input.signal);
    return nullptr;
}
void* cancel_wait(void* opaque) {
    auto& input = *static_cast<cancellation_context*>(opaque);
    input.result = sdk::syscall(sys_sleep_until, clock_now() + 1000000);
    if (!input.result) input.result = input.wait->cancel(input.id);
    return nullptr;
}
}
#define REQUIRE(condition) do { if (!(condition)) { printf("FAIL F25 mixed wait line=%d\n", __LINE__); return 1; } } while (0)

int main(int argc, char** argv) {
    const bool terminal = argc == 2 && !strcmp(argv[1], "--terminal");
    REQUIRE(argc == 1 || terminal);
    mw::context wait;
    REQUIRE(wait.open() == 0);
    u64 endpoint = 0, endpoint_id = 0, timer_id = 0, id = 0;
    REQUIRE(ipc_v1::endpoint_create(ipc_v1_right_all, endpoint) == 0);
    REQUIRE(wait.add_endpoint(endpoint, endpoint_id) == 0);
    REQUIRE(wait.add_timer(clock_now() + 500000000, timer_id) == 0);
    REQUIRE(wait.start(clock_now() + 1000000000, id) == 0);
    request_context caller{endpoint}; pthread_t worker{};
    REQUIRE(pthread_create(&worker, nullptr, send_request, &caller) == 0);
    mw::event events[mw::max_sources]{};
    auto answer = wait.wait(id, events, mw::max_sources);
    REQUIRE(answer.state == mw::outcome::ready && answer.count == 1 &&
            events[0].registration == endpoint_id && events[0].kind == mw::event_kind::endpoint_ready);
    // Readiness did not consume the call: the normal authenticated receive/reply remains necessary.
    u64 payload = 0;
    ipc_v1_receive receive{};
    receive.handle = endpoint; receive.deadline_ns = clock_now() + 1000000000;
    receive.buffer = reinterpret_cast<u64>(&payload); receive.capacity = sizeof(payload);
    REQUIRE(ipc_v1::receive(receive) == 0 && receive.message_length_out == sizeof(payload) && payload == 17);
    payload = 23; ipc_v1_reply reply{};
    reply.reply_token = receive.reply_token_out; reply.buffer = reinterpret_cast<u64>(&payload); reply.length = sizeof(payload);
    REQUIRE(ipc_v1::reply(reply) == 0 && pthread_join(worker, nullptr) == 0 && caller.result == 0);
    REQUIRE(wait.remove(timer_id) == 0);
    REQUIRE(wait.add_timer(clock_now() + 1000000, timer_id) == 0);
    REQUIRE(wait.start(clock_now() + 100000000, id) == 0);
    answer = wait.wait(id, events, mw::max_sources);
    REQUIRE(answer.state == mw::outcome::ready && answer.count == 1 &&
            events[0].registration == timer_id && events[0].kind == mw::event_kind::timer);
    u64 note = 0, signal = 0, note_id = 0;
    REQUIRE(ipc_v1::notification_create(ipc_v1_notification_right_all, note) == 0);
    REQUIRE(ipc_v1::notification_delegate(note, sdk::pid(), 5,
            static_cast<u32>(ipc_v1_notification_right::signal), signal) == 0);
    REQUIRE(wait.add_notification(note, note_id) == 0);
    notification_context notification{signal};
    REQUIRE(wait.start(clock_now() + 1000000000, id) == 0);
    REQUIRE(pthread_create(&worker, nullptr, signal_notification, &notification) == 0);
    answer = wait.wait(id, events, mw::max_sources);
    REQUIRE(answer.state == mw::outcome::ready && answer.count == 1 &&
            events[0].registration == note_id && events[0].kind == mw::event_kind::notification && events[0].value == 5);
    REQUIRE(pthread_join(worker, nullptr) == 0 && notification.result == 0);
    REQUIRE(wait.remove(timer_id) == 0 && wait.add_timer(0, timer_id) == 0);
    REQUIRE(ipc_v1::notification_signal(signal) == 0 && wait.start(mw::immediate, id) == 0);
    answer = wait.wait(id, events, 1);
    REQUIRE(answer.state == mw::outcome::output_full && answer.required == 2 && !answer.count);
    REQUIRE(wait.start(mw::immediate, id) == 0);
    answer = wait.wait(id, events, mw::max_sources);
    REQUIRE(answer.state == mw::outcome::ready && answer.count == 2);
    bool badge_delivered = false;
    for (u32 index = 0; index < answer.count; ++index)
        badge_delivered = badge_delivered || (events[index].registration == note_id &&
            events[index].kind == mw::event_kind::notification && events[index].value == 5);
    REQUIRE(badge_delivered && wait.remove(note_id) == 0 && ipc_v1::notification_close(note) == 0);
    int descriptors[2]{}; u64 descriptor_id = 0;
    REQUIRE(pipe(descriptors) == 0 && mw::add_descriptor(wait, descriptors[0], POLLIN, descriptor_id) == 0);
    REQUIRE(wait.start(clock_now() + 1000000000, id) == 0);
    pipe_context pipe_writer{descriptors[1]};
    REQUIRE(pthread_create(&worker, nullptr, write_pipe, &pipe_writer) == 0);
    answer = wait.wait(id, events, mw::max_sources);
    REQUIRE(answer.state == mw::outcome::ready && answer.count == 1 &&
            events[0].registration == descriptor_id && events[0].kind == mw::event_kind::descriptor_ready &&
            (events[0].value & POLLIN));
    char byte = 0;
    REQUIRE(read(descriptors[0], &byte, 1) == 1 && byte == 'q');
    REQUIRE(pthread_join(worker, nullptr) == 0 && pipe_writer.result == 0);
    u64 terminal_id = 0;
    if (terminal) {
        REQUIRE(isatty(0) == 1);
        REQUIRE(mw::add_descriptor(wait, 0, POLLIN, terminal_id) == 0);
    }
    REQUIRE(wait.start(mw::infinite, id) == 0);
    cancellation_context cancellation{&wait, id};
    REQUIRE(pthread_create(&worker, nullptr, cancel_wait, &cancellation) == 0);
    answer = wait.wait(id, events, mw::max_sources);
    REQUIRE(answer.state == mw::outcome::cancelled && answer.count == 0);
    REQUIRE(pthread_join(worker, nullptr) == 0 && cancellation.result == 0);
    if (terminal) {
        // Run through the authenticated tty launcher. The guest harness sends
        // 'T' after this marker; ordinary input stays untouched until read().
        puts("F25_TERMINAL_WAIT_READY"); REQUIRE(fflush(stdout) == 0);
        REQUIRE(wait.remove(timer_id) == 0 && wait.add_timer(clock_now() + 3000000000, timer_id) == 0);
        REQUIRE(wait.start(clock_now() + 4000000000, id) == 0);
        answer = wait.wait(id, events, mw::max_sources);
        REQUIRE(answer.state == mw::outcome::ready && answer.count == 1 &&
                events[0].registration == terminal_id && events[0].kind == mw::event_kind::descriptor_ready &&
                events[0].value == POLLIN);
        REQUIRE(read(0, &byte, 1) == 1 && byte == 'T');
        puts("PASS F25 native terminal FD: readiness preserved UART input for normal read");
    }
    REQUIRE(wait.close() == 0 && ipc_v1::endpoint_close(endpoint) == 0 &&
            close(descriptors[0]) == 0 && close(descriptors[1]) == 0);
    puts("PASS F25 native mixed wait: IPC receive, timer, retained notification, leased pipe, blocked cancellation");
    return 0;
}
