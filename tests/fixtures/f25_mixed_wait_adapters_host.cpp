// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Real mixed wait, glibc FD/session/Net2 code; only kernel traps are replaced.
#define F25_MIXED_WAIT_NO_MAIN
#include "f25_mixed_wait_host.cpp"
#include <xos/mixed_wait_fd.hpp>
#include <xos/device.hpp>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include "xos_file_runtime.h"

namespace adapters {
using model::need;
struct pipe_record {
    u32 reader, writer;
    bool read_live = true, write_live = true;
    std::vector<u8> bytes;
};
std::vector<pipe_record> pipes;
u32 next_pipe = 65536;
unsigned pipe_reads = 0, pipe_closes = 0, irq_probes = 0, irq_acks = 0, replies = 0;
std::function<void()> on_pipe_create;
struct irq_record {
    u64 token = 900, owner = 42, generation = 7, sequence = 0, acknowledged = 0;
    bool live = true, pending = false, cause_cleared = false, fail_ack = false;
} irq;

pipe_record& pipe_for(u64 token) {
    for (auto& item : pipes) if (item.reader == token || item.writer == token) return item;
    std::fprintf(stderr, "unknown pipe token=%llu next=%u\n", static_cast<unsigned long long>(token), next_pipe);
    need(false, "known pipe token"); std::abort();
}
u64 descriptor_token(int fd) {
    xos_file_lease lease{};
    need(!__xos_file_poll_lease_acquire(fd, &lease), "inspect actual open-description identity");
    const u64 token = lease.handle;
    __xos_file_poll_lease_release(&lease);
    return token;
}
i64 trap(u64 number, u64 first, u64 second, u64 third) {
    if (number == sys_device) {
        auto& request = *reinterpret_cast<device_request*>(first);
        need(!second && !third && request.version == 1 && request.size == sizeof(request) &&
             !request.flags && !request.reserved && request.input_length == sizeof(device_irq_input),
             "unchanged native device request");
        const auto& input = *reinterpret_cast<device_irq_input*>(request.input_address);
        need(!input.reserved, "device reserved remains zero");
        if (!irq.live || request.object_token != irq.token) return device_stale;
        if (model::pid != irq.owner) return device_denied;
        if (request.operation == device_operation::irq_wait) {
            ++irq_probes;
            need(!request.deadline_ns && request.output_length == sizeof(device_output),
                 "IRQ observation is an immediate native probe");
            auto& output = *reinterpret_cast<device_output*>(request.output_address);
            output = {};
            if (input.sequence != irq.acknowledged) return device_stale;
            if (!irq.pending) return device_timeout;
            output.token = irq.token; output.generation = irq.generation;
            output.offset = irq.sequence; output.attributes = device_attribute_irq; return 0;
        }
        need(request.operation == device_operation::irq_ack && !request.output_address && !request.output_length,
             "only explicit device ACK may consume sequence");
        need(irq.cause_cleared, "consumer clears device cause before explicit ACK");
        ++irq_acks;
        if (irq.fail_ack) return device_io;
        if (!irq.pending || input.sequence != irq.sequence) return device_stale;
        irq.pending = false; irq.acknowledged = irq.sequence; return 0;
    }
    if (number == sys_ipc_v1) {
        if (first == static_cast<u64>(ipc_v1_action::receive)) {
            auto& request = *reinterpret_cast<ipc_v1_receive*>(second);
            auto& endpoint = model::object_for(request.handle);
            need(endpoint.ready && request.capacity >= sizeof(u64), "business receive follows endpoint observation");
            *reinterpret_cast<u64*>(request.buffer) = 17;
            request.message_length_out = sizeof(u64); request.reply_token_out = 77;
            endpoint.ready = false; return 0;
        }
        if (first == static_cast<u64>(ipc_v1_action::reply)) {
            auto& request = *reinterpret_cast<ipc_v1_reply*>(second);
            need(request.reply_token == 77 && request.length == sizeof(u64) &&
                 *reinterpret_cast<const u64*>(request.buffer) == 23, "normal authenticated reply remains separate");
            ++replies; return 0;
        }
    }
    if (number == 30) {
        if (on_pipe_create) { auto callback = std::move(on_pipe_create); on_pipe_create = {}; callback(); }
        auto* handles = reinterpret_cast<u32*>(first);
        handles[0] = next_pipe++; handles[1] = next_pipe++;
        pipes.push_back({handles[0], handles[1], true, true, {}}); return 0;
    }
    if (number == 54 || number == 31 || number == 32 || number == 33) {
        if (number == 32) first &= ~(u64{1} << 63); // Existing atomic pipe-write flag.
        if (first < 65536) return process_error_invalid;
        auto& pipe = pipe_for(first);
        const bool reading = first == pipe.reader;
        if (!(reading ? pipe.read_live : pipe.write_live)) return process_error_denied;
        if (number == 54) {
            need(second == pipe_wait_query_mode, "only non-consuming pipe snapshot during mixed wait");
            auto& output = *reinterpret_cast<pipe_status_snapshot*>(third);
            need(output.version == 1 && output.size == sizeof(output) && !output.reserved && !output.reserved2,
                 "unchanged pipe query layout");
            output.flags = reading ? pipe_status_read_end : pipe_status_write_end;
            if (!(reading ? pipe.write_live : pipe.read_live)) output.flags |= pipe_status_peer_closed;
            output.readable = reading ? static_cast<u32>(pipe.bytes.size()) : 0;
            output.writable = reading ? 0 : 4096 - static_cast<u32>(pipe.bytes.size());
            return 0;
        }
        if (number == 33) {
            if (reading) pipe.read_live = false; else pipe.write_live = false;
            ++pipe_closes; return 0;
        }
        if (number == 32) {
            need(!reading && pipe.read_live && third <= 4096 - pipe.bytes.size(), "bounded actual pipe write");
            const auto* bytes = reinterpret_cast<const u8*>(second);
            pipe.bytes.insert(pipe.bytes.end(), bytes, bytes + third); return static_cast<i64>(third);
        }
        need(reading, "actual pipe read direction"); ++pipe_reads;
        const auto length = third < pipe.bytes.size() ? third : pipe.bytes.size();
        if (!length && pipe.write_live) return process_error_would_block;
        std::memcpy(reinterpret_cast<void*>(second), pipe.bytes.data(), static_cast<size_t>(length));
        pipe.bytes.erase(pipe.bytes.begin(), pipe.bytes.begin() + static_cast<std::ptrdiff_t>(length));
        return static_cast<i64>(length);
    }
    need(false, "unexpected kernel operation in adapter fixture"); return -1;
}
void reset() {
    model::reset(); model::extra_trap = trap; irq = {};
    on_pipe_create = {};
    irq_probes = irq_acks = pipe_reads = replies = 0;
}
void close_pipe(const int (&descriptors)[2]) {
    need(!__xos_file_close(descriptors[0]) && !__xos_file_close(descriptors[1]), "close real libc pipe descriptors");
}
}

extern "C" {
const void* __xos_startup = nullptr;
int __xos_file_test_startup_range(xos_u64, xos_u64) { return 0; }
xos_i64 __xos_wait_word(xos_u32*, xos_u32, xos_u64) {
    model::need(false, "nonblocking adapter never enters a contended libc wait"); return -1;
}
xos_i64 __xos_wake_word(xos_u32*, xos_u32) { return 0; }
long __xos_file_test_trap(xos_u64 number, xos_u64 first, xos_u64 second, xos_u64 third) {
    if (number == 6 || number == sys_clock_monotonic || number == sys_ipc_v1)
        return model::trap(number, first, second, third);
    return adapters::trap(number, first, second, third);
}
}

int main() {
    using namespace adapters;
    mw::event events[mw::max_sources]{};
    {
        reset(); mw::context wait; need(!wait.open(), "all adapters open");
        int pipe[2]{}; need(!__xos_file_pipe(pipe, O_NONBLOCK), "create real libc pipe");
        const u64 endpoint = model::endpoint();
        const u64 note = model::create(ipc_v1_object_kind::notification, ipc_v1_notification_right_all);
        u64 fd_id = 0, irq_id = 0, endpoint_id = 0, note_id = 0, timer_id = 0, id = 0;
        need(!mw::add_descriptor(wait, pipe[0], POLLIN, fd_id) &&
             !wait.add_device_irq(irq.token, 0, irq_id) && !wait.add_endpoint(endpoint, endpoint_id) &&
             !wait.add_notification(note, note_id) && !wait.add_timer(model::clock + 50, timer_id),
             "one context registers pipe, device, endpoint, notification and timer");
        need(!wait.start(mw::infinite, id), "start all-source cancellable wait");
        model::on_block = [&] {
            const char byte = 'q'; need(__xos_file_write(pipe[1], &byte, 1) == 1, "real libc pipe publication");
            irq.pending = true; irq.sequence = 1; model::object_for(endpoint).ready = true;
            model::object_for(note).bits = 0x20; model::clock += 100;
            need(!wait.cancel(id), "cancel wins all-source publication race");
        };
        auto answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::cancelled && !answer.count && !pipe_reads && !irq_acks && irq.pending,
             "cancel consumes neither pipe byte nor IRQ sequence");
        need(!wait.start(mw::immediate, id), "retry retained mixed sources with short output");
        answer = wait.wait(id, events, 2);
        need(answer.state == mw::outcome::output_full && answer.required == 5 && !answer.count && !irq_acks,
             "all five source results survive bounded output refusal");
        need(wait.acknowledge_device_irq(irq_id, 1) == device_stale && !irq_acks,
             "undelivered IRQ cannot be acknowledged through context");
        need(!wait.start(mw::immediate, id), "collect whole retained batch");
        answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::ready && answer.count == 5, "end-to-end mixed batch delivered");
        bool fd_seen = false, irq_seen = false, note_seen = false, timer_seen = false, endpoint_seen = false;
        for (u32 i = 0; i < answer.count; ++i) {
            const auto& value = events[i];
            fd_seen |= value.registration == fd_id && value.kind == mw::event_kind::descriptor_ready && value.value == POLLIN;
            irq_seen |= value.registration == irq_id && value.kind == mw::event_kind::device_irq && value.value == 1;
            note_seen |= value.registration == note_id && value.kind == mw::event_kind::notification && value.value == 0x20;
            timer_seen |= value.registration == timer_id && value.kind == mw::event_kind::timer;
            endpoint_seen |= value.registration == endpoint_id && value.kind == mw::event_kind::endpoint_ready;
        }
        need(fd_seen && irq_seen && note_seen && timer_seen && endpoint_seen && !pipe_reads && !irq_acks,
             "each source identity and payload survives cancellation and backpressure");
        char byte = 0; need(__xos_file_read(pipe[0], &byte, 1) == 1 && byte == 'q', "consumer reads preserved byte normally");
        u64 payload = 0; ipc_v1_receive receive{};
        receive.handle = endpoint; receive.buffer = reinterpret_cast<u64>(&payload); receive.capacity = sizeof(payload);
        need(!ipc_v1::receive(receive) && payload == 17, "consumer receives preserved IPC normally");
        payload = 23; ipc_v1_reply reply{};
        reply.reply_token = receive.reply_token_out; reply.buffer = reinterpret_cast<u64>(&payload); reply.length = sizeof(payload);
        need(!ipc_v1::reply(reply) && replies == 1, "consumer replies once");
        irq.cause_cleared = true; irq.fail_ack = true;
        need(wait.acknowledge_device_irq(irq_id, 1) == device_io && irq.pending, "failed ACK preserves original sequence");
        irq.fail_ack = false;
        need(!wait.acknowledge_device_irq(irq_id, 1) && !irq.pending &&
             wait.acknowledge_device_irq(irq_id, 1) == device_stale, "explicit ACK commits exactly once");
        need(!wait.start(mw::immediate, id), "all sources consumed by owners");
        need(wait.wait(id, events, mw::max_sources).state == mw::outcome::not_ready, "fresh empty result after actual consumption");
        irq.live = false; need(!wait.start(mw::immediate, id), "device revocation start");
        answer = wait.wait(id, events, mw::max_sources);
        need(answer.count == 1 && events[0].registration == irq_id && events[0].kind == mw::event_kind::closed,
             "revoked token cannot retarget registration");
        need(!wait.close() && !model::close(endpoint) && !model::close(note), "context releases owned resources only");
        close_pipe(pipe);
    }
    {
        reset(); mw::context wait; need(!wait.open(), "bounded probe open");
        u64 source = 0, id = 0;
        need(!wait.add_device_irq(irq.token, 0, source), "register empty device");
        const u64 began = model::clock, deadline = began + 2500000;
        need(!wait.start(deadline, id), "original finite device deadline");
        auto answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::timed_out && model::clock == deadline && model::deadlines.size() == 3 &&
             model::deadlines[0] == began + mw::probe_interval_ns && model::deadlines.back() == deadline,
             "bounded native waits keep original remaining deadline");
        model::deadlines.clear(); need(!wait.start(mw::infinite, id), "IRQ publication at probe-arm boundary");
        const u64 boundary = model::clock;
        model::on_block = [&] { irq.pending = true; irq.sequence = 1; };
        answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::ready && events[0].value == 1 &&
             model::clock == boundary + mw::probe_interval_ns && !irq_acks,
             "persistent IRQ is found on next bounded probe without ACK");
        need(!wait.remove(source) && irq.pending && !irq_acks && !wait.close(), "remove does not acknowledge device");
    }
    {
        reset(); mw::context wait; need(!wait.open(), "FD replacement open");
        int old_pipe[2]{}, replacement[2]{}; need(!__xos_file_pipe(old_pipe, O_NONBLOCK), "FD identity pipe");
        const u64 old_token = descriptor_token(old_pipe[0]); u64 source = 0, id = 0;
        need(!mw::add_descriptor(wait, old_pipe[0], POLLIN, source) && !wait.start(mw::infinite, id), "retain original description");
        model::on_block = [&] {
            need(!__xos_file_close(old_pipe[0]) && pipe_for(old_token).read_live, "lease keeps closed FD's object alive");
            need(!__xos_file_pipe(replacement, O_NONBLOCK) && replacement[0] == old_pipe[0], "numeric FD reused");
            const char byte = 'n'; need(__xos_file_write(replacement[1], &byte, 1) == 1, "replacement has unrelated readiness");
        };
        auto answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::ready && answer.count == 1 && events[0].registration == source &&
             events[0].value == POLLNVAL, "old registration never observes replacement pipe");
        need(!wait.remove(source) && pipe_for(old_token).read_live, "last pipe release is deferred outside wait path");
        char byte = 0; need(__xos_file_read(replacement[0], &byte, 1) == 1 && byte == 'n', "replacement data untouched");
        need(!pipe_for(old_token).read_live, "next ordinary FD operation closes retained old token once");
        need(!__xos_file_close(old_pipe[1]) && !wait.close(), "old writer and context cleanup"); close_pipe(replacement);
    }
    {
        reset(); mw::context wait; need(!wait.open(), "FD contention open");
        int pipe[2]{}; need(!__xos_file_pipe(pipe, O_NONBLOCK), "contended FD pipe");
        u64 source = 0, endpoint_id = 0, id = 0;
        need(!mw::add_descriptor(wait, pipe[0], POLLIN, source), "hold lease for contention");
        const u64 token = descriptor_token(pipe[0]), endpoint = model::endpoint(true);
        need(!wait.add_endpoint(endpoint, endpoint_id), "unrelated ready endpoint"); close_pipe(pipe);
        on_pipe_create = [&] {
            // The real libc owns its FD-table lock while making sys30. Model
            // preemption at that exact native boundary, without a fake lock.
            u64 failed_registration = 99;
            need(mw::add_descriptor(wait, 0, POLLIN, failed_registration) == -EAGAIN && !failed_registration,
                 "contended admission publishes no registration");
            need(!wait.start(mw::immediate, id), "mixed contended scan");
            auto answer = wait.wait(id, events, mw::max_sources);
            need(answer.state == mw::outcome::ready && answer.count == 1 && events[0].registration == endpoint_id,
                 "unknown FD never delays unrelated positive source");
            model::object_for(endpoint).ready = false;
            need(!wait.start(mw::immediate, id), "unknown-only scan"); answer = wait.wait(id, events, mw::max_sources);
            need(answer.state == mw::outcome::failed && answer.error == -EAGAIN &&
                 answer.domain == mw::error_domain::descriptor && answer.registration == source,
                 "contended FD remains explicit unknown with original error domain");
            const u64 deadline = model::clock + 2500000;
            need(!wait.start(deadline, id), "unknown finite wait start");
            answer = wait.wait(id, events, mw::max_sources);
            need(answer.state == mw::outcome::failed && answer.error == -EAGAIN &&
                 model::clock == deadline && model::deadlines.back() == deadline,
                 "expiry preserves unknown and never extends the original deadline");
            need(!wait.remove(source) && pipe_for(token).read_live, "release defers while FD lock held");
        };
        need(!__xos_file_pipe(pipe, O_NONBLOCK) && pipe_for(token).read_live, "queued release survives contended operation");
        need(__xos_file_fcntl(pipe[0], F_GETFL, 0) >= 0 && !pipe_for(token).read_live,
             "next ordinary FD operation drains lease once");
        close_pipe(pipe);
        need(!wait.close() && !model::close(endpoint), "contention cleanup");
    }
    {
        reset(); mw::context wait; need(!wait.open(), "source error domains open");
        u64 source = 0, id = 0;
        irq.owner = 99;
        need(wait.add_device_irq(irq.token, 0, source) == device_denied && !source, "foreign device authority denied");
        irq.owner = 42; irq.pending = true; irq.sequence = 1;
        need(!wait.add_device_irq(irq.token, 0, source), "capture real device generation");
        ++irq.generation;
        need(!wait.start(mw::immediate, id), "device generation mismatch start");
        auto answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::failed && answer.error == device_io &&
             answer.domain == mw::error_domain::device && answer.registration == source,
             "malformed device observation is not readiness");
        need(!wait.remove(source) && mw::add_descriptor(wait, 0, POLLIN, source) == -EOPNOTSUPP && !source,
             "unsupported native console rejected without publishing a source");
        need(!wait.close(), "source errors cleanup");
    }
    model::reset();
    for (const auto& pipe : pipes) need(!pipe.read_live && !pipe.write_live, "all actual FD leases and pipe tokens recovered");
    std::printf("PASS F25 mixed adapters: %u assertions; real FD leases/pipe IO, IPC, notification, timer, device and cancel; %u pipe tokens closed\n",
                model::checks, pipe_closes);
}
