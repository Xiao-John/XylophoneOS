// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Production SDK code; only the native syscall boundary is modeled.
#include <xos/mixed_wait.hpp>
#include <xos/ipc_v1.hpp>
#include <xos/thread_abi.hpp>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <vector>

using namespace xos;
namespace mw = xos::mixed_wait;
namespace model {
constexpr i64 err(ipc_v1_error e) { return static_cast<i64>(e); }
unsigned checks = 0;
void need(bool value, const char* label) {
    ++checks;
    if (!value) { std::fprintf(stderr, "FAIL %s\n", label); std::exit(1); }
}
struct source { u32 id = 0; u64 object = 0; };
struct object {
    ipc_v1_object_kind kind{};
    bool live = true, ready = false;
    u64 bits = 0;
    u32 next_source = 1;
    std::array<source, 8> sources{};
};
struct handle { u64 object; u32 rights; u64 badge; };
std::map<u64, object> objects;
std::map<u64, handle> handles;
u64 next_object = 1, next_handle = 100, clock = 1000, pid = 42;
u64 supported = ipc_v1_feature_ip2_mask | ipc_v1_feature_ip3_mask;
std::function<void()> on_block;
i64 (*extra_trap)(u64, u64, u64, u64) = nullptr;
std::vector<u64> deadlines;
bool fail_add = false, fail_signal = false;
unsigned notification_consumptions = 0;

u64 create(ipc_v1_object_kind kind, u32 rights) {
    const u64 id = next_object++, token = next_handle++;
    objects[id] = {kind}; handles[token] = {id, rights, 0}; return token;
}
object& object_for(u64 token) { need(handles.count(token), "known owner handle"); return objects[handles[token].object]; }
u64 endpoint(bool ready = false, u32 rights = ipc_v1_right_all) {
    const u64 token = create(ipc_v1_object_kind::endpoint, rights);
    object_for(token).ready = ready; return token;
}
void reset() {
    need(handles.empty(), "all context and source handles recovered");
    objects.clear(); next_object = 1; next_handle = 100; clock = 1000; pid = 42;
    supported = ipc_v1_feature_ip2_mask | ipc_v1_feature_ip3_mask;
    on_block = {}; deadlines.clear(); fail_add = fail_signal = false; notification_consumptions = 0;
    extra_trap = nullptr;
}
i64 close(u64 token) {
    const auto found = handles.find(token);
    if (found == handles.end()) return err(ipc_v1_error::invalid_handle);
    const u64 id = found->second.object;
    objects[id].live = false;
    for (auto it = handles.begin(); it != handles.end();) {
        if (it->second.object == id) it = handles.erase(it); else ++it;
    }
    return 0;
}
u32 collect(object& set, ipc_v1_wait_event* events) {
    u32 count = 0;
    for (const auto& item : set.sources) if (item.id) {
        const auto& value = objects[item.object];
        if (!value.live) events[count++] = {item.id, static_cast<u32>(ipc_v1_wait_event_kind::closed), 0};
        else if (value.kind == ipc_v1_object_kind::endpoint && value.ready)
            events[count++] = {item.id, static_cast<u32>(ipc_v1_wait_event_kind::endpoint_ready), 0};
        else if (value.kind == ipc_v1_object_kind::notification && value.bits)
            events[count++] = {item.id, static_cast<u32>(ipc_v1_wait_event_kind::notification), value.bits};
    }
    return count;
}
i64 trap(u64 number, u64 action, u64 address, u64 flags) {
    if (number == 6) return static_cast<i64>(pid);
    if (number == sys_clock_monotonic) return static_cast<i64>(clock);
    if (number != sys_ipc_v1 && extra_trap) return extra_trap(number, action, address, flags);
    need(number == sys_ipc_v1 && !flags, "only existing native IPC/clock/pid syscalls");
    auto& header = *reinterpret_cast<ipc_v1_header*>(address);
    need(header.version == ipc_v1_version && !header.reserved, "unchanged IPC header");
    switch (static_cast<ipc_v1_action>(action)) {
    case ipc_v1_action::query_features: {
        auto& r = *reinterpret_cast<ipc_v1_feature_query*>(address);
        r.known_features = ipc_v1_feature_legacy_mask; r.supported_features = supported;
        r.max_message_bytes = ipc_v1_max_message_bytes; r.max_handles_per_process = ipc_v1_max_handles_per_process;
        r.max_endpoints_system = ipc_v1_max_endpoints_system; r.max_pending_calls = ipc_v1_max_pending_calls;
        r.max_queue_per_endpoint = ipc_v1_max_queue_per_endpoint; r.max_reply_tokens_per_process = ipc_v1_max_reply_tokens_per_process;
        return 0;
    }
    case ipc_v1_action::wait_set_create:
    case ipc_v1_action::notification_create: {
        auto& r = *reinterpret_cast<ipc_v1_object_create*>(address);
        r.handle_out = create(action == static_cast<u64>(ipc_v1_action::wait_set_create)
            ? ipc_v1_object_kind::wait_set : ipc_v1_object_kind::notification, r.rights); return 0;
    }
    case ipc_v1_action::notification_delegate: {
        auto& r = *reinterpret_cast<ipc_v1_object_delegate*>(address);
        need(r.target_pid == pid && r.badge == 1 && r.rights == 1, "private owner-only cancellation sender");
        r.handle_out = next_handle++; handles[r.handle_out] = {handles.at(r.handle).object, r.rights, r.badge}; return 0;
    }
    case ipc_v1_action::wait_set_add: {
        auto& r = *reinterpret_cast<ipc_v1_wait_set_add*>(address);
        if (fail_add) return err(ipc_v1_error::resources);
        if (!handles.count(r.source_handle)) return err(ipc_v1_error::invalid_handle);
        const auto& h = handles.at(r.source_handle);
        auto& value = objects[h.object]; auto& set = object_for(r.wait_set_handle);
        const auto requested = static_cast<ipc_v1_wait_source>(r.source_kind);
        if ((requested == ipc_v1_wait_source::endpoint && value.kind != ipc_v1_object_kind::endpoint) ||
            (requested == ipc_v1_wait_source::notification && value.kind != ipc_v1_object_kind::notification))
            return err(ipc_v1_error::invalid_handle);
        if (!(h.rights & 2)) return err(ipc_v1_error::denied);
        for (auto& item : set.sources) if (!item.id) {
            item = {set.next_source++, h.object}; r.source_id_out = item.id; return 0;
        }
        return err(ipc_v1_error::resources);
    }
    case ipc_v1_action::wait_set_remove: {
        auto& r = *reinterpret_cast<ipc_v1_wait_set_remove*>(address);
        for (auto& item : object_for(r.wait_set_handle).sources) if (item.id == r.source_id) { item = {}; return 0; }
        return err(ipc_v1_error::invalid_argument);
    }
    case ipc_v1_action::notification_wait: {
        auto& r = *reinterpret_cast<ipc_v1_notification_wait*>(address);
        auto& value = object_for(r.handle);
        need(r.deadline_ns == 0, "private cancellation drain never blocks");
        if (!value.bits) return err(ipc_v1_error::would_block);
        r.bits_out = value.bits; value.bits = 0; ++notification_consumptions; return 0;
    }
    case ipc_v1_action::notification_signal: {
        if (fail_signal) return err(ipc_v1_error::closed);
        auto& r = *reinterpret_cast<ipc_v1_notification_signal*>(address);
        auto& value = object_for(r.handle); value.bits |= handles.at(r.handle).badge; return 0;
    }
    case ipc_v1_action::wait_set_wait: {
        auto& r = *reinterpret_cast<ipc_v1_wait_set_wait*>(address);
        auto& set = object_for(r.handle);
        ipc_v1_wait_event events[8]{};
        u32 count = collect(set, events);
        if (!count && r.deadline_ns != 0) {
            deadlines.push_back(r.deadline_ns);
            if (on_block) { auto callback = std::move(on_block); on_block = {}; callback(); }
            count = collect(set, events);
            if (!count) {
                need(r.deadline_ns != mw::infinite, "infinite wait needs a modeled publication");
                clock = r.deadline_ns; return err(ipc_v1_error::timeout);
            }
        }
        if (!count) return err(ipc_v1_error::would_block);
        r.count_out = count;
        if (r.capacity < count) return err(ipc_v1_error::buffer_too_small);
        auto* output = reinterpret_cast<ipc_v1_wait_event*>(r.events);
        for (u32 i = 0; i < count; ++i) {
            output[i] = events[i];
            if (events[i].kind == static_cast<u32>(ipc_v1_wait_event_kind::notification))
                for (const auto& item : set.sources) if (item.id == events[i].source_id) {
                    objects[item.object].bits = 0; ++notification_consumptions;
                }
        }
        return 0;
    }
    case ipc_v1_action::wait_set_close:
    case ipc_v1_action::notification_close: {
        auto& r = *reinterpret_cast<ipc_v1_object_close*>(address); return close(r.handle);
    }
    default:
        if (extra_trap) return extra_trap(number, action, address, flags);
        need(false, "unexpected syscall would consume business state"); return -1;
    }
}
}
namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) { return model::trap(number, first, second, third); }
}

#ifndef F25_MIXED_WAIT_NO_MAIN
int main() {
    using namespace model;
    mw::event events[mw::max_sources]{};
    {
        reset(); mw::context wait; supported = 0;
        need(wait.open() == err(ipc_v1_error::unsupported) && handles.empty(), "capability refusal before allocation");
        supported = ipc_v1_feature_ip2_mask | ipc_v1_feature_ip3_mask; fail_add = true;
        need(wait.open() == err(ipc_v1_error::resources) && handles.empty(), "partial initialization rollback");
        fail_add = false; need(!wait.open(), "open after rollback"); need(!wait.close(), "close empty");
    }
    {
        reset(); mw::context wait; need(!wait.open(), "mixed open");
        const u64 endpoint_handle = endpoint(); u64 endpoint_id = 0, timer_id = 0, id = 0;
        need(!wait.add_endpoint(endpoint_handle, endpoint_id) && !wait.add_timer(clock + 10, timer_id), "register endpoint and timer");
        need(!wait.start(clock + 100, id), "start mixed timer wait");
        auto answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::ready && answer.count == 1 && events[0].registration == timer_id &&
             events[0].kind == mw::event_kind::timer && clock == 1010, "timer deadline wakes native IPC wait");
        need(deadlines.size() == 1 && deadlines[0] == 1010, "earliest absolute timer without polling");
        need(!wait.start(mw::infinite, id), "start endpoint wait");
        on_block = [&] { object_for(endpoint_handle).ready = true; };
        answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::ready && events[0].registration == endpoint_id && object_for(endpoint_handle).ready,
             "publication at check-arm boundary is observed without consuming IPC");
        need(wait.cancel(id) == err(ipc_v1_error::state), "cancel cannot undo delivered readiness");
        need(!wait.close() && !close(endpoint_handle), "mixed references reclaimed");
    }
    {
        reset(); mw::context wait; need(!wait.open(), "cancel open");
        const u64 endpoint_handle = endpoint(); u64 source_id = 0, id = 0;
        need(!wait.add_endpoint(endpoint_handle, source_id) && !wait.start(mw::infinite, id), "arm cancellable endpoint");
        on_block = [&] {
            object_for(endpoint_handle).ready = true;
            need(!wait.cancel(id), "cancel wins pending delivery");
            need(wait.cancel(id) == err(ipc_v1_error::state), "one terminal cancellation");
        };
        auto answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::cancelled && !answer.count && object_for(endpoint_handle).ready,
             "cancellation wakes native wait without consuming endpoint");
        const u64 stale = id; need(!wait.start(mw::immediate, id) && id > stale, "new wait identity");
        need(wait.cancel(stale) == err(ipc_v1_error::stale_token), "stale cancellation rejected");
        answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::ready && answer.count == 1, "cancelled readiness remains available");
        need(notification_consumptions == 1, "only private cancellation notification consumed");
        need(!wait.close() && !close(endpoint_handle), "cancel cleanup");
    }
    {
        reset(); mw::context wait; need(!wait.open(), "capacity open");
        const u64 endpoint_handle = endpoint(true); u64 endpoint_id = 0, timer_id = 0, id = 0;
        need(!wait.add_endpoint(endpoint_handle, endpoint_id) && !wait.add_timer(clock, timer_id), "two ready source kinds");
        need(!wait.start(mw::immediate, id), "small output start");
        auto answer = wait.wait(id, events, 1);
        need(answer.state == mw::outcome::output_full && answer.required == 2 && !answer.count,
             "bounded output reports required count without partial delivery");
        need(!wait.start(mw::immediate, id), "retry with new wait");
        answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::ready && answer.count == 2 && object_for(endpoint_handle).ready,
             "capacity refusal leaves timer and endpoint intact");
        need(!wait.remove(timer_id), "remove old registration");
        u64 replacement = 0; need(!wait.add_timer(clock + 10, replacement) && replacement > timer_id, "registration generation never reuses slot");
        need(wait.remove(timer_id) == err(ipc_v1_error::stale_token), "stale registration rejected");
        need(!close(endpoint_handle), "source closes independently");
        need(!wait.start(mw::immediate, id), "closed source wait");
        answer = wait.wait(id, events, mw::max_sources);
        need(answer.count == 1 && events[0].registration == endpoint_id && events[0].kind == mw::event_kind::closed,
             "closed event retains original registration identity");
        need(!wait.close(), "capacity cleanup");
    }
    {
        reset(); mw::context wait; need(!wait.open(), "deadline open");
        u64 id = 0; need(!wait.start(clock + 5, id), "finite wait");
        auto answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::timed_out && clock == 1005, "one original absolute deadline");
        need(!wait.start(clock + 5, id), "deadline/cancel race start"); clock += 5;
        need(wait.cancel(id) == err(ipc_v1_error::timeout), "expired deadline defeats late cancel");
        answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::timed_out, "one timeout terminal");
        const u64 late = endpoint(true); u64 late_id = 0;
        need(!wait.add_endpoint(late, late_id) && !wait.start(clock, id), "ready/deadline boundary");
        answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::timed_out && object_for(late).ready,
             "readiness cannot extend an expired absolute deadline");
        need(!wait.remove(late_id) && !close(late), "boundary cleanup");
        need(!wait.start(mw::immediate, id), "immediate start");
        answer = wait.wait(id, events, mw::max_sources); need(answer.state == mw::outcome::not_ready, "immediate distinct from timeout");
        need(!wait.start(mw::infinite, id), "signal failure start"); fail_signal = true;
        need(wait.cancel(id) == err(ipc_v1_error::closed), "signal failure is not a successful cancel");
        fail_signal = false; need(!wait.cancel(id), "retry explicit cancellation");
        answer = wait.wait(id, events, mw::max_sources); need(answer.state == mw::outcome::cancelled, "collect pre-block cancellation");
        need(!wait.close(), "deadline cleanup");
    }
    {
        reset(); mw::context wait; need(!wait.open(), "notification cancellation open");
        const u64 note = create(ipc_v1_object_kind::notification, ipc_v1_notification_right_all);
        u64 source_id = 0, id = 0;
        need(!wait.add_notification(note, source_id) && !wait.start(mw::infinite, id), "arm consuming notification adapter");
        on_block = [&] {
            object_for(note).bits = 5;
            need(!wait.cancel(id), "cancel races notification publication");
        };
        auto answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::cancelled && !answer.count && !object_for(note).bits,
             "cancel terminal retains consumed native wake outside kernel");
        need(wait.remove(source_id) == err(ipc_v1_error::busy) && wait.close() == err(ipc_v1_error::busy),
             "source lifecycle cannot silently discard retained bits");
        object_for(note).bits = 2;
        need(!wait.start(mw::immediate, id), "collect retained notification");
        answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::ready && answer.count == 1 && events[0].registration == source_id &&
             events[0].kind == mw::event_kind::notification && events[0].value == 7,
             "blocked returned bits survive cancel and coalesce with new bits");
        need(!wait.start(mw::immediate, id), "notification delivery is consuming");
        need(wait.wait(id, events, mw::max_sources).state == mw::outcome::not_ready, "delivered bits are not replayed");
        need(!wait.remove(source_id) && !wait.close() && !close(note), "borrowed notification cleanup");
    }
    {
        reset(); mw::context wait; need(!wait.open(), "notification capacity open");
        const u64 note = create(ipc_v1_object_kind::notification, ipc_v1_notification_right_all);
        u64 source_id = 0, timer_id = 0, id = 0;
        need(!wait.add_notification(note, source_id) && !wait.add_timer(clock, timer_id), "notification plus due timer");
        object_for(note).bits = 0x80;
        need(!wait.start(mw::immediate, id), "notification output backpressure start");
        auto answer = wait.wait(id, events, 1);
        need(answer.state == mw::outcome::output_full && answer.required == 2 && !answer.count && !object_for(note).bits,
             "short output preserves consumed notification in bounded adapter slot");
        need(!close(note), "notification owner can close after publication");
        need(!wait.start(mw::immediate, id), "deliver cached bits before close event");
        answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::ready && answer.count == 2 &&
             events[0].kind == mw::event_kind::notification && events[0].value == 0x80 &&
             events[1].kind == mw::event_kind::timer, "closed source cannot erase already consumed badge bits");
        need(!wait.start(mw::immediate, id), "closed follows last notification");
        answer = wait.wait(id, events, mw::max_sources);
        need(answer.count == 1 && events[0].registration == source_id && events[0].kind == mw::event_kind::closed,
             "source closure remains observable after buffered delivery");
        need(!wait.close(), "closed source cleanup");
    }
    {
        reset(); mw::context wait; need(!wait.open(), "notification deadline open");
        const u64 note = create(ipc_v1_object_kind::notification, ipc_v1_notification_right_all);
        u64 source_id = 0, id = 0;
        need(!wait.add_notification(note, source_id) && !wait.start(clock + 5, id), "notification deadline start");
        on_block = [&] { clock += 5; object_for(note).bits = 0x40; };
        auto answer = wait.wait(id, events, mw::max_sources);
        need(answer.state == mw::outcome::timed_out && !answer.count && !object_for(note).bits,
             "original deadline defeats native wake without dropping consumed bits");
        need(!wait.start(mw::immediate, id), "deadline retained bits retry");
        answer = wait.wait(id, events, 0);
        need(answer.state == mw::outcome::output_full && answer.required == 1, "zero output leaves retained bits");
        need(!wait.discard_notification(source_id) && !wait.remove(source_id), "explicit discard authorizes removal");
        need(wait.discard_notification(source_id) == err(ipc_v1_error::stale_token), "discard checks registration generation");
        need(!wait.close() && !close(note), "discard does not close caller handle");
    }
    {
        reset(); mw::context wait; need(!wait.open(), "admission open");
        const u64 denied = endpoint(false, 1); u64 token = 0, id = 0;
        need(wait.add_endpoint(denied, token) == err(ipc_v1_error::denied) && !token, "receive authority required");
        const u64 business_note = create(ipc_v1_object_kind::notification, ipc_v1_notification_right_all);
        object_for(business_note).bits = 7;
        need(wait.add_endpoint(business_note, token) == err(ipc_v1_error::invalid_handle) &&
             object_for(business_note).bits == 7, "unsupported business notification is not consumed or called ready");
        need(!wait.add_notification(business_note, token) && object_for(business_note).bits == 7,
             "notification admission never consumes bits");
        u64 duplicate = 0;
        need(wait.add_notification(business_note, duplicate) == err(ipc_v1_error::invalid_argument) && !duplicate,
             "one registration for a borrowed notification handle");
        need(!wait.remove(token) && object_for(business_note).bits == 7, "remove leaves unconsumed kernel bits intact");
        const u64 denied_note = create(ipc_v1_object_kind::notification, 1);
        need(wait.add_notification(denied_note, token) == err(ipc_v1_error::denied) && !token,
             "notification wait authority is required");
        need(!close(denied_note), "denied notification cleanup");
        need(!close(business_note), "business notification cleanup");
        for (u32 index = 0; index < mw::max_sources; ++index)
            need(!wait.add_timer(clock + 10 + index, token), "bounded timer registration");
        need(wait.add_timer(clock + 20, token) == err(ipc_v1_error::resources) && !token, "source capacity fails before publication");
        need(!wait.start(mw::infinite, id), "admission wait start");
        need(wait.close() == err(ipc_v1_error::busy) && wait.remove(1) == err(ipc_v1_error::busy), "active configuration stays fixed");
        pid = 99; need(wait.cancel(id) == err(ipc_v1_error::denied), "forked process cannot use parent's context");
        pid = 42; need(!wait.cancel(id), "owner cancellation");
        need(wait.wait(id, events, mw::max_sources).state == mw::outcome::cancelled, "owner collection");
        need(!wait.close() && !close(denied), "admission cleanup");
    }
    reset();
    std::printf("PASS F25 native mixed wait: %u assertions; IPC/timer/notification/cancel, identity, deadlines, retained delivery and cleanup\n", checks);
}
#endif
