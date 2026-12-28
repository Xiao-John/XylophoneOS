// SPDX-License-Identifier: MIT AND Apache-2.0
// Historical MIT base and pre-migration Apache-2.0 grants are retained.
#include <xos/elf.hpp>
#include <xos/resource_capacity.h>
#include <xos/startup_fd_capacity.h>
#include <xos/tls.hpp>
#include <xos/sdk.hpp>
#include <xos/file_client.hpp>
#include <xos/execution.hpp>
#include <xos/thread_abi.hpp>
#include <xos/fault_sha256.hpp>
#include <xos/vm.hpp>
#include "image_reader.hpp"

extern "C" bool xos_dynamic_spawn_hook(const char*, xos::u32, const char* const*,
    const xos::sdk::spawn_options*, xos::execution::launch_diagnostic*,
    xos::execution::image_receipt*, const xos::execution::image_receipt*, xos::i64*) __attribute__((weak));

namespace xos::sdk {
namespace {
// The supervisor is single threaded. Keep large working objects out of its
// roughly 12 KiB user stack; only one spawn operation can use them at a time.
alignas(16) u8 startup_page[startup_page_count * 4096];
alignas(16) u8 page_buffer[4096];
file::client file_client;
bool file_client_ready;

using loader::file_read;
using loader::opened_file;

// A PT_LOAD spans consecutive bytes on the held file. Carry the tail of
// one Files response into the next page, bounded by this segment's file
// extent. The buffered bytes never cross into padding, BSS or a new segment.
struct segment_stream {
    u64 offset, remaining;
    u32 consumed = 0, available = 0;

    bool copy(void* source, u8* buffer, u8* output, u32 length) {
        constexpr u32 capacity = file::response_data_size;
        static_assert(capacity > 0 && capacity <= sizeof(startup_page));
        while (length != 0) {
            if (consumed == available) {
                const u32 chunk = remaining < capacity
                    ? static_cast<u32>(remaining) : capacity;
                if (!chunk || !file_read(source, offset, buffer, chunk)) return false;
                offset += chunk;
                remaining -= chunk;
                consumed = 0;
                available = chunk;
            }
            const u32 count = length < available - consumed ? length : available - consumed;
            __builtin_memcpy(output, buffer + consumed, count);
            consumed += count;
            output += count;
            length -= count;
        }
        return true;
    }
};

class verified_image_snapshot {
public:
    ~verified_image_snapshot() { (void)release(); }

    // VM pressure or an older kernel can retain the streaming reader. A
    // failed cleanup must stop the launch rather than fall back with a leak.
    i64 prepare(u32 size) {
        const u64 rounded = (static_cast<u64>(size) + vm_page_size - 1) & ~(vm_page_size - 1);
        const u64 pages = rounded / vm_page_size;
        if (pages == 0 || pages > process_max_pages) { return 0; }
        // Ordinary launchers can query their own thread and budget records.
        // Keep enough physical and shared credits for a full child image.
        thread_stats available{};
        if (syscall(sys_thread_stats, reinterpret_cast<u64>(&available)) != 0 ||
            available.header.version != thread_abi_version || available.header.size != sizeof(available) ||
            available.header.reserved != 0 || available.free_pages <= pages + process_max_pages ||
            available.process_user_pages > process_max_pages - pages ||
            !budget_allows_copy(pages)) { return 0; }
        const i64 address = vm_reserve(0, rounded);
        if (address <= 0) { return 0; }
        address_ = static_cast<u64>(address);
        length_ = rounded;
        for (u64 offset = 0; offset < length_;) {
            const u64 remaining = length_ - offset;
            const u64 batch = remaining > vm_batch ? vm_batch : remaining;
            if (vm_change(vm_operation::commit, address_ + offset, batch, vm_protection::read_write) != 0) {
                return release();
            }
            offset += batch;
        }
        return 0;
    }

    u8* data() const { return reinterpret_cast<u8*>(address_); }

    i64 release() {
        while (length_ != 0) {
            const u64 batch = length_ > vm_batch ? vm_batch : length_;
            const i64 result = vm_change(vm_operation::unmap, address_, batch);
            if (result != 0) { return result; }
            address_ += batch;
            length_ -= batch;
        }
        address_ = 0;
        return 0;
    }

private:
    // Query the newest inherited domain. These samples do not reserve pages:
    // VM and child mapping still check every ancestor at admission time.
    static bool budget_allows_copy(u64 pages) {
        const u64 self = pid();
        process_budget_snapshot budget{};
        if (!self || query_process_budget(self, budget) != 0 ||
            budget.version != process_budget_version || budget.size != sizeof(budget) ||
            budget.pid != self || !budget.image_generation) return false;
        if (!budget.domain_id)
            return !budget.owner_pid && !budget.flags && !budget.limits.pages && !budget.usage.pages;
        return budget.owner_pid && budget.flags == process_budget_active &&
            budget.usage.pages <= budget.limits.pages &&
            budget.limits.pages - budget.usage.pages >= pages + process_max_pages;
    }

    // The VM continuation can stage at most this many pages in an operation.
    static constexpr u64 vm_batch = 4096 * vm_page_size;
    u64 address_ = 0;
    u64 length_ = 0;
};

// Startup opt-ins are file-backed ELF sections. Read them from the same
// source used to inspect and map the executable.
bool image_opt_in(elf::read_exact_fn read, void* context, u64 size,
                  const elf::load_plan& plan, const char* expected, u32 name_size,
                  u64 magic, u32 version, bool* absent = nullptr,
                  xos_startup_fd_capacity* capacity = nullptr) {
    if (absent != nullptr) *absent = false;
    u8 header[64], section[64], strings[64], name[16], record[sizeof(xos_startup_fd_capacity)];
    const u32 record_size = capacity ? sizeof(*capacity) : 16u;
    auto value = [](const u8* bytes, u32 count) {
        u64 result = 0;
        for (u32 i = 0; i < count; ++i) result |= u64{bytes[i]} << (i * 8);
        return result;
    };
    auto range = [size](u64 offset, u64 length) { return offset <= size && length <= size-offset; };
    if (!read(context,0,header,sizeof(header))) return false;
    const u64 offset=value(header+40,8), count=value(header+60,2), names=value(header+62,2);
    if (!offset && !count && !names) {
        if (absent != nullptr) *absent = true;
        return false;
    }
    if (value(header+58,2)!=64 || !count || count>4096 || names>=count ||
        !range(offset,count*64) || !read(context,offset+names*64,strings,64)) return false;
    if (capacity && value(strings+4,4) != 3) return false;
    const u64 string_offset=value(strings+24,8), string_size=value(strings+32,8);
    if (!range(string_offset,string_size)) return false;
    bool found_capacity = false;
    for (u64 i=0;i<count;++i) {
        if (!read(context,offset+i*64,section,64)) return false;
        const u64 label=value(section,4);
        if (name_size > sizeof(name) || label>=string_size) return false;
        if (name_size>string_size-label) continue;
        if (!read(context,string_offset+label,name,name_size)) return false;
        bool matches=true;
        for (u32 j=0;j<name_size;++j) matches=matches && name[j]==static_cast<u8>(expected[j]);
        if (!matches) continue;
        if (found_capacity) return false;
        const u64 flags=value(section+8,8), address=value(section+16,8);
        const u64 file=value(section+24,8), bytes=value(section+32,8);
        if (value(section+4,4)!=1 || !(flags&2) || (flags&1) || bytes!=record_size ||
            (capacity && (flags&4)) || !range(file,bytes) || !read(context,file,record,record_size) ||
            value(record,8)!=magic || value(record+8,4)!=version || value(record+12,4)!=record_size) return false;
        bool file_backed = false;
        for (u32 j=0;j<plan.count;++j) {
            const auto& segment=plan.segments[j];
            if (!(segment.permissions&map_write) && (!capacity || segment.permissions == map_read) &&
                file>=segment.offset && file-segment.offset<=segment.file_bytes &&
                bytes<=segment.file_bytes-(file-segment.offset) && address==segment.address+(file-segment.offset)) {
                file_backed = true;
                break;
            }
        }
        if (!file_backed) return false;
        if (!capacity) return true;
        *capacity = {value(record,8), version, record_size,
                     static_cast<u32>(value(record+16,4)), static_cast<u32>(value(record+20,4)),
                     static_cast<u32>(value(record+24,4)), static_cast<u32>(value(record+28,4))};
        found_capacity = true;
    }
    if (absent != nullptr) *absent = !found_capacity;
    return found_capacity;
}

bool receiver_accepts_fds(elf::read_exact_fn read, void* context, u64 size,
                         const elf::load_plan& plan, const spawn_options& options) {
    if (!options.descriptors || options.descriptor_count > XOS_DESCRIPTOR_CAPACITY) return false;
    bool missing = false;
    xos_startup_fd_capacity capacity{};
    if (!image_opt_in(read, context, size, plan, ".xos.fd", 8, XOS_STARTUP_FD_CAPACITY_MAGIC,
                      XOS_STARTUP_FD_CAPACITY_VERSION, &missing, &capacity)) {
        if (!missing) return false;
        // A legacy CRT can have 32-entry descriptor and open object tables
        // even when the sender has a larger FD profile and only a few rows.
        capacity.rows = XOS_STARTUP_FD_LEGACY_LIMIT;
        capacity.fd_slots = XOS_STARTUP_FD_LEGACY_LIMIT;
        capacity.object_slots = XOS_STARTUP_FD_LEGACY_LIMIT;
    }
    const auto valid_limit = [](u32 value) { return value >= 32 && value <= 512 && value % 32 == 0; };
    if (capacity.reserved || !valid_limit(capacity.rows) || !valid_limit(capacity.fd_slots) ||
        !valid_limit(capacity.object_slots) || options.descriptor_count > capacity.rows) return false;
    for (u32 index = 0; index < options.descriptor_count; ++index) {
        const auto& row = options.descriptors[index];
        if (row.fd >= capacity.fd_slots || row.object >= capacity.object_slots) return false;
    }
    return true;
}

// A v3 snapshot can describe just the kernel routes that v2 already carries.
// Preserve ordinary static callers only when that representation is exact;
// never discard an extra FD, Files ownership, cleanup record or status flag.
bool legacy_stdio_snapshot(const spawn_options& options) {
    if (options.replace_image || !options.descriptors || options.descriptor_count > 3 ||
        options.terminal_send_handle || options.exec_terminal_send_handle) return false;
    u32 seen = 0;
    for (u32 fd = 0; fd < 3; ++fd) {
        if (options.file_handles[fd] || options.open_paths[fd] || options.open_flags[fd]) return false;
    }
    for (u32 i = 0; i < options.descriptor_count; ++i) {
        const auto& item = options.descriptors[i];
        if (item.fd >= 3 || item.object >= 32 || item.reserved || (seen & (1u << item.fd)) ||
            item.flags != (item.fd == 0 ? 0u : 1u)) return false;
        const auto kind = static_cast<startup_fd_kind>(item.kind);
        if (kind == startup_fd_kind::kernel) {
            if (item.handle > 2 || ((item.fd == 0) != (item.handle == 0))) return false;
        } else if (kind == startup_fd_kind::pipe_read || kind == startup_fd_kind::pipe_write) {
            if (item.handle < process_pipe_token_min ||
                ((item.fd == 0) != (kind == startup_fd_kind::pipe_read))) return false;
        } else return false;
        const i64 route = options.stdio[item.fd] == -1 ? static_cast<i64>(item.fd) : options.stdio[item.fd];
        if (route != static_cast<i64>(item.handle)) return false;
        for (u32 j = 0; j < i; ++j) {
            const auto& previous = options.descriptors[j];
            const bool same_route = item.kind == previous.kind && item.handle == previous.handle;
            if ((item.object == previous.object) != same_route) return false;
        }
        seen |= 1u << item.fd;
    }
    for (u32 fd = 0; fd < 3; ++fd) {
        if (!(seen & (1u << fd)) && options.stdio[fd] != -2) return false;
    }
    return true;
}

// A terminal replacement keeps its actor pair, and an explicitly composed
// dynamic replacement also keeps its independent READY/ACK controller pair.
// Authenticate roles against native metadata before creating the replacement;
// copying an integer into the preservation array is never authority.
i64 validate_terminal_exec(const spawn_options& options) {
    const u32 count = options.exec_channel_count;
    if ((count != 2 && count != 4) || !options.exec_channels ||
        !options.exec_terminal_next_sequence ||
        (options.exec_channels[0] != options.exec_terminal_send_handle &&
         options.exec_channels[1] != options.exec_terminal_send_handle))
        return process_error_invalid;
    channel_info found[exec_preserve_channels_max]{};
    for (u32 i = 0; i < count; ++i) {
        if (!options.exec_channels[i]) return process_error_invalid;
        for (u32 j = 0; j < i; ++j)
            if (options.exec_channels[i] == options.exec_channels[j]) return process_error_invalid;
    }
    u32 seen = 0;
    for (u32 ordinal = 0; ordinal < 32; ++ordinal) {
        channel_info info{};
        const i64 result = channel_get(ordinal, info);
        if (result == thread_error_not_found) break;
        if (result != 0) return result;
        if (info.version != channel_version || info.size != sizeof(info)) return process_error_state;
        for (u32 i = 0; i < count; ++i) {
            if (info.handle != options.exec_channels[i]) continue;
            if (seen & (1u << i)) return process_error_state;
            found[i] = info; seen |= 1u << i;
        }
    }
    if (seen != (1u << count) - 1) return process_error_denied;
    const auto pair = [&](u32 first) {
        return found[first].peer_pid && found[first].controller_pid &&
            found[first].peer_pid == found[first + 1].peer_pid &&
            found[first].controller_pid == found[first + 1].controller_pid &&
            ((found[first].rights == channel_send && found[first + 1].rights == channel_receive) ||
             (found[first].rights == channel_receive && found[first + 1].rights == channel_send));
    };
    if (!pair(0) || found[0].peer_pid == found[0].controller_pid) return process_error_denied;
    const u32 send = found[0].rights == channel_send ? 0 : 1;
    if (found[send].handle != options.exec_terminal_send_handle) return process_error_denied;
    if (count == 4 && (!pair(2) || found[2].rights != channel_send ||
                      found[2].peer_pid != found[2].controller_pid)) return process_error_denied;
    return 0;
}

i64 spawn_reader(const char* name, u64 size, elf::read_exact_fn read_exact,
                 void* read_context, u32 argc, const char* const* argv,
                 bool close_file, u32 file_handle, const spawn_options* options = nullptr,
                 execution::launch_diagnostic* diagnostic = nullptr,
                 verified_image_snapshot* snapshot = nullptr,
                 i64 (*pinned_prepare)(u64, void*) = nullptr, void* pinned_context = nullptr,
                 bool allow_legacy_stdio = true) {
    if (diagnostic != nullptr) { *diagnostic = {execution::launch_stage::none, 0, elf::error::none}; }
    if (argc == 0 || argc > process_max_args || argv == nullptr ||
        read_exact == nullptr || name == nullptr) {
        if (diagnostic != nullptr) { *diagnostic = {execution::launch_stage::prepare, process_error_invalid, elf::error::none}; }
        if (close_file) { (void)file_client.close(file_handle); }
        return process_error_invalid;
    }
    elf::load_plan plan{};
    const auto inspected = elf::inspect_reader(read_exact, read_context, size,
                                                target_elf_machine(), plan);
    if (inspected != elf::error::none) {
        if (diagnostic != nullptr) { *diagnostic = {execution::launch_stage::inspect, process_error_invalid, inspected}; }
        else { print("elf: rejected reason="); print(elf::error_name(inspected)); print("\n"); }
        if (close_file) { (void)file_client.close(file_handle); }
        return process_error_invalid;
    }

    auto fail_before_create = [&](i64 error) {
        if (diagnostic != nullptr && diagnostic->stage == execution::launch_stage::none) {
            *diagnostic = {execution::launch_stage::prepare, error, elf::error::none};
        }
        if (close_file) { (void)file_client.close(file_handle); }
        return error;
    };
    const bool replacing = options != nullptr && options->replace_image;
    if (replacing && options->transfer_independent_pipes) {
        return fail_before_create(process_error_invalid);
    }
    bool descriptor_startup = replacing || (options != nullptr && options->descriptor_count != 0);
    if (options != nullptr && (options->exec_channel_count > exec_preserve_channels_max ||
        (options->exec_channel_count != 0 && (!replacing || options->exec_channels == nullptr)))) {
        return fail_before_create(process_error_invalid);
    }
    if (replacing && options->prepare_child != nullptr) {
        return fail_before_create(process_error_invalid);
    }
    const bool terminal_startup = options != nullptr && options->terminal_send_handle != nullptr;
    const bool terminal_exec = options != nullptr && options->exec_terminal_send_handle != 0;
    if (terminal_exec) {
        if (!replacing) return fail_before_create(process_error_invalid);
        const i64 admitted = validate_terminal_exec(*options);
        if (admitted != 0) return fail_before_create(admitted);
    }
    if (terminal_startup) {
        if (replacing || options->prepare_child == nullptr) return fail_before_create(process_error_invalid);
        for (u32 fd = 0; fd < 3; ++fd) {
            if (options->stdio[fd] != -2 || options->file_handles[fd] != 0 || options->open_paths[fd] != nullptr)
                return fail_before_create(process_error_invalid);
        }
    }
    bool inherits_file = false;
    if (options != nullptr) {
        for (u32 fd=0;fd<3;++fd) inherits_file = inherits_file || options->file_handles[fd] != 0;
    }
    // Pre-B2 static CRTs silently ignore file_handles. Never report successful
    // inheritance into an unadvertised target or reopen its paths as a proxy.
    bool exec_opt_in_absent = false;
    if ((descriptor_startup || inherits_file) && !image_opt_in(read_exact, read_context, size, plan,
                                                      ".xos.exec", 10, exec_image_abi_magic, 3, &exec_opt_in_absent)) {
        if (allow_legacy_stdio && exec_opt_in_absent && !inherits_file && options != nullptr && legacy_stdio_snapshot(*options)) {
            descriptor_startup = false;
        } else {
            if (diagnostic != nullptr) *diagnostic = {execution::launch_stage::inspect, thread_error_unsupported, elf::error::none};
            return fail_before_create(thread_error_unsupported);
        }
    }
    if (descriptor_startup && !replacing && options->check_receiver_fd_capacity &&
        !receiver_accepts_fds(read_exact, read_context, size, plan, *options)) {
        if (diagnostic != nullptr) *diagnostic = {execution::launch_stage::inspect, thread_error_unsupported, elf::error::none};
        return fail_before_create(thread_error_unsupported);
    }
    if ((terminal_startup || terminal_exec) && !image_opt_in(read_exact, read_context, size, plan,
                                          ".xos.tty", 9, terminal_image_abi_magic, 1)) {
        if (diagnostic != nullptr) *diagnostic = {execution::launch_stage::inspect, thread_error_unsupported, elf::error::none};
        return fail_before_create(thread_error_unsupported);
    }
    const u32 env_count = options == nullptr ? 0 : options->environment_count;
    if (env_count > startup_environment_max || (env_count != 0 && options->environment == nullptr)) {
        return fail_before_create(process_error_invalid);
    }
    auto* page = startup_page;
    for (usize i = 0; i < sizeof(startup_page); ++i) { page[i] = 0; }
    const u64 startup_address = process_stack_top - sizeof(startup_page);
    const usize argv_offset = descriptor_startup ? 192 : options == nullptr ? 64 : 160;
    const usize env_offset = argv_offset + (argc + 1) * sizeof(u64);
    usize position = (env_offset + (env_count + 1) * sizeof(u64) + 15) & ~usize{15};
    auto* startup = reinterpret_cast<startup_info*>(page);
    *startup = {startup_magic, descriptor_startup ? 3u : options == nullptr ? 1u : 2u, sizeof(startup_info), argc, 3,
                startup_address + argv_offset, {0, 1, 2},
                options == nullptr ? 0u : startup_extension_offset};
    auto* arguments = reinterpret_cast<u64*>(page + argv_offset);
    auto* environments = reinterpret_cast<u64*>(page + env_offset);
    auto put_string = [&](const char* text, u64& destination) {
        if (text == nullptr) { return false; }
        usize n = 0;
        while (n < (replacing ? process_max_exec_arg_bytes : process_max_arg_bytes) && text[n] != '\0') { ++n; }
        if (n == (replacing ? process_max_exec_arg_bytes : process_max_arg_bytes) || position > sizeof(startup_page) ||
            n + 1 > sizeof(startup_page) - position) { return false; }
        destination = startup_address + position;
        for (usize i = 0; i <= n; ++i) { page[position++] = static_cast<u8>(text[i]); }
        return true;
    };
    for (u32 i = 0; i < argc; ++i) {
        if (!put_string(argv[i], arguments[i])) { return fail_before_create(process_error_invalid); }
    }
    for (u32 i = 0; i < env_count; ++i) {
        if (!put_string(options->environment[i], environments[i])) { return fail_before_create(process_error_invalid); }
    }
    if (options != nullptr) {
        auto* extension = reinterpret_cast<startup_extension*>(page + startup_extension_offset);
        extension->magic = startup_extension_magic;
        extension->environment_count = env_count;
        if (terminal_exec) {
            extension->flags |= startup_flag_terminal;
            extension->reserved = options->exec_terminal_send_handle;
            auto* state = reinterpret_cast<startup_terminal_exec_extension*>(page + startup_terminal_exec_offset);
            *state = {startup_terminal_exec_magic, options->exec_terminal_next_sequence};
        }
        for (u32 fd = 0; fd < 3; ++fd) {
            if (options->stdio[fd] == -2) { extension->flags |= 1u << fd; }
            if (options->file_handles[fd] != 0) { extension->flags |= 1u << (8 + fd); }
        }
        extension->environment = startup_address + env_offset;
        if (options->working_directory != nullptr &&
            !put_string(options->working_directory, extension->working_directory)) {
            return fail_before_create(process_error_invalid);
        }
        for (u32 fd = 0; fd < 3; ++fd) {
            if (options->open_paths[fd] != nullptr &&
                !put_string(options->open_paths[fd], extension->open_paths[fd])) {
                return fail_before_create(process_error_invalid);
            }
            extension->open_flags[fd] = options->open_flags[fd];
        }
    }

    if (descriptor_startup) {
        if (options->descriptor_count > XOS_DESCRIPTOR_CAPACITY ||
            (options->descriptor_count && options->descriptors == nullptr)) {
            return fail_before_create(process_error_invalid);
        }
        position = (position + 7) & ~usize{7};
        const usize bytes = static_cast<usize>(options->descriptor_count) * sizeof(startup_descriptor);
        if (position > sizeof(startup_page) || bytes > sizeof(startup_page) - position) {
            return fail_before_create(process_error_invalid);
        }
        auto* execution = reinterpret_cast<startup_exec_extension*>(page + startup_exec_offset);
        *execution = {startup_exec_magic, startup_address + position, options->descriptor_count, 0};
        for (usize i = 0; i < bytes; ++i) {
            page[position + i] = reinterpret_cast<const u8*>(options->descriptors)[i];
        }
    }
    const usize name_size = length(name);
    const u64 name_length = name_size > 11 ? 11 : name_size;
    const i64 child = syscall(replacing ? sys_process_exec_prepare : sys_process_create, options == nullptr ? 7u : 0u, reinterpret_cast<u64>(name), name_length);
    if (child < 0) {
        if (diagnostic != nullptr) { *diagnostic = {execution::launch_stage::create, child, elf::error::none}; }
        if (close_file) { (void)file_client.close(file_handle); }
        return child;
    }
    process_page mapping{};
    i64 result = 0;
    if (options != nullptr && !replacing) {
        auto* extension = reinterpret_cast<startup_extension*>(page + startup_extension_offset);
        if (!file_client_ready) {
            file_client_ready = file_client.init();
            if (!file_client_ready) { result = static_cast<i64>(file::status::io); }
        }
        if (result >= 0) {
            result = static_cast<i64>(file::status::would_block);
            for (u32 attempt = 0; attempt < 64 && result == static_cast<i64>(file::status::would_block); ++attempt) {
                result = file_client.set_cwd(options->working_directory, static_cast<u64>(child));
                if (result == static_cast<i64>(file::status::would_block)) { yield(); }
            }
        }
        if (result < 0 && diagnostic != nullptr) {
            *diagnostic = {execution::launch_stage::file_setup, result, elf::error::none};
        }
        for (u32 fd = 0; result >= 0 && fd < 3; ++fd) {
            if (options->file_handles[fd] != 0) {
                if (options->open_paths[fd] != nullptr) { result = process_error_invalid; break; }
                i64 transferred = static_cast<i64>(file::status::would_block);
                u32 target_handle = 0;
                for (u32 attempt = 0; attempt < 64 &&
                     transferred == static_cast<i64>(file::status::would_block); ++attempt) {
                    transferred = file_client.transfer(options->file_handles[fd],
                                                       static_cast<u64>(child), target_handle);
                    if (transferred == static_cast<i64>(file::status::would_block)) { yield(); }
                }
                if (transferred < 0) {
                    result = transferred;
                    if (diagnostic != nullptr) {
                        *diagnostic = {execution::launch_stage::file_setup, result, elf::error::none};
                    }
                    break;
                }
                extension->file_handles[fd] = target_handle;
                continue;
            }
            if (options->open_paths[fd] != nullptr || options->stdio[fd] == -2) { continue; }
            const u64 source = options->stdio[fd] == -1 ? fd : static_cast<u64>(options->stdio[fd]);
            result = syscall(sys_process_stdio, static_cast<u64>(child), fd, source);
        }
        if (result >= 0 && descriptor_startup) {
            const auto* descriptor_extension = reinterpret_cast<const startup_exec_extension*>(page + startup_exec_offset);
            auto* descriptors = reinterpret_cast<startup_descriptor*>(page + descriptor_extension->descriptors - startup_address);
            u32 transferred[XOS_DESCRIPTOR_CAPACITY]{};
            u32 object_routes[XOS_DESCRIPTOR_CAPACITY]{};
            u32 object_pipes[XOS_DESCRIPTOR_CAPACITY]{};
            process_pipe_transfer pipe_transfer{1, sizeof(process_pipe_transfer), 0, 0, {}};
            u32 used_routes = 0;
            for (u32 i = 0; result >= 0 && i < options->descriptor_count; ++i) {
                auto& descriptor = descriptors[i];
                if (descriptor.fd >= XOS_DESCRIPTOR_CAPACITY || descriptor.object >= XOS_DESCRIPTOR_CAPACITY || descriptor.reserved
                    || descriptor.kind < 1 || descriptor.kind > 5) {
                    result = process_error_invalid;
                    break;
                }
                const auto& source = options->descriptors[i];
                for (u32 previous = 0; previous < i; ++previous) {
                    const auto& alias = options->descriptors[previous];
                    const bool same_object = source.object == alias.object;
                    const bool same_handle = source.kind == alias.kind && source.handle == alias.handle;
                    if (source.fd == alias.fd || same_object != same_handle ||
                        (same_object && source.flags != alias.flags)) {
                        result = process_error_invalid;
                        break;
                    }
                }
                if (result < 0) break;
                if (descriptor.kind == 1 || descriptor.kind == 3 || descriptor.kind == 4) {
                    // Fixed stdio routes keep the legacy representation.
                    // Explicitly enabled independent objects instead enter
                    // the child's private token table in one atomic batch.
                    // Every alias uses the same chosen representation. Exec
                    // retains its native handles and never enters this block.
                    if (object_routes[descriptor.object]) {
                        descriptor.kind = static_cast<u32>(startup_fd_kind::kernel);
                        descriptor.handle = object_routes[descriptor.object] - 1;
                        continue;
                    }
                    // Independent aliases are granted once per open object,
                    // then all aliases use that one child-owned native token.
                    if (object_pipes[descriptor.object]) continue;
                    const bool readable = descriptor.kind == 3 ||
                        (descriptor.kind == 1 && descriptor.handle == 0);
                    if ((descriptor.kind == 1 && descriptor.handle > 2) ||
                        (descriptor.kind != 1 && descriptor.handle < process_pipe_token_min)) {
                        result = process_error_invalid;
                        break;
                    }
                    u32 route = 3;
                    for (u32 fd = 0; fd < 3; ++fd) {
                        const i64 inherited = options->stdio[fd] == -1
                            ? static_cast<i64>(fd) : options->stdio[fd];
                        if ((fd == 0) == readable && inherited == static_cast<i64>(descriptor.handle) &&
                            options->file_handles[fd] == 0 && options->open_paths[fd] == nullptr) {
                            route = fd;
                            break;
                        }
                    }
                    // A retained extra-FD kernel alias can outlive its original
                    // user stdio slot. Use a vacant transport route without
                    // adding that slot to the child's POSIX descriptor table.
                    if (route == 3 && descriptor.kind == 1) {
                        for (u32 fd = 0; fd < 3; ++fd) {
                            if ((fd == 0) == readable && options->stdio[fd] == -2 &&
                                !(used_routes & (1u << fd)) && options->file_handles[fd] == 0 &&
                                options->open_paths[fd] == nullptr) {
                                result = syscall(sys_process_stdio, static_cast<u64>(child), fd,
                                                 descriptor.handle);
                                if (result == 0) route = fd;
                                break;
                            }
                        }
                    }
                    if (result < 0) break;
                    if (route == 3 && descriptor.kind != 1 && options->transfer_independent_pipes) {
                        if (pipe_transfer.count == process_max_pipe_refs) {
                            result = process_error_resources;
                            break;
                        }
                        pipe_transfer.entries[pipe_transfer.count].source = descriptor.handle;
                        object_pipes[descriptor.object] = ++pipe_transfer.count;
                        continue;
                    }
                    if (route == 3) { result = process_error_invalid; break; }
                    descriptor.kind = static_cast<u32>(startup_fd_kind::kernel);
                    descriptor.handle = route;
                    object_routes[descriptor.object] = route + 1;
                    used_routes |= 1u << route;
                    continue;
                }
                if (descriptor.kind != 2) continue;
                u32& target = transferred[descriptor.object];
                if (!target) result = file_client.transfer(descriptor.handle, static_cast<u64>(child), target);
                if (result == 0) descriptor.handle = target;
            }
            // Aliased stdio can create two native routes but owns only one
            // v3 open description. Retire every unused route before start so
            // close(last FD) really releases the last child pipe endpoint.
            for (u32 fd = 0; result >= 0 && fd < 3; ++fd) {
                if (!(used_routes & (1u << fd)))
                    result = syscall(sys_process_stdio, static_cast<u64>(child), fd, process_stdio_close);
            }
            if (result >= 0 && pipe_transfer.count != 0) {
                result = transfer_pipes(static_cast<u64>(child), pipe_transfer);
                if (result == 0) {
                    for (u32 i = 0; i < options->descriptor_count; ++i) {
                        auto& descriptor = descriptors[i];
                        const u32 pipe = object_pipes[descriptor.object];
                        if (pipe) descriptor.handle = pipe_transfer.entries[pipe - 1].target;
                    }
                }
            }
        }
        if (result >= 0 && options->delegate_spawn_depth != 0) {
            result = syscall(sys_process_delegate, static_cast<u64>(child),
                             options->delegate_spawn_depth);
        } else if (result >= 0 && options->grant_spawn) {
            result = syscall(sys_process_grant, static_cast<u64>(child), 1);
        }
    }
    for (u32 index = 0; !terminal_startup && result >= 0 && index < startup_page_count; ++index) {
        mapping = {startup_address + u64{index} * 4096,
                   reinterpret_cast<u64>(page + index * 4096), 4096, map_read | map_write};
        result = syscall(sys_process_map, static_cast<u64>(child), reinterpret_cast<u64>(&mapping));
    }
    // sys_process_map has copied the startup pages into the child. Reuse
    // their scratch space only after that copy. Terminal startup defers it
    // until the send handle is ready and must keep the pages intact.
    const bool stream_file = !terminal_startup && read_exact == file_read;
    for (u32 i = 0; result >= 0 && i < plan.count; ++i) {
        const auto& segment = plan.segments[i];
        segment_stream stream{segment.offset, segment.file_bytes};
        const u64 first = segment.address & ~u64{4095};
        const u64 end = (segment.address + segment.memory_bytes + 4095) & ~u64{4095};
        for (u64 address = first; address < end; address += 4096) {
            const u64 start = address > segment.address ? address : segment.address;
            u64 file_end = segment.address + segment.file_bytes;
            if (file_end > address + 4096) { file_end = address + 4096; }
            u8* const output = page_buffer + (start - address);
            const auto count = start < file_end ? static_cast<u32>(file_end - start) : 0u;
            // Full pages of a verified private snapshot already have the
            // exact bytes for process_map. Keep padding and BSS zero-filled.
            const u64 offset = segment.offset + start - segment.address;
            const u8* mapping_source = page_buffer;
            if (snapshot && count == sizeof(page_buffer) && read_exact == loader::memory_read &&
                offset <= size && count <= size - offset) {
                mapping_source = snapshot->data() + offset;
            } else if (count && count < sizeof(page_buffer)) {
                __builtin_memset(page_buffer, 0, sizeof(page_buffer));
            }
            if (mapping_source == page_buffer && count && !(stream_file
                    ? stream.copy(read_context, startup_page, output, count)
                    : read_exact(read_context, offset, output, count))) {
                result = static_cast<i64>(file::status::io);
                if (diagnostic != nullptr) {
                    *diagnostic = {execution::launch_stage::file_setup, result, elf::error::io};
                }
                break;
            }
            mapping = {address, count ? reinterpret_cast<u64>(mapping_source) : 0, count ? 4096u : 0u,
                       segment.permissions};
            result = syscall(sys_process_map, static_cast<u64>(child),
                              reinterpret_cast<u64>(&mapping));
            if (result < 0) { break; }
        }
    }
    for (u64 address = process_stack_bottom; result >= 0 && address < startup_address;
         address += 4096) {
        mapping = {address, 0, 0, map_read | map_write};
        result = syscall(sys_process_map, static_cast<u64>(child),
                          reinterpret_cast<u64>(&mapping));
    }

    if (result >= 0) {
        result = map_static_tls(plan, read_exact, read_context, static_cast<u64>(child));
    }
    // The open instance pins this file version through validation and all page
    // copies. A close failure is a failed load and must not make a runnable child.
    if (close_file) {
        const i64 closed = file_client.close(file_handle);
        if (result >= 0 && closed < 0) {
            result = closed;
            if (diagnostic != nullptr) {
                *diagnostic = {execution::launch_stage::file_setup, result, elf::error::none};
            }
        }
    }
    if (snapshot != nullptr) {
        const i64 released = snapshot->release();
        if (result >= 0 && released != 0) {
            result = released;
            if (diagnostic != nullptr) {
                *diagnostic = {execution::launch_stage::file_setup, result, elf::error::none};
            }
        }
    }
    if (result >= 0 && options != nullptr && options->prepare_child != nullptr) {
        result = options->prepare_child(static_cast<u64>(child), options->prepare_context);
    }
    if (result >= 0 && pinned_prepare != nullptr) {
        result = pinned_prepare(static_cast<u64>(child), pinned_context);
    }
    if (result >= 0 && terminal_startup) {
        const u32 handle = *options->terminal_send_handle;
        if (handle == 0) result = process_error_invalid;
        else {
            auto* extension = reinterpret_cast<startup_extension*>(page + startup_extension_offset);
            extension->flags |= startup_flag_terminal;
            extension->reserved = handle;
            if (descriptor_startup) {
                auto* state = reinterpret_cast<startup_terminal_exec_extension*>(page + startup_terminal_exec_offset);
                *state = {startup_terminal_exec_magic, 1};
            }
            for (u32 index = 0; result >= 0 && index < startup_page_count; ++index) {
                mapping = {startup_address + u64{index} * 4096,
                           reinterpret_cast<u64>(page + index * 4096), 4096, map_read | map_write};
                result = syscall(sys_process_map, static_cast<u64>(child), reinterpret_cast<u64>(&mapping));
            }
        }
    }
    if (result >= 0) {
        process_entry entry{plan.entry, startup_address - 16, startup_address};
        process_exec_channel_entry extended{};
        u64 commit_flags = replacing ? options->exec_depth_mode : 0;
        const void* entry_pointer = &entry;
        if (replacing && options->exec_channel_count != 0) {
            extended.entry = entry; extended.version = 1; extended.size = sizeof(extended);
            extended.count = options->exec_channel_count;
            for (u32 i = 0; i < extended.count; ++i) extended.channels[i] = options->exec_channels[i];
            commit_flags |= exec_preserve_channels_flag;
            entry_pointer = &extended;
        }
        result = syscall(replacing ? sys_process_exec_commit : sys_process_start, static_cast<u64>(child),
                         reinterpret_cast<u64>(entry_pointer), commit_flags);
        if (result < 0) {
        }
        if (result < 0 && diagnostic != nullptr) {
            *diagnostic = {execution::launch_stage::start, result, elf::error::none};
        }
    }
    if (result < 0) {
        if (diagnostic != nullptr && diagnostic->stage == execution::launch_stage::none) {
            *diagnostic = {execution::launch_stage::map, result, elf::error::none};
        }
        (void)syscall(sys_process_abort, static_cast<u64>(child));
        return result;
    }
    return child;
}
}

i64 spawn_buffer(const char* name, const u8* bytes, u64 size, u32 argc,
                 const char* const* argv) {
    if (name == nullptr || bytes == nullptr || size == 0) {
        return process_error_invalid;
    }
    loader::memory_image source{bytes, size};
    return spawn_reader(name, size, loader::memory_read, &source, argc, argv,
                        false, 0);
}

i64 spawn_buffer_options(const char* name, const u8* bytes, u64 size, u32 argc,
                         const char* const* argv, const spawn_options& options) {
    if (name == nullptr || bytes == nullptr || size == 0) {
        return process_error_invalid;
    }
    loader::memory_image source{bytes, size};
    return spawn_reader(name, size, loader::memory_read, &source, argc, argv,
                        false, 0, &options);
}

i64 spawn_file_impl(const char* path, u32 argc, const char* const* argv, const spawn_options* options) {
    i64 dynamic_result = 0;
    if (xos_dynamic_spawn_hook != nullptr &&
        xos_dynamic_spawn_hook(path, argc, argv, options, nullptr, nullptr, nullptr, &dynamic_result))
        return dynamic_result;
    if (path == nullptr || argc == 0 || argc > process_max_args || argv == nullptr) {
        return process_error_invalid;
    }
    if (!file_client_ready) {
        if (!file_client.init()) { return process_error_resources; }
        file_client_ready = true;
    }
    u32 handle = 0, size = 0, version = 0;
    const i64 opened = file_client.open(path, file::read_only | file::open_pin, handle, size, version);
    (void)version; // The held read-only handle pins the opened version until close;
    if (opened < 0) { return opened; }
    opened_file source{&file_client, handle, size};
    return spawn_reader(path, size, file_read, &source, argc, argv, true, handle, options);
}

i64 spawn_file_diagnosed_impl(const char* path, u32 argc, const char* const* argv,
                              const spawn_options& options,
                              execution::launch_diagnostic& diagnostic, execution::image_receipt* receipt,
                              const execution::image_receipt* expected = nullptr) {
    diagnostic = {execution::launch_stage::none, 0, elf::error::none};
    if (receipt != nullptr) {
        for (u32 i = 0; i < sizeof(receipt->digest); ++i) receipt->digest[i] = 0;
        receipt->size = 0;
    }
    i64 dynamic_result = 0;
    if (xos_dynamic_spawn_hook != nullptr &&
        xos_dynamic_spawn_hook(path, argc, argv, &options, &diagnostic, receipt, expected, &dynamic_result))
        return dynamic_result;
    if (path == nullptr || argc == 0 || argc > process_max_args || argv == nullptr) {
        diagnostic = {execution::launch_stage::prepare, process_error_invalid, elf::error::none};
        return process_error_invalid;
    }
    if (!file_client_ready) {
        if (!file_client.init()) {
            diagnostic = {execution::launch_stage::open, static_cast<i64>(file::status::io), elf::error::none};
            return diagnostic.code;
        }
        file_client_ready = true;
    }
    u32 handle = 0, size = 0, version = 0;
    const i64 opened = file_client.open(path, file::read_only | file::open_pin, handle, size, version);
    (void)version;
    if (opened < 0) {
        diagnostic = {execution::launch_stage::open, opened, elf::error::none};
        return opened;
    }
    opened_file source{&file_client, handle, size};
    if (expected != nullptr && size != expected->size) {
        (void)file_client.close(handle);
        return process_error_denied;
    }
    verified_image_snapshot snapshot;
    if (expected != nullptr) {
        const i64 prepared = snapshot.prepare(size);
        if (prepared != 0) {
            (void)file_client.close(handle);
            diagnostic = {execution::launch_stage::file_setup, prepared, elf::error::none};
            return prepared;
        }
    }
    u8* const captured = snapshot.data();
    if (receipt != nullptr) {
        sha256 digest;
        // Hash a continuous byte stream. A page exceeds the Files reply
        // payload and would require a second exchange for every short tail.
        constexpr u32 chunk = file::response_data_size;
        static_assert(chunk > 0 && chunk <= sizeof(page_buffer));
        bool bulk = captured && size >= file::pin_snapshot_bytes;
        file::pin_snapshot_source provider;
        for (u32 offset = 0; offset < size;) {
            const u32 remaining = size - offset;
            if (bulk) {
                const u32 bytes = remaining > file::pin_snapshot_bytes ? file::pin_snapshot_bytes : remaining;
                const auto received = file_client.read_pin_snapshot(handle, captured + offset, bytes, offset, provider);
                if (received == bytes) {
                    digest.update(captured + offset, bytes);
                    offset += bytes;
                    continue;
                }
                if (received != static_cast<i64>(file::status::not_supported)) {
                    (void)file_client.close(handle);
                    diagnostic = {execution::launch_stage::inspect, process_error_invalid, elf::error::io};
                    return process_error_invalid;
                }
                bulk = false;
            }
            const u32 amount = remaining > chunk ? chunk : remaining;
            u8* destination = captured == nullptr ? page_buffer : captured + offset;
            if (!file_read(&source, offset, destination, amount)) {
                (void)file_client.close(handle);
                diagnostic = {execution::launch_stage::inspect, process_error_invalid, elf::error::none};
                return process_error_invalid;
            }
            digest.update(destination, amount);
            offset += amount;
        }
        digest.finish(receipt->digest);
        receipt->size = size;
        if (expected != nullptr && __builtin_memcmp(receipt->digest, expected->digest, sizeof(receipt->digest)) != 0) {
            (void)file_client.close(handle);
            return process_error_denied;
        }
    }
    // A verified snapshot and the original pin name the same bytes. Map
    // them directly, still holding the pin through completion of all copies.
    loader::memory_image captured_source{captured, size};
    const i64 child = captured == nullptr
        ? spawn_reader(path, size, file_read, &source, argc, argv, true, handle, &options, &diagnostic)
        : spawn_reader(path, size, loader::memory_read, &captured_source, argc, argv, true, handle,
                       &options, &diagnostic, &snapshot);
    if (child < 0 && receipt != nullptr) {
        for (u32 i = 0; i < sizeof(receipt->digest); ++i) receipt->digest[i] = 0;
        receipt->size = 0;
    }
    return child;
}

i64 spawn_pinned_impl(const char* name, u64 size, elf::read_exact_fn read, void* context,
    u32 argc, const char* const* argv, const spawn_options& options,
    execution::launch_diagnostic& diagnostic, u64 deadline,
    i64 (*prepare)(u64, void*), void* prepare_context) {
    if (!deadline || !file_client.set_deadline(deadline)) return process_error_invalid;
    const i64 result = spawn_reader(name, size, read, context, argc, argv, false, 0,
                                   &options, &diagnostic, nullptr, prepare, prepare_context, false);
    (void)file_client.set_deadline(0);
    return result;
}

i64 spawn_file(const char* path, u32 argc, const char* const* argv) {
    return spawn_file_impl(path, argc, argv, nullptr);
}
i64 spawn_file_options(const char* path, u32 argc, const char* const* argv, const spawn_options& options) {
    return spawn_file_impl(path, argc, argv, &options);
}

i64 spawn(u32 image, u32 argc, const char* const* argv) {
    if (argc == 0 || argc > process_max_args || argv == nullptr) { return process_error_invalid; }
    image_info image_metadata{};
    i64 result = syscall(sys_image_info, image, reinterpret_cast<u64>(&image_metadata));
    if (result < 0) { return result; }
    loader::boot_image source{image, image_metadata.size};
    return spawn_reader(image_metadata.name, image_metadata.size, loader::boot_read, &source,
                        argc, argv, false, 0);
}

i64 spawn_image_options(u32 image, u32 argc, const char* const* argv,
                        const spawn_options& options) {
    if (argc == 0 || argc > process_max_args || argv == nullptr) { return process_error_invalid; }
    image_info image_metadata{};
    i64 result = syscall(sys_image_info, image, reinterpret_cast<u64>(&image_metadata));
    if (result < 0) { return result; }
    loader::boot_image source{image, image_metadata.size};
    return spawn_reader(image_metadata.name, image_metadata.size, loader::boot_read, &source,
                        argc, argv, false, 0, &options);
}
}

namespace xos::execution {
i64 spawn_pinned_image(const char* name, u64 size, elf::read_exact_fn read, void* context,
    u32 argc, const char* const* argv, const sdk::spawn_options& options,
    launch_diagnostic& diagnostic, u64 deadline, i64 (*prepare)(u64, void*), void* prepare_context) {
    return sdk::spawn_pinned_impl(name, size, read, context, argc, argv, options,
                                diagnostic, deadline, prepare, prepare_context);
}
i64 spawn_file_diagnosed(const char* path, u32 argc, const char* const* argv,
                         const sdk::spawn_options& options,
                         launch_diagnostic& diagnostic) {
    return sdk::spawn_file_diagnosed_impl(path, argc, argv, options, diagnostic, nullptr);
}
i64 spawn_file_diagnosed_receipt(const char* path, u32 argc, const char* const* argv,
                                 const sdk::spawn_options& options,
                                 launch_diagnostic& diagnostic, image_receipt& receipt) {
    return sdk::spawn_file_diagnosed_impl(path, argc, argv, options, diagnostic, &receipt);
}

i64 spawn_verified_file(const char* path, u32 argc, const char* const* argv,
                        const sdk::spawn_options& options, const image_receipt& expected) {
    launch_diagnostic diagnostic{};
    image_receipt observed{};
    return sdk::spawn_file_diagnosed_impl(path, argc, argv, options, diagnostic, &observed, &expected);
}
}
