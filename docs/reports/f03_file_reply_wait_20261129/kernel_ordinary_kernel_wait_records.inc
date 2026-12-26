constexpr u64 user_base = 0x40000000ull;
constexpr u64 user_data_address = 0x40010000ull;
constexpr u64 user_stack_top = 0x40020000ull;
constexpr u64 user_stack_bottom = user_stack_top - 4 * page_size;
constexpr u64 user_limit = process_user_end;
// E03 receiver, supervisor/files bootstrap channels, and bounded generic IPC.
constexpr u32 process_capacity = XOS_PROCESS_CAPACITY;
constexpr u32 system_thread_capacity = XOS_SYSTEM_THREAD_CAPACITY;
constexpr u32 completion_capacity = process_capacity * 2;
constexpr u32 max_endpoints = process_capacity * 2 + 21;
constexpr u32 file_session_count = process_capacity;
constexpr u32 default_message_bytes = 64;
constexpr u32 file_message_bytes = 4096;
constexpr u32 kernel_stack_bytes = 4096;
// Must outlast the longest legal note (audio::max_note_ms) plus worker
// startup and scheduling delay, otherwise a max-length note expires first.
constexpr u64 pc_speaker_lease_ns = u64{audio::max_note_ms} * 1000000ull + 500000000ull;
constexpr u32 user_code_selector = 0x2b;
constexpr u32 user_data_selector = 0x33;

enum class task_state : u32 { free, building, fresh, ready, running, waiting, dead };

struct stdio_route { bool valid; bool console; bool writable; u8 pipe_index; };
struct pipe_reference { bool used; u32 token; u8 pipe_index; bool writable; };
struct pipe_object {
    bool used;
    u64 owner_pid, budget_mask;
    u32 references;
    u32 reader_references;
    u32 writer_references;
    u32 head;
    u32 length;
    u8 data[process_pipe_bytes];
};

struct ipc_v1_delegation_permission {
    u64 id, source_pid, source_generation, target_generation, source_handle, badge;
    u32 object_kind, rights;
    u64 received_handle;
};

struct process_record {
#if XOS_COW1_PROBE
    bool cow1_probe_enabled;
    u32 cow1_probe_faults;
    bool cow1_probe_fail_fault;
    bool cow1_probe_fail_files_ack;
    bool cow1_probe_inject_retain;
    u32 cow1_probe_retain_after;
#endif
    u64 cr3;
    u64 pid;
    u64 image_generation;
    ipc_v1_delegation_permission ipc_v1_permission;
    u64 ticks;
    cpu_totals cpu;
    cpu_totals child_cpu;
    // Fixed, kernel-authenticated device grants loaded into the TSS bitmap.
    u32 io_window_first, io_window_length;
    bool pc_speaker_io;
    bool pc_speaker_controller;
    bool pc_speaker_lease_started;
    u64 pc_speaker_deadline_ns;
    task_state state;
    char name[12];
    u32 send_handle;
    u32 recv_handle;
    u32 session_request_handle;
    u32 session_response_handle;
    bool supervisor;
    bool block_access;
    u32 spawn_depth;
    // SL1 identity-carried create authority (shell_launch contract §3).
    // Separate from spawn_depth: set only via sys_process_authority on a
    // building child; copied by fork and exec; never increased by the child.
    bool can_create;
    i32 exit_code;
    u64 parent;
    u64 cancel_parent;
    u64 entry;
    u64 initial_stack;
    u64 startup;
    u32 stdio_mask;
    stdio_route stdio[3];
    pipe_reference pipe_references[process_max_pipe_refs];
    u32 pipe_reference_count;
    u32 user_pages;
    u64 budget_mask, budget_domain_id;
    u32 budget_reserved_pages;
    u32 completion_slot;
    u64 heap_break;
    bool threads_enabled;
    bool threads_prepared;
    u32 thread_limit = thread_max_per_process;
    u64 thread_arena_base = thread_arena_begin;
    u32 primary_thread_slot = system_thread_capacity;
    bool closing;
    u64 exit_owner;
    // A live cleanup window keeps IPC/VM usable; closing denotes forced stop.
    u64 exit_cleanup_deadline_ns;
    i32 exit_cleanup_timeout_status;
    process_foreground foreground;
    bool foreground_active, foreground_cancelled;
    // A fork child resumes a copied syscall frame only after the files service
    // authenticates/clones its session. Depth bounds nested isolated shells;
    // ordinary spawn delegation remains a separate capability.
    u64 fork_source;
    u32 fork_depth;
    bool fork_pending, fork_files_ack;
    // Private, never-runnable image constructor for exec. It owns pages and a
    // temporary kernel stack, but no completion, file session, or pipe routes.
    bool replacement_pending;
    vm_continuation continuation;
    process_outcome deferred_outcome;
    i64 deferred_code;
    u64 deferred_vector, deferred_address, deferred_instruction;
};

struct completion_record { bool used; bool ready; bool published; u64 parent; process_status status; cpu_totals cpu; };
completion_record completions[16];

struct endpoint_record {
    bool used;
    u32 handle;
    u32 derived_from;
    u64 receiver_pid;
    u64 sender_pid;
    u64 owner_pid;
    u32 capacity;
    bool session_response;
    bool generic_channel;
    bool generic;
    u32 channel_id;
    bool pending;
    u32 length;
    u8 data[file_message_bytes];
};
struct ipc_name_record { bool used; u64 owner_pid; char name[32]; };
struct ipc_connection_record {
    bool used;
    u64 service_pid;
    u64 client_pid;
    u32 channel_id;
    ipc_channel service_channel;
};

struct thread_record : thread_lifetime {
    process_record* process;
    u32 arena_slot;
    u64 kernel_rsp;
    u64 kernel_stack_top;
    u64 thread_pointer;
    u64 entry;
    u64 argument;
    u64 initial_stack;
    u32 wait_channels[channel_wait_many_max], wait_channel_count;
    vm_pin user_pin;
    vm_pin ipc_v1_pins[3];
    user_copyout output;
    cpu_totals cpu;
    device_output device_result;
    u64 device_event_token;
    u64 ipc_v1_request_address;
    u64 ipc_v1_payload_address;
    u64 ipc_v1_reply_address;
    u64 ipc_v1_label;
    u64 ipc_v1_badge;
    u64 ipc_v1_token;
    u32 ipc_v1_payload_capacity;
    u32 ipc_v1_call_slot;
    u32 ipc_v1_length;
    u32 ipc_v1_phase;
    u32 ipc_v1_reply_consumed;
    u32 ipc_v1_wait_action;
    u32 ipc_v1_event_count;
    u8 ipc_v1_payload[ipc_v1_max_message_bytes];
    ipc_v1_wait_event ipc_v1_events[ipc_v1_max_wait_set_sources];
    alignas(16) u8 fpu_state[512];
};

enum class ipc_v1_call_state : u32 { free, queued, delivered, replied };
struct ipc_v1_call_record {
    ipc_v1_call_state state;
    u32 endpoint_slot;
    u32 caller_thread_slot;
    u64 order;
    u64 caller_pid;
    u64 receiver_pid;
    u64 reply_token;
    u64 deadline_ns;
    u64 label;
    u64 badge;
    u64 reply_label;
    u32 payload_length;
    u32 reply_capacity;
    u32 reply_length;
    u8 payload[ipc_v1_max_message_bytes];
    u8 reply[ipc_v1_max_message_bytes];
};
