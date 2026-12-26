// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Reuse the separately qualified helpers and default lifecycle entry point.
#define xos_user_main legacy_delegation_main
#include "delegation_probe.cpp"
#undef xos_user_main

namespace {
int capacity_receiver(u64 parent, const char* nonce, u32 limit) {
    auto control = connect(parent);
    require_profile(8);
    if (limit == 16) require(!ipc_v1::configure_handle_profile(16), "receiver-opt-in");
    require_profile(limit);
    for (u32 index = 0; index < 4; ++index) {
        const auto kind = kinds[index];
        const u32 stage = 100 + index * 10;
        u64 fillers[16]{};
        for (u32 i = 0; i < limit; ++i) fillers[i] = create(ipc_v1_object_kind::notification);
        const auto offered = receive(control, stage, nonce);
        const auto id = permit(parent, kind, offered.value);
        send(control, stage + 1, nonce);
        receive(control, stage + 2, nonce);
        ipc_v1_delegation_authorize query{};
        require(!ipc_v1::delegation_query(query) && query.authorization_id == id && !query.handle_out,
                "quota-kept-same-permission");
        require(!revoke(ipc_v1_object_kind::notification, fillers[--limit]), "return-one-slot");
        send(control, stage + 3, nonce);
        receive(control, stage + 4, nonce);
        const auto received = finish(id);
        require(received, "receipt-after-retry");
        u64 duplicate = 123;
        require(ipc_v1::delegation_finish(id, duplicate) == stale && !duplicate, "receipt-once");
        require(revoke(kind, received) == denied, "attenuated-receiver");
        require(!drop(kind, received) && drop(kind, received) == invalid_handle, "local-release-stale");
        for (u32 i = 0; i < limit; ++i) require(!revoke(ipc_v1_object_kind::notification, fillers[i]), "fillers-clean");
        ++limit;
        require_profile(limit);
        send(control, stage + 5, nonce);
    }
    receive(control, 150, nonce); close(control); return 0;
}
void capacity_sender(const char* image, const char* nonce, u32 sender_limit, u32 receiver_limit) {
    require_profile(8);
    if (sender_limit == 16) require(!ipc_v1::configure_handle_profile(16), "sender-opt-in");
    require_profile(sender_limit);
    const auto child = spawn(image, receiver_limit == 16 ? "capacity_receiver16" : "capacity_receiver8", nonce);
    auto control = accept(child);
    for (u32 index = 0; index < 4; ++index) {
        const auto kind = kinds[index]; const u32 stage = 100 + index * 10;
        const auto source = create(kind);
        send(control, stage, nonce, source); receive(control, stage + 1, nonce);
        u64 output = 123;
        require(delegate(kind, source, child, output) == static_cast<i64>(ipc_v1_error::resources) && !output,
                "target-quota-denied");
        send(control, stage + 2, nonce); receive(control, stage + 3, nonce);
        require(!delegate(kind, source, child, output) && output, "same-permission-retry");
        require(delegate(kind, source, child, output) == denied && !output, "success-consumed-permission");
        send(control, stage + 4, nonce); receive(control, stage + 5, nonce);
        require(!revoke(kind, source), "source-survived-holder-release");
        sdk::print("IPC_PROFILE_DELEGATE_PASS kind="); sdk::decimal(index + 1);
        sdk::print(" sender="); sdk::decimal(sender_limit); sdk::print(" receiver="); sdk::decimal(receiver_limit); sdk::print("\n");
    }
    send(control, 150, nonce); waited(child); close(control);
}
}
extern "C" int xos_user_main(const xos::startup_info* startup) {
    require(startup && startup->magic == startup_magic && startup->argc >= 3, "startup");
    const auto* args = reinterpret_cast<const char* const*>(startup->argv);
    if (startup->argc == 4 && (sdk::equal(args[1], "capacity_receiver8") || sdk::equal(args[1], "capacity_receiver16"))) {
        require(sdk::length(args[3]) == 32, "nonce");
        return capacity_receiver(number(args[2]), args[3], sdk::equal(args[1], "capacity_receiver16") ? 16 : 8);
    }
    if (startup->argc == 3 && (sdk::equal(args[1], "capacity8_8") || sdk::equal(args[1], "capacity8_16") ||
            sdk::equal(args[1], "capacity16_8") || sdk::equal(args[1], "capacity16_16"))) {
        require(sdk::length(args[2]) == 32 && !sdk::ipc_name_publish(parent_name), "publish");
        const bool sender16 = sdk::equal(args[1], "capacity16_8") || sdk::equal(args[1], "capacity16_16");
        const bool receiver16 = sdk::equal(args[1], "capacity8_16") || sdk::equal(args[1], "capacity16_16");
        capacity_sender(args[0], args[2], sender16 ? 16 : 8, receiver16 ? 16 : 8);
        require(!sdk::ipc_name_unpublish(parent_name), "unpublish"); return 0;
    }
    return legacy_delegation_main(startup);
}
