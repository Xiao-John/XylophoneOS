// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos {
// IPC v1 stable ABI. Runtime queries advertise callable operations; SDK
// manifests separately identify their guest qualification and policy scope.
inline constexpr u64 sys_ipc_v1 = 88;
inline constexpr u32 ipc_v1_version = 1;
inline constexpr u32 ipc_v1_max_message_bytes = 256;
inline constexpr u32 ipc_v1_max_handles_per_process = 8;
inline constexpr u32 ipc_v1_extended_handles_per_process = 16;
inline constexpr u32 ipc_v1_max_endpoints_system = 32;
inline constexpr u32 ipc_v1_max_pending_calls = 32;
inline constexpr u32 ipc_v1_max_queue_per_endpoint = 8;
inline constexpr u32 ipc_v1_max_reply_tokens_per_process = 8;
inline constexpr u64 ipc_v1_deadline_poll = 0;
inline constexpr u64 ipc_v1_deadline_infinite = ~u64{0};
inline constexpr u64 ipc_v1_query_flag_direct_switch_count = 1ull << 0;
inline constexpr u64 ipc_v1_query_flag_grant_release = 1ull << 1;
inline constexpr u64 ipc_v1_query_flag_delegation_consent = 1ull << 2;
inline constexpr u32 ipc_v1_endpoint_flag_page_fault = 1u << 0;
inline constexpr u64 ipc_v1_page_fault_label = 1;

enum class ipc_v1_action : u64 {
    query_features = 0,
    endpoint_create = 1,
    endpoint_delegate = 2,
    endpoint_close = 3,
    call = 4,
    receive = 5,
    reply = 6,
    reply_receive = 7,
    notification_create = 8,
    notification_delegate = 9,
    notification_signal = 10,
    notification_wait = 11,
    wait_set_create = 12,
    wait_set_delegate = 13,
    wait_set_add = 14,
    wait_set_remove = 15,
    wait_set_wait = 16,
    notification_close = 17,
    wait_set_close = 18,
    grant_create = 19,
    grant_delegate = 20,
    grant_map = 21,
    grant_unmap = 22,
    grant_close = 23,
    grant_release = 24,
    delegation_authorize = 25,
    handle_release = 26,
    resource_snapshot = 27,
    pager_supply = 28,
    pager_supply_grant = 29,
    handle_profile = 30,
    grant_reference_snapshot = 31
};

inline constexpr u32 ipc_v1_max_notifications_system = 32;
inline constexpr u32 ipc_v1_max_wait_sets_system = 32;
inline constexpr u32 ipc_v1_max_wait_set_sources = 8;
inline constexpr u32 ipc_v1_max_grants_system = 16;
inline constexpr u32 ipc_v1_max_grant_pages = 64;
inline constexpr u32 ipc_v1_max_grant_mappings_system = 64;

enum class ipc_v1_notification_right : u32 {
    signal = 1u << 0, wait = 1u << 1, manage = 1u << 2, delegate = 1u << 3
};
inline constexpr u32 ipc_v1_notification_right_all = 0x0fu;
enum class ipc_v1_wait_set_right : u32 { wait = 1u << 0, manage = 1u << 1, delegate = 1u << 2 };
inline constexpr u32 ipc_v1_wait_set_right_all = 0x07u;
enum class ipc_v1_wait_source : u32 { endpoint = 1, notification = 2 };
enum class ipc_v1_wait_event_kind : u32 { endpoint_ready = 1, notification = 2, closed = 3 };

enum class ipc_v1_right : u32 {
    call = 1u << 0,
    receive = 1u << 1,
    manage = 1u << 2,
    delegate = 1u << 3
};
inline constexpr u32 ipc_v1_right_all = 0x0fu;

enum class ipc_v1_feature : u64 {
    endpoint_call = 1ull << 0,
    deadline = 1ull << 1,
    notification = 1ull << 2,
    wait_set = 1ull << 3,
    bulk_grant = 1ull << 4,
    grant_release = 1ull << 5,
    delegation_consent = 1ull << 6
};
inline constexpr u64 ipc_v1_feature_known_mask = 0x7full;
inline constexpr u64 ipc_v1_feature_legacy_mask = 0x1full;
inline constexpr u64 ipc_v1_feature_grant_release_mask = 0x3full;
inline constexpr u64 ipc_v1_feature_ip2_mask =
    static_cast<u64>(ipc_v1_feature::endpoint_call) |
    static_cast<u64>(ipc_v1_feature::deadline);
inline constexpr u64 ipc_v1_feature_ip3_mask =
    static_cast<u64>(ipc_v1_feature::notification) |
    static_cast<u64>(ipc_v1_feature::wait_set);
inline constexpr u64 ipc_v1_feature_supported_mask =
    ipc_v1_feature_ip2_mask | ipc_v1_feature_ip3_mask |
    static_cast<u64>(ipc_v1_feature::bulk_grant) |
    static_cast<u64>(ipc_v1_feature::grant_release) |
    static_cast<u64>(ipc_v1_feature::delegation_consent);

// A live cross-process transfer needs the recipient's one-use permission.
// Zero source_handle selects the next matching object from that sender image.
enum class ipc_v1_object_kind : u32 { endpoint = 1, notification = 2, wait_set = 3, grant = 4 };
enum class ipc_v1_delegation_mode : u32 { authorize = 0, finish = 1, query = 2 };

// These values are scoped to sys_ipc_v1 and are not errno values.
enum class ipc_v1_error : i64 {
    invalid_handle = -101,
    denied = -102,
    invalid_argument = -103,
    unsupported = -104,
    would_block = -105,
    queue_full = -106,
    resources = -107,
    closed = -108,
    timeout = -109,
    buffer_too_small = -110,
    stale_token = -111,
    state = -112,
    address = -113,
    busy = -114
};

enum class ipc_v1_call_phase : u32 {
    not_delivered = 0,
    delivered = 1,
    replied = 2
};
inline constexpr u32 ipc_v1_reply_consumed = 1u << 0;

struct ipc_v1_header {
    u32 version;
    u32 size;
    u64 reserved;
};

struct ipc_v1_page_fault_message {
    u32 version, size;
    u64 backing_cookie, page_index, deadline_ns;
};
static_assert(sizeof(ipc_v1_page_fault_message) == 32 && alignof(ipc_v1_page_fault_message) == 8);

struct ipc_v1_pager_supply {
    ipc_v1_header header;
    u64 token, source;
    u32 disposition, reserved0;
    u64 reserved1;
};
static_assert(sizeof(ipc_v1_pager_supply) == 48 && alignof(ipc_v1_pager_supply) == 8);

struct ipc_v1_pager_supply_grant {
    ipc_v1_header header;
    u64 token, grant_handle;
    u32 page_index, reserved0;
    u64 reserved1;
};
static_assert(sizeof(ipc_v1_pager_supply_grant) == 48 && alignof(ipc_v1_pager_supply_grant) == 8);

// Only the header is populated on input. The caller must be the bootstrap supervisor.
struct ipc_v1_resource_snapshot {
    struct occupancy { u32 used, capacity; };
    ipc_v1_header header;
    u64 sampled_at_ns;
    occupancy endpoints, notifications, wait_sets, grants, grant_mappings, pending_calls;
    u64 reserved;
    u32 queued_calls, delivered_calls, grant_backing_pages, mapped_pages;
};
static_assert(sizeof(ipc_v1_resource_snapshot) == 96);

struct ipc_v1_delegation_authorize {
    ipc_v1_header header;
    u64 source_pid;
    u64 source_handle;
    u64 badge;
    u32 object_kind;
    u32 rights;
    u64 authorization_id;
    u32 mode;
    u32 reserved32;
    u64 handle_out;
    u64 reserved[2];
};
struct ipc_v1_handle_release {
    ipc_v1_header header;
    u64 handle;
    u32 object_kind;
    u32 reserved32;
    u64 reserved[2];
};

struct ipc_v1_object_create {
    ipc_v1_header header; u32 rights; u32 flags; u64 handle_out; u64 reserved[2];
};
struct ipc_v1_object_delegate {
    ipc_v1_header header; u64 handle; u64 target_pid; u64 badge;
    u32 rights; u32 flags; u64 handle_out; u64 reserved[2];
};
struct ipc_v1_notification_signal { ipc_v1_header header; u64 handle; u64 reserved[2]; };
struct ipc_v1_object_close { ipc_v1_header header; u64 handle; u64 reserved[2]; };
struct ipc_v1_notification_wait {
    ipc_v1_header header; u64 handle; u64 deadline_ns; u64 bits_out; u64 reserved[2];
};
struct ipc_v1_wait_set_add {
    ipc_v1_header header; u64 wait_set_handle; u64 source_handle;
    u32 source_kind; u32 flags; u32 source_id_out; u32 reserved32; u64 reserved[2];
};
struct ipc_v1_wait_set_remove {
    ipc_v1_header header; u64 wait_set_handle; u32 source_id; u32 reserved32; u64 reserved[2];
};
struct ipc_v1_wait_event { u32 source_id; u32 kind; u64 value; };
struct ipc_v1_wait_set_wait {
    ipc_v1_header header; u64 handle; u64 deadline_ns; u64 events;
    u32 capacity; u32 count_out; u64 reserved[2];
};

enum class ipc_v1_grant_right : u32 { read_mapping = 1u << 0, write_mapping = 1u << 1, manage = 1u << 2, delegate = 1u << 3 };
inline constexpr u32 ipc_v1_grant_right_all = 0x0fu;
enum class ipc_v1_grant_access : u32 { read = 1, read_write = 3 };

struct ipc_v1_grant_create {
    ipc_v1_header header; u64 source; u64 length; u32 rights; u32 flags;
    u64 length_out; u64 handle_out; u64 reserved[2];
};
struct ipc_v1_grant_map {
    ipc_v1_header header; u64 handle; u64 address; u32 access; u32 reserved32;
    u64 map_id_out; u64 length_out; u64 reserved[2];
};
struct ipc_v1_grant_unmap {
    ipc_v1_header header; u64 handle; u64 map_id; u64 reserved[2];
};
// Input: header and an existing caller-owned handle; other fields are zero.
// Counts cover the whole grant, including the caller's references/mappings.
struct ipc_v1_grant_reference_snapshot {
    ipc_v1_header header;
    u64 handle;
    u32 holders, mappings;
    u64 reserved;
};

struct ipc_v1_feature_query {
    ipc_v1_header header;
    u64 known_features;
    u64 supported_features;
    u32 max_message_bytes;
    u32 max_handles_per_process;
    u32 max_endpoints_system;
    u32 max_pending_calls;
    u32 max_queue_per_endpoint;
    u32 max_reply_tokens_per_process;
    // Keep the former reserved word zero unless the query explicitly opts in.
    u64 direct_switch_count;
    u64 reserved;
};

// Input-only, per-image monotonic selection. The default is eight handles.
struct ipc_v1_handle_profile {
    ipc_v1_header header;
    u32 limit, reserved32;
    u64 reserved;
};

struct ipc_v1_endpoint_create {
    ipc_v1_header header;
    u32 rights;
    u32 flags;
    u64 handle_out;
    u64 reserved[2];
};

struct ipc_v1_endpoint_delegate {
    ipc_v1_header header;
    u64 handle;
    u64 target_pid;
    u64 badge;
    u32 rights;
    u32 flags;
    u64 handle_out;
    u64 reserved[2];
};

struct ipc_v1_endpoint_close {
    ipc_v1_header header;
    u64 handle;
    u64 reserved[2];
};

struct ipc_v1_call {
    ipc_v1_header header;
    u64 handle;
    u64 deadline_ns;
    u64 label;
    u64 send_buffer;
    u64 reply_buffer;
    u32 send_length;
    u32 reply_capacity;
    u32 reply_length_out;
    u32 phase_out;
    u64 reply_label_out;
    u64 reserved;
};

struct ipc_v1_receive {
    ipc_v1_header header;
    u64 handle;
    u64 deadline_ns;
    u64 buffer;
    u32 capacity;
    u32 message_length_out;
    u64 label_out;
    u64 badge_out;
    u64 reply_token_out;
    u64 reserved[2];
};

struct ipc_v1_reply {
    ipc_v1_header header;
    u64 reply_token;
    u64 label;
    u64 buffer;
    u32 length;
    u32 reserved32;
    u64 reserved[2];
};

struct ipc_v1_reply_receive {
    ipc_v1_header header;
    u64 reply_token;
    u64 reply_label;
    u64 reply_buffer;
    u32 reply_length;
    u32 receive_capacity;
    u64 receive_handle;
    u64 deadline_ns;
    u64 receive_buffer;
    u32 reply_consumed_out;
    u32 receive_length_out;
    u64 label_out;
    u64 badge_out;
    u64 next_reply_token_out;
    u64 reserved[2];
};

static_assert(sizeof(ipc_v1_header) == 16);
static_assert(sizeof(ipc_v1_delegation_authorize) == 88);
static_assert(sizeof(ipc_v1_handle_release) == 48);
static_assert(__builtin_offsetof(ipc_v1_delegation_authorize, authorization_id) == 48 &&
              __builtin_offsetof(ipc_v1_delegation_authorize, mode) == 56 &&
              __builtin_offsetof(ipc_v1_delegation_authorize, handle_out) == 64 &&
              __builtin_offsetof(ipc_v1_delegation_authorize, reserved) == 72);
static_assert(__builtin_offsetof(ipc_v1_handle_release, object_kind) == 24);
static_assert(sizeof(ipc_v1_grant_create) == 72 && sizeof(ipc_v1_grant_map) == 72);
static_assert(sizeof(ipc_v1_grant_unmap) == 48);
static_assert(sizeof(ipc_v1_grant_reference_snapshot) == 40 && alignof(ipc_v1_grant_reference_snapshot) == 8);
static_assert(sizeof(ipc_v1_feature_query) == 72);
static_assert(sizeof(ipc_v1_handle_profile) == 32);
static_assert(sizeof(ipc_v1_endpoint_create) == 48);
static_assert(sizeof(ipc_v1_endpoint_delegate) == 72);
static_assert(sizeof(ipc_v1_endpoint_close) == 40);
static_assert(sizeof(ipc_v1_call) == 88);
static_assert(sizeof(ipc_v1_receive) == 88);
static_assert(sizeof(ipc_v1_reply) == 64);
static_assert(sizeof(ipc_v1_reply_receive) == 120);
static_assert(sizeof(ipc_v1_object_create) == 48 && sizeof(ipc_v1_object_delegate) == 72);
static_assert(sizeof(ipc_v1_notification_signal) == 40 && sizeof(ipc_v1_notification_wait) == 56);
static_assert(sizeof(ipc_v1_object_close) == 40);
static_assert(sizeof(ipc_v1_wait_set_add) == 64 && sizeof(ipc_v1_wait_set_remove) == 48);
static_assert(sizeof(ipc_v1_wait_event) == 16 && sizeof(ipc_v1_wait_set_wait) == 64);
static_assert(__builtin_offsetof(ipc_v1_header, reserved) == 8);
static_assert(__builtin_offsetof(ipc_v1_feature_query, known_features) == 16 &&
              __builtin_offsetof(ipc_v1_feature_query, max_message_bytes) == 32 &&
              __builtin_offsetof(ipc_v1_feature_query, direct_switch_count) == 56 &&
              __builtin_offsetof(ipc_v1_feature_query, reserved) == 64);
static_assert(__builtin_offsetof(ipc_v1_endpoint_create, handle_out) == 24);
static_assert(__builtin_offsetof(ipc_v1_endpoint_delegate, handle_out) == 48);
static_assert(__builtin_offsetof(ipc_v1_call, send_buffer) == 40 &&
              __builtin_offsetof(ipc_v1_call, phase_out) == 68 &&
              __builtin_offsetof(ipc_v1_call, reply_label_out) == 72 &&
              __builtin_offsetof(ipc_v1_call, reserved) == 80);
static_assert(__builtin_offsetof(ipc_v1_receive, label_out) == 48 &&
              __builtin_offsetof(ipc_v1_receive, reply_token_out) == 64);
static_assert(__builtin_offsetof(ipc_v1_reply, buffer) == 32 &&
              __builtin_offsetof(ipc_v1_reply, reserved) == 48);
static_assert(__builtin_offsetof(ipc_v1_reply_receive, receive_handle) == 48 &&
              __builtin_offsetof(ipc_v1_reply_receive, reply_consumed_out) == 72 &&
              __builtin_offsetof(ipc_v1_reply_receive, reserved) == 104);
}
