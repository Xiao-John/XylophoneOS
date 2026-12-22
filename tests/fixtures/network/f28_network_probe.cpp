// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/net_transport.hpp>
#include <xos/ipc_v1.hpp>

namespace {
using namespace xos;
using namespace xos::net2;
constexpr u64 second = 1'000'000'000ull;
[[noreturn]] void fail(const char* message, i64 value = 0) {
    sdk::print("F28_NETWORK_FAIL "); sdk::print(message); sdk::print(" result=");
    sdk::signed_decimal(value); sdk::print("\n"); sdk::exit(91);
}
void check(bool ok, const char* message, i64 value = 0) { if (!ok) fail(message, value); }
u64 now() { const auto value = sdk::syscall(sys_clock_monotonic); check(value >= 0, "clock"); return static_cast<u64>(value); }
void pause(u64 duration = 10'000'000ull) { check(!sdk::syscall(sys_sleep_until, now() + duration), "pause"); }
u64 number(const char* text) {
    u64 value = 0; check(text && *text, "number");
    while (*text) { check(*text >= '0' && *text <= '9' && value <= (~u64{0} - 9) / 10, "number range"); value = value * 10 + *text++ - '0'; }
    return value;
}
void format(char (&text)[24], u64 value) {
    char reverse[24]; u32 length = 0;
    do { reverse[length++] = static_cast<char>('0' + value % 10); value /= 10; } while (value);
    for (u32 i = 0; i < length; ++i) text[i] = reverse[length - i - 1];
    text[length] = 0;
}
void mark(const char* label, u64 first = 0, u64 second_value = 0) {
    char line[192]{}, digits[24]; u32 offset = 0;
    const auto append = [&](const char* text) {
        while (*text) { check(offset + 1 < sizeof(line), "marker length"); line[offset++] = *text++; }
    };
    append(label); append(" pid="); format(digits, sdk::pid()); append(digits);
    append(" first="); format(digits, first); append(digits);
    append(" second="); format(digits, second_value); append(digits); append("\n");
    sdk::print(line); // One write keeps concurrent roots' evidence records intact.
}
process_budget_snapshot root_budget(u64 id = 0) {
    process_budget_snapshot result{}; const auto error = sdk::query_process_budget(sdk::pid(), result, id);
    check(!error && result.domain_id && (result.flags & process_budget_active), "trusted root budget", error); return result;
}
void exchange(client& network, u64 handle, const char* challenge) {
    const auto length = static_cast<u32>(sdk::length(challenge)); check(length && length <= 64, "challenge length");
    const auto sent = network.send_datagram(handle, reinterpret_cast<const u8*>(challenge), length, now() + 5 * second);
    check(sent == length, "datagram send", sent);
    u8 received[64]{}; u32 required = 0;
    const auto count = network.receive_datagram(handle, received, sizeof(received), now() + 5 * second, required);
    check(count == length && required == length && !__builtin_memcmp(received, challenge, length), "challenge echo", count);
}
struct ready_message { u64 pid; i64 result; };
struct child_context { u32 channel = 0; };
i64 prepare_child(u64 child, void* pointer) {
    auto& context = *static_cast<child_context*>(pointer);
    const channel_create request{channel_version, sizeof(channel_create), child, sdk::pid(), sizeof(ready_message), 0};
    const auto result = sdk::channel_open(request); if (result < 0) return result;
    context.channel = static_cast<u32>(result); return 0;
}
void child_ready(u64 parent, i64 result) {
    u32 channel = 0;
    for (u32 i = 0; i < 32; ++i) {
        channel_info info{}; const auto found = sdk::channel_get(i, info);
        if (found == thread_error_not_found) break;
        check(!found, "enumerate parent status channel", found);
        if (info.peer_pid != parent || info.controller_pid != parent || info.rights != channel_send) continue;
        check(!channel && info.version == channel_version && info.size == sizeof(info), "parent status channel identity");
        channel = info.handle;
    }
    check(channel != 0, "parent status channel present");
    const ready_message message{sdk::pid(), result};
    check(!sdk::ipc_send(channel, &message, sizeof(message)), "child status send");
    // Exit also retires this sender's endpoint. The parent closes the channel
    // only after consuming the status, so wait for that explicit acknowledgement.
    const u64 deadline = now() + 5 * second;
    for (;;) {
        bool present = false;
        for (u32 i = 0; i < 32; ++i) {
            channel_info info{}; const auto found = sdk::channel_get(i, info);
            if (found == thread_error_not_found) break;
            check(!found, "status acknowledgement query", found);
            present |= info.handle == channel;
        }
        if (!present) return;
        check(now() < deadline, "parent status acknowledgement deadline"); pause();
    }
}
u64 spawn_member(const char* path, const char* service, const char* port, u64 root, bool denied) {
    child_context context; char root_text[24]; format(root_text, root);
    const char* arguments[]{path, denied ? "denied" : "member", service, port, root_text};
    sdk::spawn_options options{}; options.prepare_child = prepare_child; options.prepare_context = &context;
    const auto child = sdk::spawn_file_options(path, 5, arguments, options);
    check(child > 0 && context.channel, "spawn bounded member", child);
    ready_message message{}; i64 result; const u64 deadline = now() + 5 * second;
    while ((result = sdk::ipc_recv(context.channel, &message, sizeof(message))) == -3) {
        check(now() < deadline, "member admission deadline"); pause();
    }
    check(result == static_cast<i64>(sizeof(message)) && message.pid == static_cast<u64>(child) && message.result == (denied ? 1 : 0), "member admission result", result);
    check(!sdk::channel_close(context.channel), "status channel cleanup");
    mark(denied ? "F28_TREE_DENIED" : "F28_TREE_MEMBER", static_cast<u64>(child), root);
    return static_cast<u64>(child);
}
}
extern "C" int xos_user_main(const xos::startup_info* startup) {
    check(startup && startup->magic == startup_magic && startup->argc >= 4, "startup");
    const auto* argv = reinterpret_cast<const char* const*>(startup->argv);
    const auto service = number(argv[2]); const auto port = static_cast<u16>(number(argv[3]));
    const auto budget = root_budget();
    if (sdk::equal(argv[1], "tree")) {
        check(budget.owner_pid == sdk::pid(), "launcher installed this application root");
        u64 children[4]{};
        for (auto& child : children) child = spawn_member(argv[0], argv[2], argv[3], budget.domain_id, false);
        const auto denied = spawn_member(argv[0], argv[2], argv[3], budget.domain_id, true);
        process_status outcome{}; check(!sdk::wait(denied, outcome) && outcome.outcome == process_outcome::exited && !outcome.code, "denied child cleanup");
        mark("F28_TREE_SATURATED", budget.domain_id, 8);
        for (const auto child : children) check(!sdk::wait(child, outcome) && outcome.outcome == process_outcome::killed, "member exit cleanup");
        mark("F28_TREE_EXIT_PASS", budget.domain_id); return 0;
    }
    if (sdk::equal(argv[1], "member") || sdk::equal(argv[1], "denied")) {
        check(startup->argc == 5, "member args"); const auto inherited = root_budget(number(argv[4]));
        auto narrower = inherited.limits; if (narrower.processes > 1) narrower.processes /= 2;
        check(!sdk::set_process_budget(sdk::pid(), narrower), "nested child domain");
        check(root_budget(number(argv[4])).domain_id == inherited.domain_id, "nested domain retains root");
        client network; auto result = network.connect(service); resource_snapshot usage{};
        if (!result) result = network.query_resources(now() + 5 * second, usage);
        if (sdk::equal(argv[1], "denied")) {
            check(result != 0, "fifth same-tree session denied"); child_ready(inherited.owner_pid, 1); return 0;
        }
        check(!result, "member session", result);
        u64 handles[2]{}; for (auto& handle : handles) check(!network.open(protocol::udp, permitted_address, port, now() + 5 * second, handle), "member connections");
        child_ready(inherited.owner_pid, 0);
        for (;;) { pause(second); check(!network.query_resources(now() + 5 * second, usage), "member heartbeat"); }
    }
    if (sdk::equal(argv[1], "pages")) {
        u64 grants[4]{}; session_client network;
        for (u32 i = 0; i < 4; ++i) {
            check(!network.connect(service), "retained page reconnect"); readiness_binding page{};
            const auto bound = network.readiness_bind(now() + 5 * second, page); check(!bound, "retained page bind", bound);
            grants[i] = page.grant; u64 map = 0, bytes = 0;
            check(!ipc_v1::grant_map(page.grant, 0x100000d00000ull + i * readiness_page_bytes, ipc_v1_grant_access::read, map, bytes), "retained page map");
            network.close(); pause(30'000'000ull);
            ipc_v1_grant_reference_snapshot references{};
            check(!ipc_v1::query_grant_references(grants[i], references) && references.holders == 2 && references.mappings == 2, "server retains real owner and page charge");
        }
        check(!network.connect(service), "page limit session"); readiness_binding rejected{};
        check(network.readiness_bind(now() + 5 * second, rejected) == resources, "retired pages enforce tree ceiling");
        mark("F28_PAGES_SATURATED", grants[0], grants[3]);
        for (;;) pause(second);
    }
    check(startup->argc == 5, "exchange args");
    client network; check(!network.connect(service), "connect"); u64 handle = 0;
    check(!network.open(protocol::udp, permitted_address, port, now() + 5 * second, handle), "fresh UDP open");
    exchange(network, handle, argv[4]);
    if (sdk::equal(argv[1], "echo")) { check(!network.close_connection(handle, now() + second), "echo close"); network.close(); mark("F28_OTHER_TREE_PASS"); return 0; }
    check(sdk::equal(argv[1], "link"), "mode"); link_snapshot previous{};
    check(!network.link_status(now() + second, previous) && previous.state == link_state::ready, "initial link state");
    mark("F28_LINK_READY", previous.epoch, handle);
    const u64 limit = now() + 40 * second;
    for (;;) {
        link_snapshot current{}; const auto result = network.link_status(now() + second, current);
        if (result) break;
        check(now() < limit, "link loss not observed"); pause(50'000'000ull);
    }
    network.close(); mark("F28_LINK_RETIRED", previous.epoch, handle);
    bool connected = false;
    for (;;) {
        if (!connected) connected = !network.connect(service);
        link_snapshot current{}; const auto result = connected ? network.link_status(now() + second, current) : closed;
        if (result) { network.close(); connected = false; }
        else if (current.state == link_state::ready && current.epoch > previous.epoch) {
            u64 fresh = 0; check(!network.open(protocol::udp, permitted_address, port, now() + 5 * second, fresh) && fresh > handle, "new recovery handle");
            char challenge[65]{}; const auto length = sdk::length(argv[4]); check(length < sizeof(challenge), "recovery challenge");
            __builtin_memcpy(challenge, argv[4], length); challenge[0] = challenge[0] == 'a' ? 'b' : 'a';
            exchange(network, fresh, challenge); network.close(); mark("F28_LINK_PASS", previous.epoch, current.epoch); return 0;
        }
        check(now() < limit, "link recovery deadline"); pause(50'000'000ull);
    }
}
