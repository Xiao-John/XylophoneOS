// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "linux_identity.hpp"
#include "linux_memfd.hpp"
#include "linux_pipe.hpp"
#include "linux_socket.hpp"
#include <xos/abi_types.hpp>

namespace xos::mwh {

// A console handle is the original native stream number, independent of the
// descriptor currently used by the Linux program. Files handles are held once
// per open description. All its aliases use the same read_at cursor.
struct linux_description {
    u32 handle, size, identity, flags, references;
    u64 offset;
    bool console;
    bool event_counter = false, semaphore = false, event_queue = false;
    u32 pins = 0;
    u64 counter = 0;
    u32 epoll_cursor = 0;
    u32 socket_side = 0;
    linux_socket_pair* socket = nullptr;
    linux_memfd* memory = nullptr;
    linux_pipe* channel = nullptr;

    u32 file_size() const { return memory ? memory->size() : size; }
    bool is_pipe() const { return channel != nullptr; }
    bool pipe_writer() const { return channel && (flags & 1); }
    bool pipe_peer(const linux_description& other) const {
        return channel && channel == other.channel && pipe_writer() != other.pipe_writer();
    }
    u32 pipe_ready() const { return channel ? channel->ready(pipe_writer()) : 0; }
    u32 pipe_bytes() const { return channel ? channel->used_ : 0; }
    bool pipe_can_transfer(bool write, u64 length) const {
        return channel && (pipe_writer() != write || channel->amount(write, length) != -11);
    }
    template<class Copy>
    i64 pipe_transfer_parts(bool write, u64 length, Copy copy) {
        if (!channel || pipe_writer() != write) return -9;
        const auto count = channel->amount(write, length);
        if (count <= 0) return count;
        return channel->transfer(write, static_cast<u32>(count), copy);
    }
    i64 pipe_transfer(bool write, u64 address, u64 length, socket_copy copy) {
        if (!channel || pipe_writer() != write) return -9;
        const auto count = channel->amount(write, length);
        if (count <= 0) return count;
        if (!copy || !address || address > ~u64{0} - static_cast<u64>(count)) return -14;
        return channel->transfer(write, static_cast<u32>(count),
            [address, copy](u64 position, void* data, u64 bytes, bool to_user) {
                return copy(address + position, data, bytes, to_user);
            });
    }
    bool is_epoll() const { return event_queue; }
    bool is_socket() const { return socket != nullptr; }
    bool is_display() const { return socket && socket->display_; }
    linux_credentials socket_credentials() const { return socket ? socket->creator_ : linux_credentials{}; }
    i64 check_rights(const linux_rights& held) const;
    u32 socket_bytes() const { return socket ? socket->incoming_[socket_side].used : 0; }
    template<class Copy>
    i64 socket_transfer_parts(bool write, u64 length, Copy copy) {
        if (!socket) return -88;
        if (!socket->connected_) return -107;
        return socket->incoming_[socket_side ^ (write ? 1 : 0)].transfer_parts(length, 0, copy, !write);
    }
    bool is_seqpacket() const { return socket && socket->incoming_[socket_side].sequenced; }
    bool socket_has_packet() const { return socket && socket->incoming_[socket_side].packet_count != 0; }
    u32 socket_packet_size() const {
        if (!socket_has_packet()) return 0;
        const auto& rx = socket->incoming_[socket_side];
        return rx.packets[rx.first_packet].size;
    }
    bool socket_peer(const linux_description& other) const {
        return socket && socket == other.socket && socket_side != other.socket_side;
    }
    u32 socket_ready() const { return socket ? socket->ready(socket_side) : 0; }
    i64 socket_read(u64 address, u64 count, u32 flags_in, socket_copy copy) {
        if (socket && !socket->connected_) return -107;
        return socket ? socket->incoming_[socket_side].transfer(address, count, flags_in, copy, true) : -88;
    }
    i64 socket_write(u64 address, u64 count, u32 flags_in, socket_copy copy) {
        if (socket && !socket->connected_) return -107;
        return socket ? socket->incoming_[socket_side ^ 1].transfer(address, count, flags_in, copy, false) : -88;
    }
    i64 socket_writable(u64 count, bool attached) const {
        if (socket && !socket->connected_) return -107;
        if (attached && is_display()) return -95;
        return socket ? socket->incoming_[socket_side ^ 1].writable(count, attached) : -88;
    }
    bool socket_write_ready(u64 amount, bool attached = false) const {
        // Pending sends also need a completion when the peer has shut down.
        return socket && socket_writable(amount, attached) != -11;
    }
    i64 socket_write(u64 address, u64 count, u32 flags_in, socket_copy copy, linux_rights& held) {
        if (socket && !socket->connected_) return -107;
        if (!socket) return -88;
        const auto error = check_rights(held);
        if (error) return error;
        return socket->incoming_[socket_side ^ 1].transfer(address, count, flags_in, copy, false, &held);
    }
    i64 socket_peek(u64 count, const linux_rights*& attached) const {
        attached = nullptr;
        if (socket && !socket->connected_) return -107;
        return socket ? socket->incoming_[socket_side].preview(count, attached) : -88;
    }
    i64 socket_consume(u32 amount) {
        return socket ? socket->incoming_[socket_side].consume(amount) : -88;
    }
    i64 shutdown(u32 how) { return socket ? socket->shutdown(socket_side, how) : -88; }

    // The single broker serializes each check and update. UINT64_MAX is
    // reserved. A zero increment is valid even at the maximum user count.
    bool is_eventfd() const { return event_counter; }
    bool readable() const { return is_eventfd() && counter != 0; }
    bool writable(u64 amount = 1) const { return is_eventfd() && amount < ~u64{0} - counter; }

    i64 counter_read(u64& value) {
        if (!is_eventfd())
            return -22;
        if (!readable())
            return -11;
        value = semaphore ? 1 : counter;
        counter -= value;
        return 8;
    }
    i64 counter_write(u64 value) {
        if (!is_eventfd() || value == ~u64{0})
            return -22;
        if (!writable(value))
            return -11;
        counter += value;
        return 8;
    }
};

inline bool linux_rights::has_memory() const {
    for (u32 i = 0; i < count; ++i)
        if (entries[i]->memory) return true;
    return false;
}

class linux_descriptors {
    friend class linux_display;
    friend struct linux_description;
public:
    static constexpr u32 limit = 256;
    static constexpr u32 socket_limit = 64;
    static constexpr u32 pipe_limit = 32;
    static constexpr u32 memory_limit = 32;
    using close_function = i64 (*)(u32);

    linux_descriptors() = default;
    linux_descriptors(const linux_descriptors&) = delete;
    linux_descriptors& operator=(const linux_descriptors&) = delete;

    void init(close_function close_file) {
        if (close_file_ || !close_file)
            return;
        close_file_ = close_file;
        next_identity_ = 1;
        for (u32 fd = 0; fd < 3; ++fd) {
            descriptions_[fd] = {fd, 0, fd + 1, fd ? 1u : 0u, 1, 0, true};
            slots()[fd] = {&descriptions_[fd], 1, false};
        }
    }

    bool select_process(u32 index) {
        if (index >= linux_process_limit) return false;
        selected_ = index;
        return true;
    }
    // Each inherited FD adds one alias. Offset, status flags and the last
    // endpoint close belong to the shared description, CLOEXEC to the slot.
    i64 inherit(u32 index) {
        if (index >= linux_process_limit || index == selected_) return -22;
        for (u32 fd = 0; fd < limit; ++fd) {
            if (tables_[index][fd].description) return -16;
            const auto* description = get(fd);
            if (!description) continue;
            if (description->is_epoll() || description->memory ||
                (description->socket && !description->socket->inheritable())) return -95;
        }
        for (u32 fd = 0; fd < limit; ++fd) {
            auto& target = tables_[index][fd];
            target = slots()[fd];
            if (target.description) ++target.description->references;
        }
        return 0;
    }

    linux_description* get(u32 fd) const {
        return fd < limit ? slots()[fd].description : nullptr;
    }
    u64 generation(u32 fd) const {
        return get(fd) ? slots()[fd].generation : 0;
    }
    bool backing_failed() const { return backing_failed_; }

    // A blocked operation owns its reference independently of every slot.
    // Closing or replacing its original FD cannot redirect the operation.
    linux_description* pin(u32 fd) {
        auto* description = get(fd);
        if (!description || pin_count_ == limit)
            return nullptr;
        ++pin_count_;
        ++description->pins;
        ++description->references;
        return description;
    }
    i64 unpin(linux_description& description) {
        for (auto& owned : descriptions_) {
            if (&owned != &description)
                continue;
            if (!owned.pins)
                return -22;
            --pin_count_;
            --owned.pins;
            return release(owned);
        }
        return -22;
    }

    // In-flight descriptors hold their own references, separate from blocked
    // I/O pins. Excluding sockets and queues keeps the ownership graph acyclic.
    i64 hold_rights(const i32* fds, u32 count, linux_rights& held) {
        if (count > linux_rights::limit) return -90;
        if (held.count || (count && !fds)) return -22;
        if (!count) return 0;
        if (count > rights_limit - rights_count_) return -105;
        for (u32 i = 0; i < count; ++i) {
            const auto* description = get(static_cast<u32>(fds[i]));
            if (!description) return -9;
            if (description->console || description->is_socket() || description->is_epoll()) return -95;
        }
        for (u32 i = 0; i < count; ++i) {
            held.entries[i] = get(static_cast<u32>(fds[i]));
            ++held.entries[i]->references;
        }
        held.count = count;
        held.owner = this;
        rights_count_ += count;
        return 0;
    }
    i64 drop_rights(linux_rights& held) {
        if (!held.count) return 0;
        if (held.owner != this || held.count > linux_rights::limit || held.count > rights_count_)
            return -22;
        i64 error = 0;
        for (u32 i = 0; i < held.count; ++i) {
            const auto result = release(*held.entries[i]);
            held.entries[i] = nullptr;
            if (!error) error = result;
        }
        rights_count_ -= held.count;
        held.count = 0;
        held.owner = nullptr;
        // A completed byte transfer cannot be replayed to report a Files
        // close error. Preserve it for the broker's final close_all.
        if (error && !discarded_close_error_) discarded_close_error_ = error;
        return error;
    }
    i64 plan_rights(const linux_rights& held, u32 count, i32* fds) const {
        if (count > linux_rights::limit) return -90;
        if (count != held.count || (count && (!fds || held.owner != this))) return -22;
        u32 first = 0;
        for (u32 i = 0; i < count; ++i) {
            // vacant also excludes slots whose generation cannot advance.
            const auto fd = vacant(first);
            if (fd < 0) return fd;
            fds[i] = static_cast<i32>(fd);
            first = static_cast<u32>(fd) + 1;
        }
        return 0;
    }
    // All target outputs have been copied. The broker serializes the plan
    // and commit. PEEK installs equally independent aliases without dequeue.
    i64 install_rights(const linux_rights& held, u32 count, const i32* fds, bool cloexec) {
        i32 expected[linux_rights::limit]{};
        const auto result = plan_rights(held, count, expected);
        if (result) return result;
        for (u32 i = 0; i < count; ++i)
            if (!fds || fds[i] != expected[i]) return -22;
        for (u32 i = 0; i < count; ++i) {
            auto& entry = slots()[static_cast<u32>(expected[i])];
            ++held.entries[i]->references;
            entry = {held.entries[i], entry.generation + 1, cloexec};
        }
        return 0;
    }

    // Check the table before asking Files to pin a new object. The broker
    // serializes calls. A failed installation leaves the handle with its caller.
    i64 check_open(u32 flags) const {
        u32 index = 0;
        return destination(flags, false, index);
    }
    i64 open(u32 handle, u32 size, u32 flags) {
        return install({handle, size, 0, largefile | (flags & nonblock), 1, 0, false}, flags);
    }
    i64 memfd(u32 flags, u64 base, linux_memfd::page_operation change) {
        if (flags & ~3u) return -22;
        if (!change) return -38;
        if (!base || base % linux_memfd::page || base > ~u64{0} - u64{memory_limit} * linux_memfd::capacity)
            return -22;
        const u32 fd_flags = flags & 1 ? open_cloexec : 0;
        u32 index = 0;
        const auto fd = destination(fd_flags, false, index);
        if (fd < 0) return fd;
        for (u32 i = 0; i < memory_limit; ++i) {
            auto& object = memory_files_[i];
            if (object.active()) continue;
            object.open(static_cast<u8>(i + 1), base + u64{i} * linux_memfd::capacity, change, flags & 2);
            linux_description description{};
            description.flags = 2 | largefile;
            description.references = 1;
            description.memory = &object;
            commit(static_cast<u32>(fd), index, description, fd_flags);
            return fd;
        }
        return -23;
    }
    linux_memfd* memory_file(u8 number) {
        if (!number || number > memory_limit) return nullptr;
        auto& object = memory_files_[number - 1];
        return object.active() ? &object : nullptr;
    }
    i64 eventfd(u32 initial, u32 flags) {
        linux_description description{};
        description.flags = 2u | (flags & nonblock);
        description.references = 1;
        description.event_counter = true;
        description.semaphore = (flags & event_semaphore) != 0;
        description.counter = initial;
        return install(description, flags);
    }
    i64 epoll(u32 flags) {
        if (flags & ~open_cloexec)
            return -22;
        linux_description description{};
        description.flags = 2;
        description.references = 1;
        description.event_queue = true;
        return install(description, flags);
    }
    i64 socketpair(u32 family, u32 type, u32 protocol, u64 address, socket_copy copy,
                   linux_credentials creator = instance_credentials) {
        if (type & ~(0xfu | nonblock | open_cloexec))
            return -22;
        if (family != 1)
            return -97;
        const bool sequenced = (type & 0xfu) == 5;
        if (!sequenced && (type & 0xfu) != 1)
            return -94;
        if (protocol)
            return -93;
        return install_pair(type, address, copy, &creator);
    }
    i64 pipe(u32 flags, u64 address, socket_copy copy) {
        if (flags & ~(nonblock | open_cloexec)) return -22;
        return install_pair(flags, address, copy, nullptr);
    }

private:
    i64 install_pair(u32 flags, u64 address, socket_copy copy, const linux_credentials* creator) {
        if (!close_file_)
            return -5;
        if (!next_identity_ || next_identity_ == ~u32{0})
            return -75;

        // Reserve both destinations under the single broker. No externally
        // visible table mutation occurs until the complete vector copies out.
        i32 fds[2]{};
        u32 indices[2]{};
        u32 first_fd = 0;
        for (u32 side = 0; side < 2; ++side) {
            const auto fd = vacant(first_fd);
            if (fd < 0)
                return fd;
            fds[side] = static_cast<i32>(fd);
            first_fd = static_cast<u32>(fd) + 1;
        }
        u32 index = 0;
        for (u32 side = 0; side < 2; ++side) {
            while (index < limit && descriptions_[index].references)
                ++index;
            if (index == limit)
                return -23;
            indices[side] = index++;
        }
        linux_pipe* channel = nullptr;
        linux_socket_pair* socket = nullptr;
        if (!creator) {
            for (auto& candidate : pipes_)
                if (!candidate.reader_ && !candidate.writer_) { channel = &candidate; break; }
        } else {
            for (auto& candidate : sockets_)
                if (!candidate.endpoints_) { socket = &candidate; break; }
        }
        if (!channel && !socket) return -23;
        if (!copy || !address || address > ~u64{0} - sizeof(fds) ||
            copy(address, fds, sizeof(fds), true) != static_cast<i64>(sizeof(fds)))
            return -14;
        if (channel) channel->open();
        else socket->open(this, (flags & 0xfu) == 5, *creator);
        for (u32 side = 0; side < 2; ++side) {
            linux_description description{};
            description.flags = (channel ? side : 2u) | (flags & nonblock);
            description.references = 1;
            description.channel = channel;
            description.socket = socket;
            description.socket_side = socket ? side : 0;
            commit(static_cast<u32>(fds[side]), indices[side], description, flags);
        }
        return 0;
    }

public:
    i64 close(u32 fd) {
        auto* description = get(fd);
        if (!description)
            return -9;
        slots()[fd].description = nullptr;
        slots()[fd].cloexec = false;
        return release(*description);
    }
    i64 close_on_exec() {
        i64 first_error = 0;
        for (u32 fd = 0; fd < limit; ++fd) {
            if (!slots()[fd].cloexec) continue;
            const auto result = close(fd);
            if (!first_error) first_error = result;
        }
        return backing_failed_ ? -4096 : first_error;
    }
    i64 close_all() {
        i64 first_error = 0;
        for (u32 fd = 0; fd < limit; ++fd) {
            if (!get(fd))
                continue;
            const i64 result = close(fd);
            if (!first_error)
                first_error = result;
        }
        if (!first_error) first_error = discarded_close_error_;
        discarded_close_error_ = 0;
        return backing_failed_ ? -4096 : first_error;
    }

    i64 dup(u32 fd) { return fcntl(fd, 0, 0); }
    i64 dup2(u32 fd, u32 target) {
        if (fd == target)
            return get(fd) ? static_cast<i64>(fd) : -9;
        return dup3(fd, target, 0);
    }
    i64 dup3(u32 fd, u32 target, u32 flags) {
        if (fd == target || (flags & ~open_cloexec))
            return -22;
        auto* source = get(fd);
        if (!source || target >= limit)
            return -9;
        auto& entry = slots()[target];
        if (entry.generation == ~u64{0})
            return -75;
        // Retain before replacing, including when target already aliases
        // source. Linux dup2/dup3 discard close errors from the old target.
        auto* previous = entry.description;
        ++source->references;
        entry = {source, entry.generation + 1, (flags & open_cloexec) != 0};
        if (previous)
            (void)release(*previous);
        if (backing_failed_) return -4096;
        return target;
    }

    i64 fcntl(u32 fd, u32 command, u64 argument) {
        auto* description = get(fd);
        if (!description)
            return -9;
        const u32 value = static_cast<u32>(argument);
        switch (command) {
        case 0: // F_DUPFD
        case 1030: { // F_DUPFD_CLOEXEC
            if (value >= limit)
                return -22;
            const auto target = vacant(value);
            if (target < 0)
                return target;
            return dup3(fd, static_cast<u32>(target), command == 1030 ? open_cloexec : 0);
        }
        case 1: // F_GETFD
            return slots()[fd].cloexec ? 1 : 0;
        case 2: // F_SETFD
            slots()[fd].cloexec = (value & 1) != 0;
            return 0;
        case 3: // F_GETFL
            return description->flags;
        case 1031: // F_SETPIPE_SZ
        case 1032: // F_GETPIPE_SZ
            if (!description->is_pipe()) return -9;
            if (command == 1031 && value > linux_pipe::capacity) return -1;
            return linux_pipe::capacity;
        case 1033: // F_ADD_SEALS
            return description->memory ? description->memory->add_seals(value) : -22;
        case 1034: // F_GET_SEALS
            return description->memory ? static_cast<i64>(description->memory->seals()) : -22;
        case 4: // F_SETFL
            if (value & ~(3u | largefile | nonblock))
                return -22;
            description->flags = (description->flags & ~nonblock) | (value & nonblock);
            return 0;
        default:
            return -22;
        }
    }

    i64 seek(u32 fd, i64 delta, u32 origin) {
        auto* description = get(fd);
        if (!description)
            return -9;
        if (description->console || description->is_epoll() || description->is_socket() || description->is_pipe())
            return -29;
        if (description->is_eventfd())
            return 0;
        if (origin > 2)
            return -22;
        const i64 base = origin == 0 ? 0 : origin == 1 ? static_cast<i64>(description->offset)
                                                       : static_cast<i64>(description->file_size());
        if (delta < -base || delta > 0xffffffffLL - base)
            return -22;
        description->offset = static_cast<u64>(base + delta);
        return base + delta;
    }

private:
    // Every socket direction can queue four batches. Each of the 128 broker
    // contexts can also retain one batch while waiting to send.
    static constexpr u32 rights_limit =
        (socket_limit * 2 * linux_socket_pair::batch_limit + 128) * linux_rights::limit;
    u32 rights_count_ = 0;
    i64 discarded_close_error_ = 0;
    bool backing_failed_ = false;
    static constexpr u32 open_cloexec = 0x80000, nonblock = 0x800, largefile = 0x8000, event_semaphore = 1;
    struct slot {
        linux_description* description;
        u64 generation;
        bool cloexec;
    };
    slot tables_[linux_process_limit][limit]{};
    u32 selected_ = 0;
    slot* slots() { return tables_[selected_]; }
    const slot* slots() const { return tables_[selected_]; }
    linux_description descriptions_[limit]{};
    linux_socket_pair sockets_[socket_limit]{};
    linux_pipe pipes_[pipe_limit]{};
    linux_memfd memory_files_[memory_limit]{};
    close_function close_file_ = nullptr;
    u32 next_identity_ = 0;
    u32 pin_count_ = 0;

    i64 vacant(u32 first) const {
        for (u32 fd = first; fd < limit; ++fd)
            if (!slots()[fd].description && slots()[fd].generation != ~u64{0})
                return fd;
        return -24;
    }
    i64 destination(u32 flags, bool event_counter, u32& index) const {
        const u32 allowed = open_cloexec | nonblock | (event_counter ? event_semaphore : largefile);
        if (flags & ~allowed)
            return event_counter ? -22 : -30;
        if (!close_file_)
            return -5;
        if (!next_identity_)
            return -75;
        const i64 fd = vacant(0);
        if (fd < 0)
            return fd;
        for (index = 0; index < limit; ++index)
            if (!descriptions_[index].references)
                return fd;
        // All descriptions are live even though the FD table has a hole.
        return -23;
    }
    i64 install(linux_description description, u32 flags) {
        u32 index = 0;
        const i64 fd = destination(flags, description.is_eventfd(), index);
        if (fd < 0)
            return fd;
        commit(static_cast<u32>(fd), index, description, flags);
        return fd;
    }
    void commit(u32 fd, u32 index, linux_description description, u32 flags) {
        description.identity = next_identity_++;
        descriptions_[index] = description;
        auto& entry = slots()[fd];
        entry = {&descriptions_[index], entry.generation + 1, (flags & open_cloexec) != 0};
    }
    i64 release(linux_description& description) {
        if (--description.references)
            return 0;
        if (description.channel) {
            description.channel->release(description.pipe_writer());
            description = {};
            return 0;
        }
        if (auto* memory = description.memory) {
            description = {};
            // This is a backing lifetime failure, including when the
            // final reference was discarded inside a socket operation.
            const auto result = memory->close();
            if (result) backing_failed_ = true;
            return result;
        }
        const auto handle = description.handle;
        const bool file = !description.console && !description.is_eventfd() && !description.is_epoll() &&
                          !description.is_socket();
        if (description.socket)
            description.socket->release(description.socket_side);
        description = {};
        return file ? close_file_(handle) : 0;
    }
};

inline i64 linux_description::check_rights(const linux_rights& held) const {
    if (!held.count) return 0;
    if (!socket) return -88;
    if (!socket->connected_) return -107;
    if (is_display()) return -95;
    if (held.count > linux_rights::limit) return -90;
    if (held.owner != socket->table_) return -22;
    if (!held.has_memory()) return 0;
    // Backing pages cannot move between bindings. Both directions must be
    // private, since closing either side can also retire a queued attachment.
    // Each process has just one thread while children are live. It releases
    // any outstanding I/O pins before dropping its slots on exit.
    const auto& table = *held.owner;
    for (u32 i = 0; i < linux_process_limit; ++i) {
        if (i == table.selected_) continue;
        for (const auto& slot : table.tables_[i])
            if (slot.description && slot.description->socket == socket) return -95;
    }
    return 0;
}

inline void linux_rights::discard() {
    if (owner) (void)owner->drop_rights(*this);
}
}
