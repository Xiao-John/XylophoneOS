// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../ipc_common.hpp"
#include <xos/file_client.hpp>

namespace {
using namespace xos;
using namespace xos::test_ipc;
constexpr i64 denied = static_cast<i64>(ipc_v1_error::denied);
constexpr i64 invalid_handle = static_cast<i64>(ipc_v1_error::invalid_handle);
constexpr i64 stale = static_cast<i64>(ipc_v1_error::stale_token);
constexpr ipc_v1_object_kind kinds[]{ipc_v1_object_kind::endpoint, ipc_v1_object_kind::notification,
                                    ipc_v1_object_kind::wait_set, ipc_v1_object_kind::grant};
u64 create(ipc_v1_object_kind kind) {
    u64 handle = 0, length = 0; i64 result = 0;
    if (kind == ipc_v1_object_kind::endpoint) result = ipc_v1::endpoint_create(13, handle);
    else if (kind == ipc_v1_object_kind::notification) result = ipc_v1::notification_create(15, handle);
    else if (kind == ipc_v1_object_kind::wait_set) result = ipc_v1::wait_set_create(7, handle);
    else result = ipc_v1::grant_create(0, 4096, 15, handle, length);
    require(!result && handle && (kind != ipc_v1_object_kind::grant || length == 4096), "create", result);
    return handle;
}
i64 delegate(ipc_v1_object_kind kind, u64 source, u64 peer, u64& output, u32 rights = 1) {
    if (kind == ipc_v1_object_kind::endpoint) return ipc_v1::endpoint_delegate(source, peer, 7, rights, output);
    if (kind == ipc_v1_object_kind::notification) return ipc_v1::notification_delegate(source, peer, 7, rights, output);
    if (kind == ipc_v1_object_kind::wait_set) return ipc_v1::wait_set_delegate(source, peer, 7, rights, output);
    return ipc_v1::grant_delegate(source, peer, rights, output);
}
i64 drop(ipc_v1_object_kind kind, u64 handle) {
    return kind == ipc_v1_object_kind::grant ? ipc_v1::grant_release(handle) : ipc_v1::handle_release(handle, kind);
}
i64 revoke(ipc_v1_object_kind kind, u64 handle) {
    if (kind == ipc_v1_object_kind::endpoint) return ipc_v1::endpoint_close(handle);
    if (kind == ipc_v1_object_kind::notification) return ipc_v1::notification_close(handle);
    if (kind == ipc_v1_object_kind::wait_set) return ipc_v1::wait_set_close(handle);
    return ipc_v1::grant_close(handle);
}
u64 permit(u64 peer, ipc_v1_object_kind kind, u64 source) {
    u64 id = 0;
    require(!ipc_v1::delegation_authorize(peer, kind, 1, id, source,
            kind == ipc_v1_object_kind::grant ? 0 : 7) && id, "permit");
    return id;
}
u64 finish(u64 id) {
    u64 received = 0; require(!ipc_v1::delegation_finish(id, received), "finish"); return received;
}
void full_quota() {
    u64 handles[8]{};
    for (auto& handle : handles) require(!ipc_v1::endpoint_create(1, handle), "recipient-full-eight");
    u64 extra = 123;
    require(ipc_v1::endpoint_create(1, extra) == static_cast<i64>(ipc_v1_error::resources) && !extra, "quota-exact");
    for (auto handle : handles) {
        require(!drop(ipc_v1_object_kind::endpoint, handle), "quota-local-release");
        require(drop(ipc_v1_object_kind::endpoint, handle) == invalid_handle, "stale-local-release");
    }
}
void waited(u64 child) {
    process_status status{};
    require(!sdk::wait(child, status) && status.outcome == process_outcome::exited && !status.code,
            "child-result", status.code);
}
u64 spawn(const char* image, const char* mode, const char* nonce) {
    char parent[21]{}; number_text(sdk::pid(), parent);
    const char* args[]{image, mode, parent, nonce};
    const auto child = sdk::spawn_file(image, 4, args); require(child > 0, "spawn", child);
    return static_cast<u64>(child);
}
ipc_channel connect(u64 parent) {
    ipc_channel channel{}; require(!sdk::ipc_name_connect(parent_name, channel), "connect");
    authenticate(channel, parent); return channel;
}
void features() {
    for (u32 flags = 0; flags < 8; ++flags) {
        ipc_v1_feature_query query{};
        require(!ipc_v1::query_features(query, flags & 1, flags & 2, flags & 4) &&
            query.known_features == (flags & 4 ? 0x7f : flags & 2 ? 0x3f : 0x1f) &&
            query.supported_features == query.known_features, "feature-query");
    }
}
int recipient(u64 parent, const char* nonce) {
    auto control = connect(parent); send(control, 1, nonce);
    receive(control, 2, nonce); full_quota(); send(control, 3, nonce);
    for (u32 index = 0; index < 4; ++index) {
        const auto kind = kinds[index]; const u32 stage = 10 + index * 10;
        const auto offered = receive(control, stage, nonce);
        const auto permission = permit(parent, kind, offered.value);
        u64 rejected = 0;
        require(ipc_v1::delegation_authorize(parent, kind, 1, rejected) == static_cast<i64>(ipc_v1_error::busy) &&
                !rejected, "permission-cannot-overwrite");
        require(ipc_v1::delegation_finish(permission + 1, rejected) == stale, "foreign-permission-id");
        send(control, stage + 1, nonce); receive(control, stage + 2, nonce);
        // The sender deliberately sends no delegated value. The kernel receipt
        // must make an accepted reference independently recoverable.
        const u64 received = finish(permission); require(received, "lost-reply-handle-recovery");
        require(revoke(kind, received) == denied, "attenuated-no-manage");
        require(!drop(kind, received) && drop(kind, received) == invalid_handle, "holder-local-release");
        full_quota(); send(control, stage + 3, nonce);
    }
    // close/exit discards queued messages. Keep the final result alive until
    // the parent has consumed it and completed its own source cleanup.
    receive(control, 50, nonce);
    close(control); return 0;
}
void security(const char* image, const char* nonce) {
    features(); const u64 child = spawn(image, "recipient", nonce); auto control = accept(child);
    receive(control, 1, nonce); u64 sources[4]{};
    for (u32 index = 0; index < 4; ++index) {
        sources[index] = create(kinds[index]);
        for (u32 repeat = 0; repeat < 16; ++repeat) {
            u64 output = 123;
            require(delegate(kinds[index], sources[index], child, output) == denied && !output, "unsolicited-denied");
        }
    }
    send(control, 2, nonce); receive(control, 3, nonce);
    for (u32 index = 0; index < 4; ++index) {
        const u32 stage = 10 + index * 10; u64 output = 0;
        send(control, stage, nonce, sources[index]); receive(control, stage + 1, nonce);
        require(delegate(kinds[index], sources[index], child, output, 2) == denied && !output, "wrong-rights-denied");
        require(!delegate(kinds[index], sources[index], child, output) && output, "authorized-delegate");
        require(delegate(kinds[index], sources[index], child, output) == denied && !output, "one-use-only");
        send(control, stage + 2, nonce); receive(control, stage + 3, nonce);
        require(!revoke(kinds[index], sources[index]), "holder-drop-kept-source");
    }
    send(control, 50, nonce);
    waited(child); close(control);
    sdk::print("IPC_DELEGATION_PASS four_kinds unsolicited_denied full_quota receipt_local_release\n");
}
[[noreturn]] void replace(const char* image, const char* mode, u64 parent, const char* nonce, u64 old_id) {
    char parent_text[21]{}, id_text[21]{}; number_text(parent, parent_text); number_text(old_id, id_text);
    const char* args[]{image, mode, parent_text, nonce, id_text};
    sdk::spawn_options options{}; options.replace_image = true;
    fail("successful-exec-returned", sdk::spawn_file_options(image, 5, args, options));
}
void failed_exec(const char* image, u64 permission) {
    const char* args[]{image, "invalid"};
    sdk::spawn_options options{}; options.replace_image = true; options.exec_depth_mode = 0xffffffffu;
    require(sdk::spawn_file_options(image, 2, args, options) == process_error_delegation, "failed-exec-status");
    ipc_v1_delegation_authorize query{};
    require(!ipc_v1::delegation_query(query) && query.authorization_id == permission, "failed-exec-preserved-permit");
}
int receiver_before(const char* image, u64 parent, const char* nonce) {
    auto control = connect(parent); const auto source = receive(control, 1, nonce);
    const auto id = permit(parent, ipc_v1_object_kind::endpoint, source.value);
    failed_exec(image, id); send(control, 2, nonce); receive(control, 3, nonce);
    replace(image, "receiver_after", parent, nonce, id);
}
int receiver_after(u64 parent, const char* nonce, u64 old_id) {
    ipc_v1_delegation_authorize query{}; u64 received = 0;
    require(!ipc_v1::delegation_query(query) && !query.authorization_id &&
            ipc_v1::delegation_finish(old_id, received) == stale, "receiver-exec-cleared-permit");
    auto control = connect(parent); send(control, 4, nonce); receive(control, 5, nonce);
    full_quota(); close(control); return 0;
}
int issuer_before(const char* image, u64 parent, const char* nonce) {
    auto control = connect(parent); const auto source = create(ipc_v1_object_kind::endpoint);
    send(control, 10, nonce, source); receive(control, 11, nonce);
    failed_exec(image, 0); send(control, 12, nonce); receive(control, 13, nonce);
    replace(image, "issuer_after", parent, nonce, source);
}
int issuer_after(u64 parent, const char* nonce, u64 old_source) {
    require(revoke(ipc_v1_object_kind::endpoint, old_source) == invalid_handle, "issuer-exec-old-handle-gone");
    auto control = connect(parent); const auto source = create(ipc_v1_object_kind::endpoint); u64 output = 0;
    require(delegate(ipc_v1_object_kind::endpoint, source, parent, output) == denied && !output,
            "issuer-new-image-cannot-use-old-permit");
    send(control, 14, nonce); receive(control, 15, nonce); require(!revoke(ipc_v1_object_kind::endpoint, source), "issuer-clean");
    close(control); return 0;
}
void exec_cases(const char* image, const char* nonce) {
    const auto source = create(ipc_v1_object_kind::endpoint);
    u64 child = spawn(image, "receiver_before", nonce); auto control = accept(child);
    send(control, 1, nonce, source); receive(control, 2, nonce); send(control, 3, nonce);
    auto fresh = accept(child); receive(fresh, 4, nonce); u64 output = 0;
    require(delegate(ipc_v1_object_kind::endpoint, source, child, output) == denied && !output, "receiver-new-image-denied");
    send(fresh, 5, nonce); waited(child); close(control); close(fresh);
    require(!revoke(ipc_v1_object_kind::endpoint, source), "exec-source-clean");
    child = spawn(image, "issuer_before", nonce); control = accept(child);
    const auto offered = receive(control, 10, nonce);
    const auto permission = permit(child, ipc_v1_object_kind::endpoint, offered.value);
    send(control, 11, nonce); receive(control, 12, nonce);
    ipc_v1_delegation_authorize query{};
    require(!ipc_v1::delegation_query(query) && query.authorization_id == permission, "source-failed-exec-kept-target-permit");
    send(control, 13, nonce); fresh = accept(child); receive(fresh, 14, nonce);
    require(!ipc_v1::delegation_query(query) && !query.authorization_id &&
            ipc_v1::delegation_finish(permission, output) == stale, "source-success-exec-cleared-target-permit");
    send(fresh, 15, nonce); waited(child); close(control); close(fresh); full_quota();
    sdk::print("IPC_DELEGATION_PASS failed_exec_preserved receiver_exec_revoked source_exec_revoked\n");
}
int issuer(u64 parent, const char* nonce) {
    auto control = connect(parent); const auto source = create(ipc_v1_object_kind::endpoint);
    send(control, 20, nonce, source); receive(control, 21, nonce); u64 output = 0;
    require(!delegate(ipc_v1_object_kind::endpoint, source, parent, output), "issuer-transfer");
    send(control, 22, nonce); receive(control, 23, nonce); close(control); return 0;
}
void owner_exit(const char* image, const char* nonce) {
    const auto child = spawn(image, "issuer", nonce); auto control = accept(child);
    const auto offered = receive(control, 20, nonce);
    const auto permission = permit(child, ipc_v1_object_kind::endpoint, offered.value);
    send(control, 21, nonce); receive(control, 22, nonce); send(control, 23, nonce); waited(child); close(control);
    const auto received = finish(permission); require(received, "exit-retained-receipt");
    require(!drop(ipc_v1_object_kind::endpoint, received), "exit-independent-release"); full_quota();
    sdk::print("IPC_DELEGATION_PASS sender_exit receipt_retained holder_release\n");
}
i64 fork_child() {
    const i64 child = sdk::syscall(sys_process_fork_prepare);
    if (child <= 0) return child;
    file::client files; require(files.init(), "fork-files-init");
    i64 cloned = static_cast<i64>(file::status::would_block); const auto deadline = now() + 5'000'000'000ull;
    while (cloned == static_cast<i64>(file::status::would_block) && now() < deadline) {
        cloned = files.clone_session(static_cast<u64>(child));
        if (cloned == static_cast<i64>(file::status::would_block)) sdk::yield();
    }
    require(!cloned, "fork-files-clone", cloned);
    require(!sdk::syscall(sys_process_fork_commit, static_cast<u64>(child)), "fork-commit"); return child;
}
void require_profile(u32 capacity) {
    ipc_v1_feature_query query{};
    require(!ipc_v1::query_features(query) && query.max_handles_per_process == capacity, "handle-profile-query");
}
u64 profile_worker(void*) { require_profile(16); return 41; }
int profile_exec_before(const char* image, u64 parent, const char* nonce) {
    require_profile(8);
    require(!ipc_v1::configure_handle_profile(16), "exec-profile-enable");
    failed_exec(image, 0); require_profile(16);
    replace(image, "profile_exec_after", parent, nonce, 0);
}
int profile_exec_after() {
    require_profile(8);
    sdk::print("IPC_HANDLE_PROFILE_EXEC_PASS\n");
    return 0;
}
int profile_pressure_client(u64 parent, const char* nonce) {
    auto control = connect(parent);
    u64 handle = 0, length = 0;
    require(ipc_v1::grant_create(0, 4096, 15, handle, length) ==
            static_cast<i64>(ipc_v1_error::resources) && !handle && !length, "global-grant-full");
    send(control, 71, nonce); receive(control, 72, nonce);
    require(!ipc_v1::grant_create(0, 4096, 15, handle, length) && handle && length == 4096,
            "global-grant-recovered");
    require(!ipc_v1::grant_close(handle), "global-grant-child-clean");
    send(control, 73, nonce); receive(control, 74, nonce); close(control); return 0;
}
void profile_global_grant_pressure(const char* image, const char* nonce) {
    u64 handles[16]{}, count = 0;
    while (count < 16) {
        u64 handle = 0, length = 0;
        const auto status = ipc_v1::grant_create(0, 4096, 15, handle, length);
        if (status == static_cast<i64>(ipc_v1_error::resources)) {
            require(!handle && !length, "global-grant-failure-atomic"); break;
        }
        require(!status && handle && length == 4096, "global-grant-fill", status);
        handles[count++] = handle;
    }
    // Only call this a full global pool after this process itself owns all
    // 16 grant objects. A prior resource failure may have another cause.
    require(count == ipc_v1_max_grants_system, "global-grant-really-full", count);
    const auto child = spawn(image, "profile_pressure_client", nonce); auto control = accept(child);
    receive(control, 71, nonce); require(!ipc_v1::grant_close(handles[--count]), "global-grant-return");
    send(control, 72, nonce); receive(control, 73, nonce); send(control, 74, nonce);
    waited(child); close(control);
    while (count) require(!ipc_v1::grant_close(handles[--count]), "global-grant-clean");
}
void handle_profile_cases(const char* image, const char* nonce) {
    require_profile(8);
    u64 handles[16]{};
    for (u32 i = 0; i < 8; ++i) handles[i] = create(kinds[i % 4]);
    u64 extra = 1;
    require(ipc_v1::endpoint_create(1, extra) == static_cast<i64>(ipc_v1_error::resources) && !extra,
            "profile-default-full");
    require(!ipc_v1::configure_handle_profile(16), "profile-enable"); require_profile(16);
    for (u32 i = 8; i < 16; ++i) handles[i] = create(kinds[i % 4]);
    require(ipc_v1::endpoint_create(1, extra) == static_cast<i64>(ipc_v1_error::resources) && !extra,
            "profile-extended-full");
    require(ipc_v1::configure_handle_profile(8) == static_cast<i64>(ipc_v1_error::invalid_argument),
            "profile-no-shrink");
    for (u32 i = 0; i < 16; ++i) require(!revoke(kinds[i % 4], handles[i]), "profile-clean");
    const auto child = fork_child(); require(child >= 0, "profile-fork", child);
    if (!child) { require_profile(8); sdk::exit(0); }
    waited(static_cast<u64>(child)); require_profile(16);
    u64 worker = 0, result = 0;
    require(!thread::create(worker, profile_worker, nullptr) && !thread::join(worker, result) && result == 41,
            "profile-thread-sharing");
    const auto exec_child = spawn(image, "profile_exec_before", nonce); waited(exec_child);
    profile_global_grant_pressure(image, nonce);
    require_profile(16);
    sdk::print("IPC_HANDLE_PROFILE_PASS mixed_quota fork_default thread_shared exec_reset global_grants\n");
}
struct worker_input { u64 source_pid, source_handle; };
u64 forgotten_permission(void* opaque) {
    const auto& input = *static_cast<worker_input*>(opaque);
    (void)permit(input.source_pid, ipc_v1_object_kind::endpoint, input.source_handle);
    return 73; // Deliberately discard the private id before the worker exits.
}
void recovery(const char* image, const char* nonce) {
    const auto issuer_pid = spawn(image, "issuer", nonce); auto control = accept(issuer_pid);
    const auto source = receive(control, 20, nonce);
    const auto permission = permit(issuer_pid, ipc_v1_object_kind::endpoint, source.value);
    const auto child = fork_child(); require(child >= 0, "fork", child);
    if (!child) {
        ipc_v1_delegation_authorize query{}; u64 output = 0;
        require(!ipc_v1::delegation_query(query) && !query.authorization_id &&
                ipc_v1::delegation_finish(permission, output) == stale, "fork-permission-not-inherited");
        full_quota(); sdk::exit(0);
    }
    waited(static_cast<u64>(child)); require(!finish(permission), "fork-parent-permission-retained");
    worker_input input{issuer_pid, source.value}; u64 worker = 0, value = 0;
    require(!thread::create(worker, forgotten_permission, &input) && !thread::join(worker, value) && value == 73,
            "consent-worker-exit");
    ipc_v1_delegation_authorize query{};
    require(!ipc_v1::delegation_query(query) && query.authorization_id && !query.handle_out &&
            query.source_pid == issuer_pid && query.source_handle == source.value, "recover-forgotten-id");
    const auto recovered_id = query.authorization_id;
    send(control, 21, nonce); receive(control, 22, nonce);
    require(!ipc_v1::delegation_query(query) && query.authorization_id == recovered_id && query.handle_out,
            "recover-worker-transfer-receipt");
    const auto received = finish(recovered_id); require(received == query.handle_out, "finish-recovered-receipt");
    require(!drop(ipc_v1_object_kind::endpoint, received), "recover-local-release");
    send(control, 23, nonce); waited(issuer_pid); close(control); full_quota();
    sdk::print("IPC_DELEGATION_PASS fork_not_inherited worker_exit_receipt_recovered\n");
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    require(startup && startup->magic == startup_magic && startup->argc >= 3, "startup");
    const auto* args = reinterpret_cast<const char* const*>(startup->argv);
    if (startup->argc >= 4) {
        const auto parent = number(args[2]); const auto* nonce = args[3];
        require(sdk::length(nonce) == 32, "child-nonce");
        if (sdk::equal(args[1], "recipient")) return recipient(parent, nonce);
        if (sdk::equal(args[1], "receiver_before")) return receiver_before(args[0], parent, nonce);
        if (sdk::equal(args[1], "issuer_before")) return issuer_before(args[0], parent, nonce);
        if (sdk::equal(args[1], "issuer")) return issuer(parent, nonce);
        if (sdk::equal(args[1], "profile_exec_before")) return profile_exec_before(args[0], parent, nonce);
        if (sdk::equal(args[1], "profile_pressure_client")) return profile_pressure_client(parent, nonce);
        require(startup->argc == 5, "after-arguments");
        if (sdk::equal(args[1], "receiver_after")) return receiver_after(parent, nonce, number(args[4]));
        if (sdk::equal(args[1], "issuer_after")) return issuer_after(parent, nonce, number(args[4]));
        if (sdk::equal(args[1], "profile_exec_after")) return profile_exec_after();
        fail("child-mode");
    }
    require(startup->argc == 3 && sdk::length(args[2]) == 32, "arguments");
    require(!sdk::ipc_name_publish(parent_name), "publish");
    if (sdk::equal(args[1], "security")) security(args[0], args[2]);
    else if (sdk::equal(args[1], "exec")) exec_cases(args[0], args[2]);
    else if (sdk::equal(args[1], "exit")) owner_exit(args[0], args[2]);
    else if (sdk::equal(args[1], "recover")) recovery(args[0], args[2]);
    else if (sdk::equal(args[1], "profile")) handle_profile_cases(args[0], args[2]);
    else fail("mode");
    require(!sdk::ipc_name_unpublish(parent_name), "unpublish"); return 0;
}
