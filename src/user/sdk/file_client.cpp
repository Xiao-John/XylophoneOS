// SPDX-License-Identifier: MIT AND Apache-2.0
// Historical MIT base and pre-migration Apache-2.0 grants are retained.
#include <xos/file_client.hpp>
#include <xos/ipc_v1.hpp>
#include <xos/sdk.hpp>
#include <xos/text.hpp>
#include <xos/thread_abi.hpp>
#include <xos/read_chunks.hpp>
#include <xos/device_abi.hpp>

extern "C" void xos_file_session_lock() __attribute__((weak));
extern "C" void xos_file_session_unlock() __attribute__((weak));
extern "C" xos::i64 xos_file_session_lock_until(xos::u64) __attribute__((weak));
extern "C" xos::u32 xos_file_request_id() __attribute__((weak));
extern "C" xos::i64 xos_file_session_exchange(const xos::file::request*,
                                              xos::file::response*) __attribute__((weak));
extern "C" xos::i64 xos_file_session_exchange_until(const xos::file::request*,
    xos::file::response*, xos::u64) __attribute__((weak));
namespace xos::file {
namespace {
struct session_guard {
    i64 result = 0;
    bool acquired = false;
    explicit session_guard(u64 deadline) {
        if (!xos_file_session_lock) return;
        if (deadline) {
            result = xos_file_session_lock_until ? xos_file_session_lock_until(deadline)
                : static_cast<i64>(status::not_supported);
            acquired = result == 0;
        } else {
            xos_file_session_lock();
            acquired = true;
        }
    }
    ~session_guard() { if (acquired && xos_file_session_unlock) xos_file_session_unlock(); }
};
u32 fallback_request_id;
u64 fallback_owner_pid;
bool fallback_poisoned;
i64 status_value(status code) { return static_cast<i64>(code); }

// The whole request is sent. Clear the header, name and unused tail, leaving
// the validated payload range for the copy. Full chunks use a fixed-size copy.
void prepare_write(request& packet, const void* data, u32 length) {
    static_assert(__builtin_offsetof(request, data) + sizeof(packet.data) == sizeof(request));
    __builtin_memset(&packet, 0, __builtin_offsetof(request, data));
    packet.length = length;
    if (length == sizeof(packet.data)) {
        __builtin_memcpy(packet.data, data, sizeof(packet.data));
    } else {
        if (length) __builtin_memcpy(packet.data, data, length);
        __builtin_memset(packet.data + length, 0, sizeof(packet.data) - length);
    }
}
}

bool client::init() {
    session_guard guard(deadline_);
    if (guard.result) return false;
    send_handle_ = 0;
    recv_handle_ = 0;
    request_id_ = 0;
    owner_pid_ = 0;
    if (sdk::ipc_handles(send_handle_, recv_handle_) != 0 ||
        send_handle_ == 0 || recv_handle_ == 0) { return false; }
    owner_pid_ = sdk::pid();
    return true;
}

i64 client::call(op operation) {
    // A libc with its own FD/session owner supplies one complete exchange,
    // sharing sequence, deadline and failure state with its ordinary I/O.
    if (xos_file_session_exchange) {
        request_.operation = static_cast<u16>(operation);
        if (deadline_) return xos_file_session_exchange_until
            ? xos_file_session_exchange_until(&request_, &response_, deadline_)
            : status_value(status::not_supported);
        return xos_file_session_exchange(&request_, &response_);
    }
    const u64 caller = sdk::pid();
    if (fallback_owner_pid != caller) {
        fallback_owner_pid = caller;
        fallback_poisoned = false;
    }
    if (fallback_poisoned) return status_value(status::io);
    if (owner_pid_ != caller) {
        // A fork copies arbitrary client objects, including loader and
        // application instances. Rebind endpoints without clearing the
        // request that this operation has already prepared.
        u32 send = 0, receive = 0;
        if (sdk::ipc_handles(send, receive) != 0 || send == 0 || receive == 0) {
            return status_value(status::io);
        }
        send_handle_ = send;
        recv_handle_ = receive;
        request_id_ = 0;
        owner_pid_ = caller;
    }
    u64 deadline = 0;
    if (deadline_) {
        const i64 now = sdk::syscall(46);
        if (now < 0 || static_cast<u64>(now) > 0x7fffffffffffffffULL - 5000000000ULL)
            return status_value(status::io);
        if (static_cast<u64>(now) >= deadline_) return transport_timeout;
        deadline = static_cast<u64>(now) + 5000000000ULL;
        if (deadline_ < deadline) deadline = deadline_;
    }
    request_.magic = request_magic;
    request_.version = abi_version;
    request_.operation = static_cast<u16>(operation);
    request_.request_id = xos_file_request_id ? xos_file_request_id()
        : fallback_request_id == 0xffffffffu ? 0 : ++fallback_request_id;
    if (request_.request_id == 0) { return status_value(status::io); }
    if (sdk::ipc_send(send_handle_, &request_, sizeof(request_)) < 0) {
        if (deadline) fallback_poisoned = true;
        return status_value(status::io);
    }
    for (;;) {
        const i64 received = sdk::ipc_recv(recv_handle_, &response_, sizeof(response_));
        i64 now = 0;
        if (deadline) {
            now = sdk::syscall(46);
            if (now < 0 || static_cast<u64>(now) >= deadline) {
                fallback_poisoned = true;
                return now < 0 ? status_value(status::io) : transport_timeout;
            }
        }
        if (received == static_cast<i64>(sizeof(response_)) &&
            response_.magic == response_magic && response_.version == abi_version &&
            response_.request_id == request_.request_id) {
            if (response_.length > sizeof(response_.data)) {
                fallback_poisoned = true;
                return status_value(status::io);
            }
            if (response_.name_length >= sizeof(response_.name)
                || response_.status_code > 0 || response_.status_code < -16) {
                fallback_poisoned = true;
                return status_value(status::io);
            }
            if (operation == op::rename_noreplace && response_.status_code == 0 &&
                (response_.handle || response_.flags || response_.reserved || response_.value ||
                 response_.length || response_.name_length)) {
                fallback_poisoned = true;
                return status_value(status::io);
            }
            if (operation == op::retain_pin && response_.status_code == 0 &&
                (!response_.handle || response_.handle == request_.handle || response_.flags ||
                 response_.reserved < 2 || response_.reserved > 65533 ||
                 response_.value > fat32_max_file_bytes || response_.length || response_.name_length)) {
                fallback_poisoned = true;
                return status_value(status::io);
            }
            return response_.status_code;
        }
        if (deadline) {
            if (received != -3) {
                fallback_poisoned = true;
                return status_value(status::io);
            }
            const i64 waiting = sdk::syscall(sys_ipc_wait, recv_handle_, 4, deadline);
            if (waiting == 0) continue;
            if (waiting == -2) {
                // Older kernels lack authenticated file_reply_until. Sleep
                // to a real deadline; never turn a loop count into time.
                u64 next = static_cast<u64>(now) + 1000000ULL;
                if (next > deadline) next = deadline;
                if (sdk::syscall(47, next) == 0) continue;
            }
            fallback_poisoned = true;
            return waiting == -13 ? transport_timeout : status_value(status::io);
        }
        if (received != process_error_would_block) {
            fallback_poisoned = true;
            return status_value(status::io);
        }
        // An unbounded call must retain this request until its matching reply.
        // Readiness registration is atomic with the authenticated queue check;
        // a scheduling count cannot establish whether Files committed a write.
        const i64 waiting = sdk::syscall(sys_ipc_wait, recv_handle_,
            static_cast<u64>(ipc_wait_mode::file_reply_until), thread_deadline_infinite);
        if (waiting == 0) continue;
        if (waiting == process_error_invalid) {
            // Older kernels lack file_reply_until. Keep the same outstanding
            // request and yield, without inventing a finite polling deadline.
            sdk::yield();
            continue;
        }
        fallback_poisoned = true;
        return status_value(status::io);
    }
}

i64 client::set_path(const char* path, char* target, u32& length) {
    if (path == nullptr) { return status_value(status::invalid); }
    length = 0;
    while (length < max_name && path[length] != '\0') {
        const u8 c = static_cast<u8>(path[length]);
        if (c == 0x7f || c < 0x20) { return status_value(status::invalid); }
        target[length] = path[length];
        ++length;
    }
    if (length == 0 || length >= max_name || path[length] != '\0') {
        return status_value(status::invalid);
    }
    if (!xos::text::valid(path, length)) { return status_value(status::invalid); }
    target[length] = '\0';
    return 0;
}

i64 client::ping() {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    return call(op::ping);
}

i64 client::application_exchange(const application_file::request& input, application_file::response& output) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    if (input.version != application_file::version || input.size != sizeof(input))
        return status_value(status::invalid);
    request_ = {};
    request_.length = sizeof(input);
    __builtin_memcpy(request_.data, &input, sizeof(input));
    const i64 result = call(op::application_volume);
    if (result) return result;
    if (response_.length != sizeof(output) || response_.handle || response_.flags || response_.reserved ||
        response_.value || response_.name_length) return status_value(status::io);
    for (const char byte : response_.name) if (byte) return status_value(status::io);
    for (u32 i = sizeof(output); i < sizeof(response_.data); ++i)
        if (response_.data[i]) return status_value(status::io);
    application_file::response sample{};
    __builtin_memcpy(&sample, response_.data, sizeof(sample));
    if (sample.version != application_file::version || sample.size != sizeof(sample) || sample.reserved ||
        sample.result_code > static_cast<u32>(application_file::result::unsupported) ||
        sample.length > application_file::data_bytes) return status_value(status::io);
    const auto zero = [](const void* data, u32 length) {
        const auto* bytes = static_cast<const u8*>(data);
        for (u32 i = 0; i < length; ++i) if (bytes[i]) return false;
        return true;
    };
    if (sample.result_code != static_cast<u32>(application_file::result::ok)) {
        if (sample.handle || sample.position || sample.length ||
            !zero(&sample.identity, sizeof(sample.identity)) || !zero(&sample.info, sizeof(sample.info)) ||
            !zero(sample.data, sizeof(sample.data))) return status_value(status::io);
    } else {
        using action = application_file::action;
        const auto operation = static_cast<action>(input.operation);
        const auto valid_info = [&](const application_file::file_info& info, bool unlinked) {
            if (!info.object_id || !info.content_generation || info.mode > 0777 ||
                (info.flags & ~application_file::info_unlinked) ||
                (!unlinked && info.flags)) return false;
            u32 length = 0;
            while (length < application_file::name_bytes && info.name[length]) ++length;
            return length < application_file::name_bytes &&
                ((length == 0) == ((info.flags & application_file::info_unlinked) != 0)) &&
                zero(info.name + length, application_file::name_bytes - length);
        };
        if (!sample.identity.mount_generation || zero(sample.identity.uuid, sizeof(sample.identity.uuid)))
            return status_value(status::io);
        const bool metadata = operation == action::create || operation == action::stat ||
            operation == action::fstat || operation == action::open;
        if (metadata ? !valid_info(sample.info, operation == action::fstat) : !zero(&sample.info, sizeof(sample.info)))
            return status_value(status::io);
        if (operation == action::open ? !sample.handle : sample.handle != 0) return status_value(status::io);
        if (operation == action::read) {
            if (sample.length > input.length || input.offset > ~u64{0} - sample.length ||
                sample.position != input.offset + sample.length) return status_value(status::io);
        } else if (operation == action::write) {
            if (sample.length != input.length || sample.position < sample.length) return status_value(status::io);
        } else if (operation == action::list) {
            if (sample.length % sizeof(application_file::file_info)) return status_value(status::io);
            for (u32 i = 0; i < sample.length; i += sizeof(application_file::file_info)) {
                application_file::file_info item{};
                __builtin_memcpy(&item, sample.data + i, sizeof(item));
                if (!valid_info(item, false)) return status_value(status::io);
            }
        } else if (sample.length) return status_value(status::io);
        if (operation == action::state ? !sample.position :
            operation != action::read && operation != action::write && sample.position != 0)
            return status_value(status::io);
        const u32 used = operation == action::read || operation == action::list ? sample.length : 0;
        if (!zero(sample.data + used, sizeof(sample.data) - used)) return status_value(status::io);
    }
    output = sample;
    return 0;
}

i64 client::query_resources(resource_snapshot& output) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    const i64 result = call(op::resource_snapshot);
    if (result != 0) return result;
    if (response_.length != sizeof(resource_snapshot) || response_.handle || response_.flags ||
        response_.reserved || response_.value || response_.name_length) return status_value(status::io);
    for (const char byte : response_.name)
        if (byte != 0) return status_value(status::io);
    for (u32 i = sizeof(resource_snapshot); i < sizeof(response_.data); ++i)
        if (response_.data[i] != 0) return status_value(status::io);

    resource_snapshot sample{};
    __builtin_memcpy(&sample, response_.data, sizeof(sample));
    const auto valid = [](resource_snapshot::occupancy pool) {
        return pool.capacity != 0 && pool.used <= pool.capacity;
    };
    constexpr u32 known_flags = resource_volume_valid | resource_volume_mounted | resource_recovery_failed;
    if (sample.version != resource_snapshot_version || sample.size != sizeof(sample) ||
        sample.reserved || (sample.flags & ~known_flags) ||
        !valid(sample.sessions) || !valid(sample.handles) || !valid(sample.descriptions) ||
        !valid(sample.objects) || sample.closing_descriptions > sample.descriptions.used ||
        sample.pinned_objects > sample.objects.used) return status_value(status::io);

    if (sample.flags & resource_volume_valid) {
        if (!(sample.flags & resource_volume_mounted) || (sample.flags & resource_recovery_failed) ||
            sample.volume_total_bytes == 0 || sample.volume_free_bytes > sample.volume_total_bytes)
            return status_value(status::io);
    } else if (sample.volume_total_bytes || sample.volume_free_bytes) {
        return status_value(status::io);
    }
    output = sample;
    return 0;
}

i64 client::recover_storage() {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = {};
    request_.flags = storage_recovery_invalidate_handles;
    const i64 result = call(op::storage_recover);
    if (result) return result;
    if (response_.handle || response_.flags || response_.reserved || response_.value ||
        response_.length || response_.name_length) return static_cast<i64>(status::io);
    for (const char byte : response_.name) if (byte) return static_cast<i64>(status::io);
    for (const u8 byte : response_.data) if (byte) return static_cast<i64>(status::io);
    return 0;
}

i64 client::query_storage(storage_snapshot& output) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    const i64 result = call(op::storage_snapshot);
    if (result != 0) return result;
    if (response_.length != sizeof(storage_snapshot) || response_.handle || response_.flags ||
        response_.reserved || response_.value || response_.name_length) return status_value(status::io);
    for (const char byte : response_.name)
        if (byte) return status_value(status::io);
    for (u32 index = sizeof(storage_snapshot); index < sizeof(response_.data); ++index)
        if (response_.data[index]) return status_value(status::io);
    storage_snapshot sample{};
    __builtin_memcpy(&sample, response_.data, sizeof(sample));
    constexpr u32 known_flags = storage_counters_known | storage_geometry_known | storage_ready |
        storage_failed | storage_read_only | storage_counters_saturated | storage_result_known |
        storage_close_result_known | storage_last_reset_confirmed;
    if (sample.version != storage_snapshot_version || sample.size != sizeof(sample) || sample.reserved ||
        (sample.flags & ~known_flags)) return status_value(status::io);
    if (sample.backend == storage_backend_ata) {
        // ATA has no provider counters yet. Zero payload means unobserved,
        // never a fabricated idle/healthy ATA device.
        const auto* bytes = reinterpret_cast<const u8*>(&sample);
        for (u32 index = __builtin_offsetof(storage_snapshot, flags); index < sizeof(sample); ++index)
            if (bytes[index]) return status_value(status::io);
    } else if (sample.backend == storage_backend_virtio || sample.backend == storage_backend_nvme) {
        if (!(sample.flags & storage_counters_known) || sample.queue_capacity != 8 || sample.in_flight > 1 ||
            sample.available_index > 65535 || sample.used_index > 65535 ||
            sample.completed > sample.submitted || sample.failures > sample.submitted ||
            sample.flush_submitted > sample.submitted || sample.flush_completed > sample.flush_submitted ||
            sample.reset_completed > sample.reset_attempts ||
            ((sample.flags & storage_ready) &&
             (!(sample.flags & storage_geometry_known) || (sample.flags & storage_failed))) ||
            (sample.in_flight && !(sample.flags & storage_ready))) return status_value(status::io);
        if (sample.flags & storage_geometry_known) {
            if (!sample.sectors || (sample.logical_block_bytes != 512 && sample.logical_block_bytes != 4096) ||
                sample.sectors % (sample.logical_block_bytes / 512)) return status_value(status::io);
        } else if (sample.sectors || sample.logical_block_bytes) return status_value(status::io);
        if ((sample.flags & storage_last_reset_confirmed) && !sample.reset_completed) return status_value(status::io);
        const auto valid_result = [](i64 value, bool known) {
            return known ? value <= device_ok && value >= device_unknown : value == 0;
        };
        if (!valid_result(sample.last_result, (sample.flags & storage_result_known) != 0) ||
            !valid_result(sample.last_close_result, (sample.flags & storage_close_result_known) != 0))
            return status_value(status::io);
    } else return status_value(status::io);
    output = sample;
    return 0;
}

i64 client::list(const char* path, entry* entries, u32 capacity, u32& count, u32& cursor) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    count = 0;
    if (entries == nullptr || capacity == 0) {
        return status_value(status::invalid);
    }
    request_ = request{};
    u32 path_length = 0;
    const i64 path_result = set_path(path, request_.name, path_length);
    if (path_result != 0) { return path_result; }
    request_.name_length = path_length;
    request_.offset = cursor;
    request_.flags = list_directories;
    request_.length = capacity;
    const i64 result = call(op::list);
    if (result != 0) { return result; }

    return decode_list(entries, capacity, count, cursor);
}

i64 client::list(u32 directory_handle, entry* entries, u32 capacity, u32& count, u32& cursor) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    count = 0;
    if (entries == nullptr || capacity == 0 || directory_handle == 0) { return status_value(status::invalid); }
    request_ = request{};
    request_.handle = directory_handle;
    request_.offset = cursor;
    request_.flags = list_directories;
    request_.length = capacity;
    const i64 result = call(op::list);
    return result == 0 ? decode_list(entries, capacity, count, cursor) : result;
}

i64 client::decode_list(entry* entries, u32 capacity, u32& count, u32& cursor) {
    u32 position = 0;
    while (position < response_.length) {
        if (response_.length - position < list_record_header_size || count >= capacity) {
            return status_value(status::io);
        }
        const u16 name_length = static_cast<u16>(
            static_cast<u16>(response_.data[position]) |
            static_cast<u16>(static_cast<u16>(response_.data[position + 1]) << 8));
        const u8 attributes = response_.data[position + 2];
        const u32 size = static_cast<u32>(response_.data[position + 3]) |
            (static_cast<u32>(response_.data[position + 4]) << 8) |
            (static_cast<u32>(response_.data[position + 5]) << 16) |
            (static_cast<u32>(response_.data[position + 6]) << 24);
        position += list_record_header_size;
        if (name_length == 0 || name_length >= max_name ||
            name_length > response_.length - position) { return status_value(status::io); }
        entry& item = entries[count];
        for (u32 i = 0; i < name_length; ++i) {
            const u8 c = response_.data[position + i];
            if (c < 0x20 || c == 0x7f) { return status_value(status::io); }
            item.name[i] = static_cast<char>(c);
        }
        item.name[name_length] = '\0';
        if (!xos::text::valid(item.name, name_length)) { return status_value(status::io); }
        item.size = size;
        item.version = 0;
        item.directory = (attributes & entry_is_directory) != 0;
        ++count;
        position += name_length;
    }
    if (response_.value > 0xffffffffu) { return status_value(status::io); }
    cursor = static_cast<u32>(response_.value);
    return 0;
}

i64 client::set_cwd(const char* path, u64 target_pid, bool initialize_only) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    if (path != nullptr) {
        u32 length = 0;
        const i64 result = set_path(path, request_.name, length);
        if (result != 0) { return result; }
        request_.name_length = length;
    }
    request_.offset = target_pid;
    request_.flags = initialize_only ? 1u : 0u;
    return call(op::cwd_set);
}

i64 client::set_cwd_handle(u32 directory_handle) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    if (directory_handle == 0) { return status_value(status::bad_handle); }
    request_ = request{};
    request_.handle = directory_handle;
    return call(op::cwd_set);
}

i64 client::copy_response_path(char* path, u32 capacity) {
    const u32 length = response_.name_length;
    if (length == 0 || length >= max_name || response_.name[length] != '\0' ||
        response_.name[0] != '/' || !xos::text::valid(response_.name, length)) {
        return status_value(status::io);
    }
    if (path == nullptr || capacity <= length) { return status_value(status::name_too_long); }
    for (u32 i = 0; i <= length; ++i) { path[i] = response_.name[i]; }
    return 0;
}

i64 client::get_cwd(char* path, u32 capacity) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    const i64 result = call(op::cwd_get);
    return result == 0 ? copy_response_path(path, capacity) : result;
}

i64 client::resolve_path(const char* path, char* absolute, u32 capacity) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    u32 length = 0;
    const i64 prepared = set_path(path, request_.name, length);
    if (prepared != 0) { return prepared; }
    request_.name_length = length;
    const i64 result = call(op::resolve_path);
    return result == 0 ? copy_response_path(absolute, capacity) : result;
}

i64 client::list(entry* entries, u32 capacity, u32& count) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    count = 0;
    if (entries == nullptr || capacity == 0) { return status_value(status::invalid); }
    u32 cursor = 0;
    do {
        u32 page_count = 0;
        const i64 result = list("/", entries + count, capacity - count, page_count, cursor);
        if (result != 0) { return result; }
        count += page_count;
        if (count == capacity && cursor != 0) { return status_value(status::full); }
    } while (cursor != 0);
    return 0;
}

i64 client::stat(const char* path, u32& size, u32& version) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    u32 attributes = 0;
    const i64 result = stat_info(path, size, attributes);
    version = 0;
    if (result != 0) { return result; }
    version = attributes;
    return 0;
}

i64 client::stat_info(const char* path, u32& size, u32& attributes) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    u32 identity = 0;
    return stat_info(path, size, attributes, identity);
}

i64 client::stat_info(const char* path, u32& size, u32& attributes, u32& identity) {
    u64 mtime = 0;
    return stat_info(path, size, attributes, identity, mtime);
}

i64 client::stat_info(const char* path, u32& size, u32& attributes, u32& identity,
                      u64& mtime) {
    u32 mode = 0;
    return stat_info(path, size, attributes, identity, mtime, mode);
}

i64 client::decode_metadata(u64& mtime, u32& mode) {
    mode = 0;
    mtime = 0;
    if (response_.length == 0) {
        metadata_format_ = 1;
        return 0;
    }
    if (response_.length != 24) { metadata_format_ = 0; return status_value(status::io); }
    const u8* r = response_.data;
    if (r[0] != 'F' || r[1] != 'M' || r[2] != 'E' || r[3] != 'T' ||
        r[4] != 1 || r[5] != 0 || r[6] != 24 || r[7] != 0) {
        return status_value(status::io);
    }
    u64 seconds = 0;
    for (u32 i = 0; i < 8; ++i) { seconds |= static_cast<u64>(r[8 + i]) << (8 * i); }
    u32 nanoseconds = 0;
    for (u32 i = 0; i < 4; ++i) { nanoseconds |= static_cast<u32>(r[16 + i]) << (8 * i); }
    u32 record_mode = 0;
    for (u32 i = 0; i < 4; ++i) { record_mode |= static_cast<u32>(r[20 + i]) << (8 * i); }
    if (nanoseconds >= 1000000000u) { return status_value(status::io); }
    const u32 type = record_mode & 0170000u;
    if (type != 0100000u && type != 0040000u) { return status_value(status::io); }
    metadata_format_ = 2;
    mtime = seconds;
    mode = record_mode;
    return 0;
}

i64 client::stat_info(const char* path, u32& size, u32& attributes, u32& identity,
                      u64& mtime, u32& mode) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    u32 path_length = 0;
    const i64 path_result = set_path(path, request_.name, path_length);
    if (path_result != 0) { return path_result; }
    request_.name_length = path_length;
    const i64 result = call(op::stat);
    if (result != 0) { return result; }
    size = static_cast<u32>(response_.value);
    attributes = response_.flags;
    identity = response_.reserved;
    return decode_metadata(mtime, mode);
}

i64 client::anonymous(u32& handle) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    const i64 result = call(op::anonymous);
    if (result != 0) { return result; }
    if (response_.handle == 0) { return status_value(status::io); }
    handle = response_.handle;
    return 0;
}

i64 client::seal_anonymous(u32 handle) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    request_.handle = handle;
    return call(op::anonymous_seal);
}

i64 client::open(const char* path, u32 flags, u32& handle, u32& size, u32& version) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    u32 path_length = 0;
    const i64 path_result = set_path(path, request_.name, path_length);
    if (path_result != 0) { return path_result; }
    request_.flags = flags;
    request_.name_length = path_length;
    const i64 result = call(op::open);
    if (result != 0) { return result; }
    handle = response_.handle;
    size = static_cast<u32>(response_.value);
    version = response_.flags;
    return 0;
}

i64 client::retain_pin(u32 source_handle, u32& handle, u32& size, u32& inode) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    request_.handle = source_handle;
    const i64 result = call(op::retain_pin);
    if (result != 0) return result;
    handle = response_.handle;
    size = static_cast<u32>(response_.value);
    inode = response_.reserved;
    return 0;
}

retained_page_source::~retained_page_source() {
    if (handle_) (void)close();
}

bool retained_page_source::owns_session() const {
    if (!owner_pid_ || sdk::pid() != owner_pid_) return false;
    u32 send = 0, receive = 0;
    return sdk::ipc_handles(send, receive) == 0 && send == send_handle_ && receive == receive_handle_;
}

i64 retained_page_source::retain(u32 source_handle) {
    session_guard guard(client_.deadline_);
    if (guard.result) return guard.result;
    if (handle_ || retired_ || !source_handle) {
        return status_value(status::bad_handle);
    }
    const u64 owner = sdk::pid();
    u32 send = 0, receive = 0;
    if (!owner || sdk::ipc_handles(send, receive) != 0 || !send || !receive) {
        return status_value(status::bad_handle);
    }
    u32 handle = 0, size = 0, inode = 0;
    const i64 result = client_.retain_pin(source_handle, handle, size, inode);
    if (result != 0) {
        // A failed exchange can hide a newly created lease without a token.
        if (result == transport_timeout || result == status_value(status::io)) {
            retired_ = true;
        }
        return result;
    }
    owner_pid_ = owner;
    send_handle_ = send;
    receive_handle_ = receive;
    handle_ = handle;
    __atomic_store_n(&size_, size, __ATOMIC_RELAXED);
    __atomic_store_n(&inode_, inode, __ATOMIC_RELAXED);
    return 0;
}

i64 retained_page_source::read_page(u64 offset, void* output) {
    session_guard guard(client_.deadline_);
    if (guard.result) return guard.result;
    if (retired_ || !handle_ || !owns_session()) {
        return status_value(status::bad_handle);
    }
    const u32 file_size = size();
    if (!output && offset < file_size) return status_value(status::invalid);
    const i64 valid = loader::read_aligned_page(file_size, offset, scratch_, response_data_size,
        [&](u64 at, u8* destination, u32 count) {
            return client_.read_at(handle_, destination, count, at);
        }, status_value(status::invalid), status_value(status::io));
    if (valid > 0) __builtin_memcpy(output, scratch_, sizeof(scratch_));
    return valid;
}

i64 retained_page_source::close() {
    session_guard guard(client_.deadline_);
    if (guard.result) return guard.result;
    retired_ = true;
    if (!handle_) return 0;
    if (!owns_session()) return status_value(status::bad_handle);
    const i64 result = client_.close(handle_);
    if (result == 0) handle_ = 0;
    return result;
}

i64 client::fstat(u32 handle, u32& size, u32& attributes) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    u32 identity = 0;
    return fstat(handle, size, attributes, identity);
}

i64 client::fstat(u32 handle, u32& size, u32& attributes, u32& identity) {
    u64 mtime = 0;
    return fstat(handle, size, attributes, identity, mtime);
}

i64 client::fstat(u32 handle, u32& size, u32& attributes, u32& identity, u64& mtime) {
    u32 mode = 0;
    return fstat(handle, size, attributes, identity, mtime, mode);
}

i64 client::fstat(u32 handle, u32& size, u32& attributes, u32& identity,
                  u64& mtime, u32& mode) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    request_.handle = handle;
    const i64 result = call(op::fstat);
    if (result != 0) { return result; }
    size = static_cast<u32>(response_.value);
    attributes = response_.flags;
    identity = response_.reserved;
    return decode_metadata(mtime, mode);
}

i64 client::set_metadata(u32 handle, const char* path, u16 mask, u16 attr,
                         i64 atime_sec, i64 atime_nsec, i64 mtime_sec, i64 mtime_nsec) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    if ((handle == 0 && path == nullptr) || (handle != 0 && path != nullptr)) {
        return status_value(status::invalid);
    }
    request_ = request{};
    request_.handle = handle;
    request_.length = sizeof(metadata_request);
    if (path != nullptr) {
        u32 path_length = 0;
        const i64 path_result = set_path(path, request_.name, path_length);
        if (path_result != 0) { return path_result; }
        request_.name_length = path_length;
    }
    metadata_request metadata{};
    metadata.version = 1;
    metadata.mask = mask;
    metadata.attr = attr;
    metadata.atime_sec = atime_sec;
    metadata.atime_nsec = atime_nsec;
    metadata.mtime_sec = mtime_sec;
    metadata.mtime_nsec = mtime_nsec;
    for (u32 i = 0; i < sizeof(metadata); ++i) {
        request_.data[i] = reinterpret_cast<const u8*>(&metadata)[i];
    }
    return call(op::set_metadata);
}

i64 client::read(u32 handle, void* data, u32 length) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    if ((data == nullptr && length != 0) || length > sizeof(request_.data)) {
        return status_value(status::invalid);
    }
    request_ = request{};
    request_.handle = handle;
    request_.length = length;
    const i64 result = call(op::read);
    if (result != 0) { return result; }
    const u32 received = response_.length;
    if (received > length || received > sizeof(response_.data)) {
        return status_value(status::io);
    }
    auto* target = static_cast<u8*>(data);
    for (u32 i = 0; i < received; ++i) { target[i] = response_.data[i]; }
    return static_cast<i64>(received);
}

i64 client::write(u32 handle, const void* data, u32 length) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    if ((data == nullptr && length != 0) || length > sizeof(request_.data)) {
        return status_value(status::invalid);
    }
    prepare_write(request_, data, length);
    request_.handle = handle;
    const i64 result = call(op::write);
    if (result != 0) { return result; }
    if (response_.value > length) { return status_value(status::io); }
    return static_cast<i64>(response_.value);
}

i64 client::seek(u32 handle, u32 offset) {
    return seek(handle, static_cast<i64>(offset), seek_set);
}

i64 client::read_pin_snapshot(u32 handle, void* data, u32 length, u64 offset, pin_snapshot_source& source) {
    auto& provider = source.provider_;
    if (!data || !length || length > pin_snapshot_bytes || offset > fat32_max_file_bytes - length)
        return status_value(status::invalid);
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    const auto unavailable = status_value(status::not_supported);
    const auto error = status_value(status::io);
    const auto clean = [&] {
        return !response_.length && !response_.name_length && !response_.flags &&
               !response_.reserved && !response_.handle;
    };
    const auto identifier = [&](u32 bytes) -> u64 {
        pin_snapshot_reply record{};
        __builtin_memcpy(&record, response_.data, sizeof(record));
        return clean() && !response_.value && record.version == 1 && record.bytes == bytes
            ? record.identifier : 0;
    };
    if (!provider) {
        ipc_v1_feature_query features{};
        constexpr auto required = static_cast<u64>(ipc_v1_feature::bulk_grant) |
            static_cast<u64>(ipc_v1_feature::grant_release) |
            static_cast<u64>(ipc_v1_feature::delegation_consent);
        if (ipc_v1::query_features(features, false, true, true) ||
            (features.supported_features & required) != required) return unavailable;
        request_ = {};
        request_.handle = handle;
        const auto result = call(op::read_pin_snapshot);
        if (result == status_value(status::invalid) || result == unavailable)
            return clean() && !response_.value ? unavailable : error;
        if (result) return result;
        provider = identifier(0);
        if (!provider) return error;
    }
    ipc_v1::grant_receive_state consent;
    if (consent.authorize(provider, static_cast<u32>(ipc_v1_grant_right::read_mapping))) return unavailable;
    request_ = {};
    request_.handle = handle;
    request_.offset = offset;
    request_.length = length;
    const auto result = call(op::read_pin_snapshot);
    // Recover the kernel receipt even if transport failed after delivery.
    const auto finished = consent.finish();
    const auto grant = consent.received_handle();
    i64 outcome = error;
    if (!finished && !result && grant && identifier(length) == grant) {
        constexpr u64 window = 0x1f8000000000ull;
        u64 mapping = 0, actual = 0;
        const auto mapped = ipc_v1::grant_map(grant, window, ipc_v1_grant_access::read, mapping, actual);
        if (mapped) outcome = unavailable;
        else if (mapping && actual == length) {
            __builtin_memcpy(data, reinterpret_cast<const void*>(window), length);
            outcome = length;
        }
    } else if (!finished && !grant && result) {
        outcome = result == unavailable && (!clean() || response_.value) ? error : result;
    }
    return consent.discard() ? error : outcome;
}

i64 client::read_at(u32 handle, void* data, u32 length, u64 offset) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    if ((data == nullptr && length != 0) || length > sizeof(response_.data) ||
        offset > fat32_max_file_bytes) { return status_value(status::invalid); }
    request_ = request{};
    request_.handle = handle;
    request_.length = length;
    request_.offset = offset;
    const i64 result = call(op::read_at);
    if (result != 0) {
        // Legacy services return an empty error reply for an unknown operation.
        if ((result == status_value(status::invalid) || result == status_value(status::not_supported)) &&
            (response_.length != 0 || response_.value != 0 || response_.handle != 0 ||
             response_.flags != 0 || response_.reserved != 0 || response_.name_length != 0)) {
            return status_value(status::io);
        }
        return result;
    }
    if (response_.length > length || response_.value != response_.length ||
        response_.handle != 0 || response_.flags != 0 || response_.reserved != 0 ||
        response_.name_length != 0) { return status_value(status::io); }
    auto* target = static_cast<u8*>(data);
    for (u32 i = 0; i < response_.length; ++i) { target[i] = response_.data[i]; }
    return static_cast<i64>(response_.length);
}

i64 client::write_at(u32 handle, const void* data, u32 length, u64 offset) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    if ((data == nullptr && length != 0) || length > sizeof(request_.data) ||
        offset > fat32_max_file_bytes) { return status_value(status::invalid); }
    prepare_write(request_, data, length);
    request_.handle = handle;
    request_.offset = offset;
    const i64 result = call(op::write_at);
    if (result != 0) { return result; }
    if (response_.value > length || (length != 0 && response_.value == 0) ||
        response_.length != 0 || response_.handle != 0 || response_.flags != 0 ||
        response_.reserved != 0 || response_.name_length != 0) { return status_value(status::io); }
    return static_cast<i64>(response_.value);
}

i64 client::seek(u32 handle, i64 offset, u32 origin) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    request_.handle = handle;
    request_.offset = static_cast<u64>(offset);
    request_.flags = origin;
    const i64 result = call(op::seek);
    return result == 0 ? static_cast<i64>(response_.value) : result;
}

i64 client::truncate(u32 handle, u32 size) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    if (size > fat32_max_file_bytes) { return status_value(status::no_space); }
    request_ = request{};
    request_.handle = handle;
    request_.offset = size;
    return call(op::truncate);
}

i64 client::transfer(u32 handle, u64 target_pid, u32& target_handle) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    request_.handle = handle;
    request_.offset = target_pid;
    const i64 result = call(op::transfer);
    if (result == 0) { target_handle = response_.handle; }
    return result;
}

i64 client::clone_session(u64 child_pid) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    request_.offset = child_pid;
    return call(op::clone_session);
}

i64 client::close(u32 handle) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    request_.handle = handle;
    return call(op::close);
}

i64 client::begin_replace(const char* path, u32 length) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    if (length > fat32_max_file_bytes) { return status_value(status::no_space); }
    request_ = request{};
    u32 path_length = 0;
    const i64 path_result = set_path(path, request_.name, path_length);
    if (path_result != 0) { return path_result; }
    request_.length = length;
    request_.name_length = path_length;
    return call(op::replace_begin);
}

i64 client::chunk_replace(u32 offset, const void* data, u32 length) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    if ((data == nullptr && length != 0) || length > sizeof(request_.data) ||
        offset > fat32_max_file_bytes || length > fat32_max_file_bytes - offset) {
        return status_value(status::invalid);
    }
    prepare_write(request_, data, length);
    request_.offset = offset;
    return call(op::replace_chunk);
}

i64 client::commit_replace() {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    return call(op::replace_commit);
}

i64 client::abort_replace() {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    return call(op::replace_abort);
}

i64 client::replace(const char* path, const void* data, u32 length) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    if (data == nullptr && length != 0) { return status_value(status::invalid); }
    const i64 started = begin_replace(path, length);
    if (started != 0) { return started; }
    const auto* source = static_cast<const u8*>(data);
    u32 offset = 0;
    while (offset < length) {
        u32 chunk = length - offset;
        if (chunk > sizeof(request_.data)) { chunk = sizeof(request_.data); }
        const i64 result = chunk_replace(offset, source + offset, chunk);
        if (result != 0) { (void)abort_replace(); return result; }
        offset += chunk;
    }
    const i64 committed = commit_replace();
    if (committed != 0) { (void)abort_replace(); }
    return committed;
}

i64 client::read_all(const char* path, void* data, u32 capacity, u32& length) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    length = 0;
    u32 size = 0;
    u32 version = 0;
    i64 result = stat(path, size, version);
    if (result != 0) { return result; }
    if (size > capacity || (data == nullptr && size != 0)) {
        return status_value(status::no_space);
    }
    u32 handle = 0;
    u32 opened_size = 0;
    u32 opened_version = 0;
    result = open(path, read_only | open_pin, handle, opened_size, opened_version);
    if (result != 0) { return result; }
    if (opened_size != size || opened_version != version) {
        (void)close(handle);
        return status_value(status::busy);
    }
    auto* target = static_cast<u8*>(data);
    u32 position = 0;
    while (position < size) {
        const u32 wanted = size - position > sizeof(response_.data)
                               ? static_cast<u32>(sizeof(response_.data))
                               : size - position;
        const i64 got = read(handle, target + position, wanted);
        if (got <= 0 || static_cast<u64>(got) > wanted) {
            (void)close(handle);
            return status_value(status::io);
        }
        position += static_cast<u32>(got);
    }
    result = close(handle);
    if (result != 0) { return result; }
    length = position;
    return 0;
}

i64 client::remove(const char* path) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    u32 path_length = 0;
    const i64 path_result = set_path(path, request_.name, path_length);
    if (path_result != 0) { return path_result; }
    request_.name_length = path_length;
    return call(op::remove);
}

i64 client::remove_directory(const char* path) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    u32 path_length = 0;
    const i64 path_result = set_path(path, request_.name, path_length);
    if (path_result != 0) { return path_result; }
    request_.name_length = path_length;
    request_.flags = allow_directory;
    return call(op::remove);
}

i64 client::mkdir(const char* path) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    u32 path_length = 0;
    const i64 path_result = set_path(path, request_.name, path_length);
    if (path_result != 0) { return path_result; }
    request_.name_length = path_length;
    return call(op::mkdir);
}

i64 client::rename(const char* old_path, const char* new_path) {
    return rename_impl(op::rename, old_path, new_path);
}

i64 client::rename_noreplace(const char* old_path, const char* new_path) {
    return rename_impl(op::rename_noreplace, old_path, new_path);
}

i64 client::rename_impl(op operation, const char* old_path, const char* new_path) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    u32 old_length = 0;
    const i64 old_result = set_path(old_path, request_.name, old_length);
    if (old_result != 0) { return old_result; }
    request_.name_length = old_length;
    u32 new_length = 0;
    const i64 new_result = set_path(new_path, reinterpret_cast<char*>(request_.data), new_length);
    if (new_result != 0 || new_length + 1 > sizeof(request_.data)) {
        return status_value(status::invalid);
    }
    request_.length = new_length;
    request_.data[new_length] = 0;
    return call(operation);
}

i64 client::block_bench(u32 length) {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    if (length == 0 || length > max_block_bench_bytes) {
        return status_value(status::invalid);
    }
    request_ = request{};
    request_.length = length;
    const i64 result = call(op::block_bench);
    return result == 0 ? static_cast<i64>(response_.value) : result;
}

i64 client::sync() {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    return call(op::sync);
}
i64 client::maintenance_acquire() {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    return call(op::maintenance_acquire);
}
i64 client::maintenance_release() {
    session_guard guard(deadline_);
    if (guard.result) return guard.result;
    request_ = request{};
    return call(op::maintenance_release);
}
}
