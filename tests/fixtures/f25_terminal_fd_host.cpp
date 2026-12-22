// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Actual mixed wait, FD leases, terminal bridge and client; only traps/peer are injected.
#define F25_MIXED_WAIT_NO_MAIN
#include "f25_mixed_wait_host.cpp"
#include <xos/mixed_wait_fd.hpp>
#include <xos/channel_io.hpp>
#include <xos/terminal_client.hpp>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include "xos_file_runtime.h"
#include "xos_terminal_runtime.h"

namespace terminal_model {
using model::need;
alignas(16) unsigned char startup_area[4096]{};
terminal::response response{};
std::vector<terminal::request> accepted;
std::vector<u8> input;
std::vector<u64> channel_deadlines;
std::function<void()> on_read;
u64 next_sequence = 1;
unsigned queries = 0, reads = 0, writes = 0, closes = 0, enumerations = 0, forks = 0, replies = 0;
bool pending = false, visible = false, hold_queries = false, timeout_barrier = false;
bool send_full = false, corrupt_reply = false, service_dead = false, in_mixed_wait = false;

i64 trap(u64 number, u64 first, u64 second, u64 third) {
    if (number == sys_channel) {
        const auto action = static_cast<channel_action>(first);
        if (action == channel_action::enumerate) {
            ++enumerations;
            if (second >= 2) return thread_error_not_found;
            *reinterpret_cast<channel_info*>(third) = {channel_version, sizeof(channel_info),
                second ? 11U : 10U, second ? channel_receive : channel_send, 2, 1};
            return 0;
        }
        if (action == channel_action::close) {
            need(second == 10 || second == 11, "only original terminal pair is closed");
            ++closes;
            if (second == 11) pending = false;
            return 0;
        }
        if (action == channel_action::fork_pair) {
            need(!pending, "fork derivation waits for prior readiness reply");
            auto& pair = *reinterpret_cast<channel_fork_pair*>(second);
            need(pair.child_pid == 78 && pair.source_send == 10 && pair.source_receive == 11,
                 "fork uses authenticated original pair");
            pair.child_send = 12; pair.child_receive = 13; ++forks; return 0;
        }
        need(action == channel_action::wait && (second == 10 || second == 11), "known terminal channel action");
        need(!in_mixed_wait, "mixed probe never enters a blocking channel wait");
        channel_deadlines.push_back(third);
        if (service_dead) return process_error_denied;
        if (second == 11 && pending && !visible) {
            if (timeout_barrier) {
                need(third != mw::infinite && third > model::clock, "barrier retains a finite caller deadline");
                model::clock = third; return thread_error_timeout;
            }
            visible = true;
        }
        return 0;
    }
    if (number == 4 && first == 10) {
        need(third == sizeof(terminal::request), "unchanged terminal request layout");
        if (service_dead) return process_error_denied;
        if (send_full) { send_full = false; return sdk::ipc_error_full; }
        need(!pending, "only one accepted request owns the response channel");
        const auto& request = *reinterpret_cast<const terminal::request*>(second);
        need(request.version == terminal::version && request.size == sizeof(request) &&
             request.sequence == next_sequence++, "accepted wire sequences are unique and contiguous");
        accepted.push_back(request); pending = true; visible = true;
        response = {}; response.version = terminal::version; response.size = sizeof(response);
        response.sequence = request.sequence;
        const auto operation = static_cast<terminal::operation>(request.operation);
        if (operation == terminal::operation::wait_readable) {
            need(!request.length && !request.deadline_ns, "probe reuses read-only operation 15 with zero service deadline");
            ++queries; visible = !hold_queries;
            // Sample when the peer processes the query, independently of reply delivery.
            response.result = input.empty() ? thread_error_timeout : 1;
        } else if (operation == terminal::operation::read_mode) {
            if (on_read) { auto callback = std::move(on_read); on_read = {}; callback(); }
            ++reads;
            if (request.length && !input.empty()) {
                response.result = response.length = 1; response.data[0] = input.front(); input.erase(input.begin());
            }
        } else if (operation == terminal::operation::write_until) {
            ++writes; response.result = request.length;
        } else {
            need(operation == terminal::operation::fork_attach && request.length == sizeof(terminal::session_channels),
                 "only explicit fork is a new terminal request");
        }
        return 0;
    }
    if (number == 5 && first == 11) {
        need(third == sizeof(terminal::response), "unchanged terminal response layout");
        if (service_dead) return process_error_denied;
        if (!pending || !visible) return sdk::ipc_error_empty;
        auto copy = response;
        if (corrupt_reply) { ++copy.sequence; corrupt_reply = false; }
        std::memcpy(reinterpret_cast<void*>(second), &copy, sizeof(copy));
        pending = false; return sizeof(copy);
    }
    if (number == sys_ipc_v1 && first == static_cast<u64>(ipc_v1_action::receive)) {
        auto& request = *reinterpret_cast<ipc_v1_receive*>(second);
        auto& endpoint = model::object_for(request.handle);
        need(endpoint.ready && request.capacity == sizeof(u64), "normal receive follows mixed endpoint observation");
        endpoint.ready = false; *reinterpret_cast<u64*>(request.buffer) = 17;
        request.message_length_out = sizeof(u64); request.reply_token_out = 99; return 0;
    }
    if (number == sys_ipc_v1 && first == static_cast<u64>(ipc_v1_action::reply)) {
        const auto& request = *reinterpret_cast<const ipc_v1_reply*>(second);
        need(request.reply_token == 99 && request.length == sizeof(u64), "ordinary authenticated reply is separate");
        ++replies; return 0;
    }
    need(false, "unexpected terminal fixture syscall"); return -1;
}

mw::result collect(mw::context& wait, u64 id, mw::event* events, u32 capacity = mw::max_sources) {
    in_mixed_wait = true;
    const auto result = wait.wait(id, events, capacity);
    in_mixed_wait = false;
    return result;
}
void add_terminal(mw::context& wait, u64& registration, int descriptor = 0) {
    need(!mw::add_descriptor(wait, descriptor, POLLIN, registration), "retain actual terminal open description");
}
void close_standard() {
    for (int descriptor = 0; descriptor != 3; ++descriptor)
        need(!__xos_file_close(descriptor), "close actual standard terminal descriptor");
    need(closes == 2, "last description closes the original pair exactly once");
    need(model::handles.empty(), "all mixed-wait native objects are closed");
}
void make_pending(mw::context& wait, u64 registration) {
    hold_queries = true; u64 id = 0; mw::event events[mw::max_sources]{};
    need(!wait.start(mw::immediate, id), "start immediate asynchronous query");
    const auto answer = collect(wait, id, events);
    need(answer.state == mw::outcome::failed && answer.error == -EAGAIN &&
         answer.domain == mw::error_domain::descriptor && answer.registration == registration && pending,
         "unknown reply is not negative readiness and retains its sequence");
}
}

extern "C" {
const void* __xos_startup = nullptr;
int __xos_file_test_startup_range(xos_u64 address, xos_u64 length) {
    const auto start = reinterpret_cast<xos_u64>(terminal_model::startup_area);
    return address >= start && address <= start + sizeof(terminal_model::startup_area) &&
        length <= start + sizeof(terminal_model::startup_area) - address;
}
xos_i64 __xos_wait_word(xos_u32*, xos_u32, xos_u64) {
    model::need(false, "mixed adapter does not block on a libc lock"); return -1;
}
xos_i64 __xos_wake_word(xos_u32*, xos_u32) { return 0; }
long __xos_file_test_trap(xos_u64 number, xos_u64 first, xos_u64 second, xos_u64 third) {
    return model::trap(number, first, second, third);
}
}

int main(int argc, char** argv) {
    using namespace terminal_model;
    need(argc == 2, "one isolated fixture case");
    model::reset(); model::extra_trap = trap;
    __xos_startup = startup_area;
    auto* startup = reinterpret_cast<xos_file_startup*>(startup_area);
    *startup = {startup_magic, 2, sizeof(*startup), 0, 3, 0, {0, 1, 2}, startup_extension_offset};
    auto* extension = reinterpret_cast<xos_file_startup_extension*>(startup_area + startup_extension_offset);
    *extension = {startup_extension_magic, 0, 0x10007, 0, 0, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, 10};
    need(__xos_file_isatty(0) == 1 && !accepted.size(), "authenticate actual startup terminal backend");
    mw::context wait; need(!wait.open(), "open real mixed context");
    u64 registration = 0, id = 0; add_terminal(wait, registration);
    u64 unsupported = 99;
    need(mw::add_descriptor(wait, 1, POLLOUT, unsupported) == -EOPNOTSUPP && !unsupported && accepted.empty(),
         "unsupported output readiness and admission do not issue service requests");
    mw::event events[mw::max_sources]{};
    const auto is = [&](const char* name) { return !std::strcmp(argv[1], name); };

    if (is("mixed")) {
        const u64 endpoint = model::endpoint();
        const u64 note = model::create(ipc_v1_object_kind::notification, ipc_v1_notification_right_all);
        u64 endpoint_id = 0, note_id = 0, timer_id = 0;
        need(!wait.add_endpoint(endpoint, endpoint_id) && !wait.add_notification(note, note_id) &&
             !wait.add_timer(model::clock + 100, timer_id), "terminal, endpoint, notification and timer share a wait");
        hold_queries = true;
        need(!wait.start(mw::infinite, id), "start cancellable terminal wait");
        model::on_block = [&] {
            need(queries == 1 && pending && response.result == thread_error_timeout, "old empty reply remains in flight");
            input.push_back('t'); model::clock += 100;
            model::object_for(endpoint).ready = true; model::object_for(note).bits = 4;
            need(!wait.cancel(id), "explicit cancel wins while terminal reply is delayed");
        };
        auto answer = collect(wait, id, events);
        need(answer.state == mw::outcome::cancelled && !answer.count && pending && !reads && !closes,
             "cancel neither consumes terminal input nor closes/replays its pending query");
        hold_queries = false; visible = true;
        need(!wait.start(mw::immediate, id), "retry same sources after cancellation");
        answer = collect(wait, id, events, 3);
        need(answer.state == mw::outcome::output_full && answer.required == 4 && !answer.count &&
             queries == 2 && !reads && input.size() == 1, "old negative is drained then refreshed; short output preserves all sources");
        need(!wait.start(mw::immediate, id), "collect complete batch");
        answer = collect(wait, id, events);
        need(answer.state == mw::outcome::ready && answer.count == 4 && queries == 3 && !pending,
             "terminal, IPC, notification and timer deliver together at the same clock tick");
        bool terminal_ready = false, timer_ready = false, notification_ready = false;
        for (u32 index = 0; index != answer.count; ++index) {
            terminal_ready |= events[index].registration == registration && events[index].value == POLLIN;
            timer_ready |= events[index].registration == timer_id && events[index].kind == mw::event_kind::timer;
            notification_ready |= events[index].registration == note_id && events[index].value == 4;
        }
        need(terminal_ready && timer_ready && notification_ready && model::object_for(endpoint).ready,
             "readiness remains observation until normal consumers act");
        char byte = 0;
        need(__xos_file_read(0, &byte, 1) == 1 && byte == 't' && reads == 1, "actual terminal FD read receives preserved input");
        u64 payload = 0; ipc_v1_receive receive{};
        receive.handle = endpoint; receive.buffer = reinterpret_cast<u64>(&payload); receive.capacity = sizeof(payload);
        need(!ipc_v1::receive(receive) && payload == 17, "real native endpoint receive remains available");
        ipc_v1_reply reply{}; reply.reply_token = receive.reply_token_out;
        reply.buffer = reinterpret_cast<u64>(&payload); reply.length = sizeof(payload);
        need(!ipc_v1::reply(reply) && replies == 1, "normal native reply completes business message");
        need(!wait.close() && !model::close(endpoint) && !model::close(note), "mixed consumer cleanup");
    } else if (is("io_barrier")) {
        make_pending(wait, registration);
        const u64 deadline = model::clock + 35;
        need(!wait.start(deadline, id), "finite wait for delayed terminal reply");
        const auto answer = collect(wait, id, events);
        need(answer.state == mw::outcome::failed && answer.error == -EAGAIN && model::clock == deadline &&
             pending && queries == 1 && channel_deadlines.empty(),
             "reply delay retains original wait deadline and one pending query without a channel wait");
        need(!wait.close() && pending && !closes, "context removal does not discard session-owned request");
        input.push_back('r'); char byte = 0;
        need(__xos_file_read(0, &byte, 1) == 1 && byte == 'r' && queries == 1 && reads == 1 && !pending,
             "ordinary FD read drains only old query reply before using next sequence");
        need(accepted.size() == 2 && accepted[1].sequence == 2 && channel_deadlines.size() == 3,
             "query is neither resent nor mistaken for read reply");
        need(__xos_file_write(1, "w", 1) == 1 && writes == 1 && next_sequence == 4, "ordinary write shares synchronized session");
    } else if (is("handoff")) {
        make_pending(wait, registration);
        const u64 deadline = model::clock + 23; timeout_barrier = true;
        xos_exec_descriptors snapshot{};
        need(__xos_file_exec_begin(&snapshot, deadline) == -ETIMEDOUT && !snapshot.terminal_locked &&
             !snapshot.terminal_sequence && pending && !closes && accepted.size() == 1,
             "exec timeout retains pending query and exports no unsynchronized sequence");
        need(model::clock == deadline && channel_deadlines.back() == deadline, "exec barrier uses original absolute deadline");
        timeout_barrier = false;
        need(!__xos_file_exec_begin(&snapshot, model::clock + 100) && snapshot.terminal_locked &&
             snapshot.terminal_channels[0] == 10 && snapshot.terminal_channels[1] == 11 &&
             snapshot.terminal_sequence == 2 && !pending, "exec retry drains exact pending reply before handoff");
        __xos_file_exec_end(&snapshot, model::clock + 100);
        make_pending(wait, registration);
        timeout_barrier = true; const u64 fork_deadline = model::clock + 31;
        need(__xos_terminal_fork_prepare(78, fork_deadline) == -ETIMEDOUT && !forks && pending,
             "fork cannot derive a pair before its pending-query barrier completes");
        timeout_barrier = false;
        const u64 retry_deadline = model::clock + 100; const auto first_wait = channel_deadlines.size();
        need(!__xos_terminal_fork_prepare(78, retry_deadline) && forks == 1 && !pending &&
             accepted.back().sequence == 3, "fork retry drains query and attaches once without replay");
        for (auto index = first_wait; index != channel_deadlines.size(); ++index)
            need(channel_deadlines[index] == retry_deadline, "fork barrier and both exchange waits retain one deadline");
        need(__xos_file_write(1, "w", 1) == 1 && next_sequence == 5, "post-handoff failure keeps old process session usable");
        need(!wait.close(), "handoff cleanup");
    } else if (is("aliases")) {
        need(__xos_file_dup(0, 9, 1, 0) == 9, "create real terminal alias");
        u64 alias = 0; add_terminal(wait, alias, 9); input.push_back('a');
        need(!wait.start(mw::immediate, id), "start terminal alias batch");
        auto answer = collect(wait, id, events);
        need(answer.state == mw::outcome::ready && answer.count == 2 && queries == 1,
             "aliases share one fresh query without treating first observer as consumer");
        char byte = 0; need(__xos_file_read(0, &byte, 1) == 1 && byte == 'a', "consume once through original FD");
        need(!wait.start(mw::immediate, id), "new wait rejects old positive after read");
        answer = collect(wait, id, events);
        need(answer.state == mw::outcome::not_ready && queries == 2, "both aliases share a new validated empty observation");
        input.push_back('b'); make_pending(wait, registration);
        need(!__xos_file_close(0), "close original numeric FD while query is in flight");
        need(!wait.start(mw::immediate, id), "observe original FD retirement");
        answer = collect(wait, id, events);
        need(answer.state == mw::outcome::ready && answer.count == 1 && events[0].registration == registration &&
             events[0].value == POLLNVAL, "invalid FD wins over unrelated unknown alias without losing pending reply");
        need(__xos_file_dup(9, 0, 1, 0) == 0, "put original description back under numeric FD");
        visible = true; hold_queries = false;
        need(!wait.start(mw::immediate, id), "probe alias after original number is reused");
        answer = collect(wait, id, events);
        need(answer.state == mw::outcome::ready && answer.count == 2 && events[0].value == POLLNVAL &&
             events[1].registration == alias && events[1].value == POLLIN, "retired registration never revives while live alias refreshes");
        need(__xos_file_read(9, &byte, 1) == 1 && byte == 'b', "alias still owns preserved byte");
        need(!wait.close() && !__xos_file_close(9), "alias leases clean up exactly once");
    } else if (is("contended")) {
        const u64 endpoint = model::endpoint(true); u64 endpoint_id = 0;
        need(!wait.add_endpoint(endpoint, endpoint_id), "add independent ready IPC source");
        input.push_back('c'); on_read = [&] {
            const auto waits_before = channel_deadlines.size();
            need(!wait.start(mw::immediate, id), "probe while ordinary read really owns terminal lock");
            auto answer = collect(wait, id, events);
            need(answer.state == mw::outcome::ready && answer.count == 1 && events[0].registration == endpoint_id,
                 "busy terminal cannot delay independent IPC readiness");
            model::object_for(endpoint).ready = false;
            need(!wait.start(mw::immediate, id), "busy terminal only immediate wait");
            answer = collect(wait, id, events);
            need(answer.state == mw::outcome::failed && answer.error == -EAGAIN,
                 "terminal lock contention is unknown rather than false empty");
            const u64 deadline = model::clock + 17;
            need(!wait.start(deadline, id), "finite busy terminal wait");
            answer = collect(wait, id, events);
            need(answer.state == mw::outcome::failed && answer.error == -EAGAIN && model::clock == deadline &&
                 !queries && channel_deadlines.size() == waits_before, "contention retries only within original deadline without channel wait");
        };
        char byte = 0;
        need(__xos_file_read(0, &byte, 1) == 1 && byte == 'c', "ordinary holder finishes after bounded probe");
        need(!wait.close() && !model::close(endpoint), "contended source cleanup");
    } else if (is("malformed") || is("death")) {
        make_pending(wait, registration); input.push_back('f');
        const unsigned queries_before = enumerations;
        visible = true; service_dead = is("death"); corrupt_reply = is("malformed");
        need(!wait.start(mw::immediate, id), "collect failed terminal reply");
        auto answer = collect(wait, id, events);
        need(answer.state == mw::outcome::failed && answer.error == (is("death") ? -EPIPE : -EIO) &&
             answer.registration == registration && closes == 2 && !pending && input.size() == 1,
             "transport loss or wrong sequence fails closed without consuming input");
        need(!wait.start(mw::immediate, id), "next wait on closed session");
        answer = collect(wait, id, events);
        need(answer.state == mw::outcome::failed && answer.error == -EIO && accepted.size() == 1 &&
             enumerations == queries_before && closes == 2, "failed session is never silently reconnected or replayed");
        need(!wait.close(), "failed source cleanup");
    } else {
        need(is("backpressure"), "known fixture case");
        send_full = true;
        need(!wait.start(mw::immediate, id), "full request queue");
        auto answer = collect(wait, id, events);
        need(answer.state == mw::outcome::failed && answer.error == -EAGAIN && !pending && !queries &&
             accepted.empty() && next_sequence == 1, "full send is unknown and does not consume a wire sequence");
        input.push_back('z'); need(!wait.start(mw::immediate, id), "explicit retry after queue pressure");
        answer = collect(wait, id, events);
        need(answer.state == mw::outcome::ready && answer.count == 1 && queries == 1 && accepted[0].sequence == 1,
             "retry admits exactly one query with original unused sequence");
        char byte = 0; need(__xos_file_read(0, &byte, 1) == 1 && byte == 'z', "normal read follows pressure recovery");
        need(!wait.close(), "pressure cleanup");
    }
    close_standard();
    std::printf("PASS F25 terminal FD %s: %u assertions\n", argv[1], model::checks);
}
