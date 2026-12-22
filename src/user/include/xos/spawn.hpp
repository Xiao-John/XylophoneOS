// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/process_abi.hpp>
namespace xos {
inline constexpr u64 startup_extension_magic = 0x32585445534f5855ull;
inline constexpr u32 startup_extension_offset = 64;
inline constexpr u32 startup_page_count = 4;
inline constexpr u32 startup_environment_max = 64;
inline constexpr u32 startup_flag_terminal = 1u << 16;
inline constexpr u64 terminal_image_abi_magic = 0x31595454534f5858ull;
// startup_info keeps its 48-byte ABI prefix. Version 2 uses reserved=64 to
// identify this extension inside the mapped startup area; pointers are user VAs.
struct startup_extension {
    u64 magic;
    u32 environment_count;
    u32 flags;
    u64 environment;
    u64 working_directory;
    u64 open_paths[3];
    u32 open_flags[3];
    u32 file_handles[3];
    u32 reserved;
};
static_assert(sizeof(startup_extension) == 88);
// v3 exec-only extension follows the compatible v2 header at offset 152.
inline constexpr u64 startup_exec_magic = 0x335845534f585546ull;
inline constexpr u32 startup_exec_offset = startup_extension_offset + sizeof(startup_extension);
enum class startup_fd_kind : u32 { kernel = 1, file = 2, pipe_read = 3, pipe_write = 4, terminal = 5 };
struct startup_descriptor { u32 fd, object, kind, handle, flags, reserved; };
struct startup_exec_extension { u64 magic, descriptors; u32 count, reserved; };
static_assert(sizeof(startup_descriptor) == 24 && sizeof(startup_exec_extension) == 24);
inline constexpr u64 startup_terminal_exec_magic = 0x33595454534f5858ull;
inline constexpr u32 startup_terminal_exec_offset = startup_exec_offset + sizeof(startup_exec_extension);
struct startup_terminal_exec_extension { u64 magic, next_sequence; };
static_assert(startup_terminal_exec_offset + sizeof(startup_terminal_exec_extension) == 192);
namespace sdk {
struct spawn_options {
    u32 environment_count = 0;
    const char* const* environment = nullptr;
    // nullptr inherits the service cwd reference; an explicit path is resolved by the parent.
    const char* working_directory = nullptr;
    // -1 inherits the corresponding kernel console/pipe ref; -2 closes it.
    i64 stdio[3] = {-1, -1, -1};
    // A path here is opened by the child's libc startup, replacing that fd.
    const char* open_paths[3] = {nullptr, nullptr, nullptr};
    // Parent-session file handles are transferred to the child as references
    // to the same open description. They preserve shared offset and O_APPEND.
    u32 file_handles[3] = {0, 0, 0};
    u32 open_flags[3] = {0, 0, 0};
    // Legacy direct-child construction authority.
    bool grant_spawn = false;
    // Explicit bounded delegation. A non-supervisor may only grant a smaller
    // depth than it received; zero leaves the child unprivileged.
    u32 delegate_spawn_depth = 0;
    // v3 descriptors are restored by the target's libc startup. Spawn transfers
    // regular Files descriptions once per object, preserving aliases/cursors;
    // exec retains same-session handles through atomic replacement.
    // fd=UINT32_MAX requests last-object CLOEXEC cleanup before new main.
    bool replace_image = false;
    u32 exec_depth_mode = 0;
    u32 descriptor_count = 0;
    const startup_descriptor* descriptors = nullptr;
    // Explicit quiescent generic channels to retain across replacement.
    u32 exec_channel_count = 0;
    const u32* exec_channels = nullptr;
    u32 exec_terminal_send_handle = 0;
    u64 exec_terminal_next_sequence = 0;
    // Runs after the image is mapped but before the child becomes runnable.
    // The caller owns cleanup of any resources created by this callback if
    // either the callback or the subsequent start fails.
    i64 (*prepare_child)(u64 child, void* context) = nullptr;
    void* prepare_context = nullptr;
    // Optional output filled by prepare_child: application-side send handle.
    // The loader maps the startup pages only after that callback succeeds.
    const u32* terminal_send_handle = nullptr;
    // Explicitly grant each unrouted inherited pipe open description to the
    // owned building child. Default false retains the legacy route-only rule.
    // The native limit is 16 references, including fixed stdio routes.
    bool transfer_independent_pipes = false;
    // Explicit parent-side composition of dynamic ready/ack controls with
    // other sys81 controls. Selects existing create_extended (six total),
    // grants no new authority and does not populate terminal startup fields.
    bool extended_control_channels = false;
    // GNU outbound spawn preflights the target's optional .xos.fd receiver
    // limits. An older v3 target may receive the legacy row count.
    bool check_receiver_fd_capacity = false;
};
i64 spawn_file_options(const char* path, u32 argc, const char* const* argv,
                       const spawn_options& options);
}
}
