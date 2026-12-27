// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "runtime.hpp"
#include "page_update.hpp"
#include "linux_descriptors.hpp"
#include "linux_display.hpp"
#include "linux_identity.hpp"
#include "linux_threads.hpp"
#include <string.h>
#include <xos/interactium_client.hpp>
#include <xos/thread_abi.hpp>
#include <xos/vm_abi.hpp>
namespace xos::mwh {
namespace ed = execution_domain;
static file::client files;
static launch_message identity;
static ed::event event;
static u8 buffer[4096];
static linux_descriptors descriptors;
static linux_display display;
static bool shared_pages_available;
struct mapped_page {
    u64 address;
    u32 identity;
    u64 offset;
    u8 protection;
    bool anonymous;
    u8 memory_slot = 0;
    bool may_write = false, no_execute = false;
};
static_assert(sizeof(mapped_page) == 32);
static mapped_page pages[process_max_pages];
static u32 page_count;
static u8 previous_protection[process_max_pages];
static u64 next_map = 0x48000000, heap_end = 0x44000000;
static i64 copy(u64 address, void *bytes, u64 length, bool write) {
    auto r = ed::make_request(ed::operation::copy, identity.binding, event.token);
    r.address = address;
    r.buffer = reinterpret_cast<u64>(bytes);
    r.length = length;
    r.flags = write ? ed::copy_write : 0;
    return ed::invoke(r);
}
static i64 page_action(ed::operation action, u64 address, u64 protection = 0, const void *data = nullptr,
                       u64 length = 0) {
    auto r = ed::make_request(action, identity.binding, event.token);
    if (action == ed::operation::page_map && protection == 0) r.flags = ed::map_initial_none;
    r.address = address;
    r.value = protection;
    r.buffer = reinterpret_cast<u64>(data);
    r.length = length;
    bool retried = false;
    const i64 result = update_page(r, [](const ed::request& request) { return ed::invoke(request); }, [&]() {
        // op8/op9 returned resources with the old page in place. Give the
        // peer a scheduling turn before asking for a fresh invalidation.
        diagnostic("MWH_PAGE_RESOURCE ", static_cast<i64>(action));
        retried = true;
        sdk::yield();
        return true;
    });
    if (retried) diagnostic("MWH_PAGE_RETRY_RESULT ", result);
    return result;
}
static bool string(u64 address, char *value, u32 capacity) {
    // Never read past the first NUL or across an unchecked target page.
    for (u32 i = 0; i < capacity; ++i) {
        if (copy(address + i, value + i, 1, false) != 1)
            return false;
        if (!value[i])
            return true;
    }
    return false;
}
static i64 file_error(i64 code) {
    if (code == static_cast<i64>(file::status::not_found))
        return -2;
    if (code == static_cast<i64>(file::status::access_denied))
        return -13;
    if (code == static_cast<i64>(file::status::full))
        return -24;
    return -5;
}
static i64 close_file(u32 handle) {
    const i64 result = files.close(handle);
    return result ? file_error(result) : 0;
}
static i64 memory_page(u64 address, bool create) {
    const auto action = create ? ed::operation::backing_create : ed::operation::backing_release;
    auto request = ed::make_request(action, identity.binding, create ? event.token : 0);
    request.address = address;
    const auto result = ed::invoke(request);
    if (!result) return 0;
    return result == static_cast<i64>(ed::result::resources) ? -12 : -5;
}
static i64 create_memory_file(u64 name, u32 flags) {
    if (!shared_pages_available) return -38;
    if (flags & ~3u) return -22;
    // The debug name is not a path and grants no Files handle.
    for (u32 i = 0; i <= 249; ++i) {
        char ch;
        if (name + i < name || copy(name + i, &ch, 1, false) != 1) return -14;
        if (ch) continue;
        constexpr u64 window = u64{linux_descriptors::memory_limit} * linux_memfd::capacity;
        static_assert(window <= vm_arena_end - vm_arena_begin);
        return descriptors.memfd(flags, vm_arena_end - window, memory_page);
    }
    return -22;
}
static i64 truncate_memory(u32 fd, u64 length) {
    const auto* description = descriptors.get(fd);
    if (!description) return -9;
    auto* file = description->memory;
    if (!file) return -22;
    u64 mapped_end = 0;
    if (length < file->size()) {
        for (u32 i = 0; i < page_count; ++i) {
            const auto& page = pages[i];
            if (page.memory_slot == file->slot() && page.offset + 4096 > mapped_end)
                mapped_end = page.offset + 4096;
        }
    }
    return file->resize(length, mapped_end);
}
static i64 write_memory(linux_description& description, u64 address, u64 length, u64 position, bool positional) {
    const auto amount = length > sizeof(buffer) ? sizeof(buffer) : length;
    if (static_cast<i64>(position) < 0) return -22;
    if (amount && !description.memory->may_write()) return -1;
    // Stage a bounded transfer. The user's input may alias this same page.
    if (amount && copy(address, buffer, amount, false) != static_cast<i64>(amount)) return -14;
    const auto result = description.memory->write_at(position, buffer, amount);
    if (!positional && result > 0) description.offset += static_cast<u64>(result);
    return result;
}
static i64 open_file(u64 name, u32 flags) {
    const i64 available = descriptors.check_open(flags);
    if (available < 0)
        return available;
    // private rootfs is read-only
    char path[256], native[256];
    if (!string(name, path, sizeof(path)))
        return -14;
    if (!root_name(path, native, sizeof(native)))
        return -13;
    u32 h = 0, n = 0, v = 0;
    i64 result = files.open(native, file::read_only | file::open_pin, h, n, v);
    if (result)
        return file_error(result);
    const i64 fd = descriptors.open(h, n, flags);
    if (fd < 0 && close_file(h))
        return -5;
    return fd;
}
static i64 read_file(u32 fd, u64 address, u64 length, u64 offset, bool positional) {
    auto* description = descriptors.get(fd);
    // Native stdin is the private launcher channel. Linux aliases never
    // authorize reads from that channel.
    if (!description || description->console)
        return -9;
    if (description->is_epoll())
        return positional ? -29 : -22;
    if (description->is_eventfd() || description->is_socket() || description->is_pipe())
        return -29;
    auto &d = *description;
    if (!positional)
        offset = d.offset;
    else if (static_cast<i64>(offset) < 0)
        return -22;
    u32 amount = static_cast<u32>(length > 4096 ? 4096 : length);
    const u32 size = d.file_size();
    if (offset > size)
        amount = 0;
    else if (amount > size - offset)
        amount = static_cast<u32>(size - offset);
    if (!amount)
        return 0;
    if (d.memory) {
        if (d.memory->read_at(offset, buffer, amount) != amount) return -5;
    } else if (!read_exact(files, d.handle, offset, buffer, amount))
        return -5;
    if (copy(address, buffer, amount, true) != amount)
        return -14;
    if (!positional)
        d.offset += amount;
    return amount;
}
struct linux_stat {
    u64 dev, ino, nlink;
    u32 mode, uid, gid, pad;
    u64 rdev, size, blksize, blocks;
    i64 atime, atime_ns, mtime, mtime_ns, ctime, ctime_ns, unused[3];
};
static_assert(sizeof(linux_stat) == 144);
static i64 stat_file(u32 fd, u64 address) {
    const auto* description = descriptors.get(fd);
    if (!description)
        return -9;
    linux_stat s{};
    s.nlink = 1;
    s.uid = instance_credentials.uid;
    s.gid = instance_credentials.gid;
    s.blksize = 4096;
    if (description->is_pipe()) {
        s.mode = 0010600;
        // install_pair assigns consecutive identities, read end first.
        s.ino = u64{4} + description->identity - (description->pipe_writer() ? 1 : 0);
    } else if (description->is_socket()) {
        s.mode = 0140777;
        s.ino = u64{4} + description->identity;
    } else if (description->is_eventfd() || description->is_epoll()) {
        s.mode = 0600;
        s.ino = u64{4} + description->identity;
    } else if (description->console) {
        s.mode = 0010600;
        s.ino = description->identity;
    } else {
        s.mode = description->memory ? 0100777 : 0100444;
        if (description->memory) s.nlink = 0;
        s.size = description->file_size();
        s.ino = u64{4} + description->identity;
        s.blocks = (s.size + 511) / 512;
    }
    return copy(address, &s, sizeof(s), true) == sizeof(s) ? 0 : -14;
}
static mapped_page *mapped(u64 address) {
    for (u32 i = 0; i < page_count; ++i)
        if (pages[i].address == address)
            return &pages[i];
    return nullptr;
}
static bool valid_range(u64 address, u64 length) {
    return length && !(address & 4095) && address >= 0x40000000 && address < 0x5fe00000 &&
           length <= 0x5fe00000 - address;
}
static bool drop_view(const mapped_page& page) {
    if (!page.memory_slot) return true;
    auto* file = descriptors.memory_file(page.memory_slot);
    return file && !file->release_view(page.may_write);
}
static i64 remove_page(u64 address) {
    auto* page = mapped(address);
    if (!page) return -4096;
    const auto result = page_action(ed::operation::page_remove, address);
    // A refused split or invalidation leaves this whole page in place.
    if (result == static_cast<i64>(ed::result::resources)) return -12;
    if (result) return -4096;
    if (page->memory_slot) diagnostic("MWH_MEMFD_UNMAP ", page->offset / 4096);
    if (!drop_view(*page)) return -4096;
    *page = pages[--page_count];
    return 0;
}
static i64 protect(u64 address, u64 length, u64 protection) {
    if ((protection != 0 && protection != 1 && protection != 3 && protection != 5) ||
        !valid_range(address, length))
        return -22;
    length = (length + 4095) & ~u64{4095};
    if (length / 4096 > process_max_pages)
        return -12;
    // Validate the whole tracked range before publishing any protection change.
    for (u64 offset = 0; offset < length; offset += 4096) {
        auto *p = mapped(address + offset);
        if (!p)
            return -12;
        if ((p->no_execute && protection == 5) ||
            (p->memory_slot && protection == 3 && !p->may_write)) return -13;
        previous_protection[offset / 4096] = p->protection;
    }
    for (u64 offset = 0; offset < length; offset += 4096) {
        i64 result = page_action(ed::operation::page_protect, address + offset, protection);
        if (result) {
            while (offset) {
                offset -= 4096;
                u8 old = previous_protection[offset / 4096];
                if (page_action(ed::operation::page_protect, address + offset, old))
                    return -4096;
                mapped(address + offset)->protection = old;
            }
            return result == static_cast<i64>(ed::result::address) ||
                   result == static_cast<i64>(ed::result::resources) ? -12 : -5;
        }
        mapped(address + offset)->protection = static_cast<u8>(protection);
    }
    return 0;
}
static i64 map_memory(u64 hint, u64 length, u64 protection, u64 flags, u32 fd, u64 offset) {
    // Linux MAP_STACK is a mapping hint with no additional x86-64 semantics.
    // glibc supplies it for its explicitly allocated pthread stack mappings.
    if (!length || length > 256ull * 1024 * 1024 || (offset & 4095) ||
        (protection != 0 && protection != 1 && protection != 3 && protection != 5) ||
        (flags & ~(u64{3} | 0x10 | 0x20 | 0x800 | 0x1000 | 0x20000)) ||
        ((flags & 3) != 1 && (flags & 3) != 2))
        return -22;
    const bool anonymous = (flags & 0x20) != 0, fixed = (flags & 0x10) != 0;
    const bool shared = flags & 1;
    const auto* description = anonymous ? nullptr : descriptors.get(fd);
    if (!anonymous && (!description || description->console))
        return -9;
    if (description && (description->is_eventfd() || description->is_epoll() || description->is_socket() ||
                        description->is_pipe()))
        return -19;
    length = (length + 4095) & ~u64{4095};
    auto* memory = description ? description->memory : nullptr;
    if (shared && !memory) return -95;
    if (memory) {
        if (fixed) return -95;
        if (protection == 5) return -13;
        if (shared && protection == 3 && !memory->may_write()) return -1;
        if (offset > memory->size() || length > memory->size() - offset) return -95;
    }
    u64 address = fixed ? hint : next_map;
    if (!valid_range(address, length) || (!fixed && (address >= 0x50000000 || length > 0x50000000 - address)))
        return -12;
    u64 additional = 0;
    for (u64 delta = 0; delta < length; delta += 4096) {
        auto *old = mapped(address + delta);
        if (old && !fixed)
            return -95;
        if (!old)
            ++additional;
    }
    if (additional > process_max_pages - page_count)
        return -12;
    if (offset > ~u64{0} - length)
        return -22;
    u64 made = 0;
    for (; made < length; made += 4096) {
        const u64 at = address + made;
        if (shared) {
            // Capture the permission ceiling at creation. FUTURE_WRITE
            // affects later views, including initially read-only mappings.
            const bool writable = memory->may_write();
            auto request = ed::make_request(ed::operation::page_share, identity.binding, event.token);
            request.address = at;
            request.buffer = memory->address(offset + made);
            request.value = protection;
            request.flags = writable ? ed::share_writable : 0;
            if (ed::invoke(request)) break;
            memory->retain_view(writable);
            pages[page_count++] = {at, description->identity, offset + made, static_cast<u8>(protection),
                                   false, memory->slot(), writable, true};
            diagnostic("MWH_MEMFD_SHARE ", (offset + made) / 4096);
            continue;
        }
        auto *old = mapped(at);
        memset(buffer, 0, sizeof(buffer));
        u32 bytes = 0;
        if (memory) {
            bytes = sizeof(buffer);
            if (memory->read_at(offset + made, buffer, bytes) != bytes) break;
        } else if (description) {
            const auto &d = *description;
            u64 position = offset + made;
            if (position < d.size) {
                bytes = static_cast<u32>(d.size - position > 4096 ? 4096 : d.size - position);
                if (!read_exact(files, d.handle, position, buffer, bytes))
                    break;
            }
        }
        // Read replacement bytes before changing an existing page.
        if (old && remove_page(at))
            break;
        // Populate inaccessible pages in their final state. With the v8
        // profile this never installs a transient readable translation.
        const bool hidden = !protection || (!anonymous && !bytes);
        const u64 actual = hidden ? (shared_pages_available ? 0 : 1) : protection;
        if (page_action(ed::operation::page_map, at, actual, bytes ? buffer : nullptr, bytes))
            break;
        pages[page_count++] = {at, description ? description->identity : 0, offset + made,
                               static_cast<u8>(actual), anonymous, 0, false, memory != nullptr};
        // Older profiles require a separate downgrade.
        if (hidden && actual) {
            if (page_action(ed::operation::page_protect, at, 0)) {
                if (remove_page(at)) return -4096;
                break;
            }
            mapped(at)->protection = 0;
        }
    }
    if (made != length) {
        // A failed fixed replacement terminates this slice's instance rather
        // than returning a partially replaced mapping as a successful mmap.
        if (fixed)
            return -4096;
        while (made) {
            made -= 4096;
            if (remove_page(address + made))
                return -4096;
        }
        return -12;
    }
    if (!fixed)
        next_map = address + length + 4096;
    return static_cast<i64>(address);
}
static i64 dispatch() {
    const auto *a = event.arguments;
    // Linux x86-64 passes int/unsigned int arguments in 64-bit registers.
    // Only narrow the arguments that have those types.
    const u32 fd = static_cast<u32>(a[0]);
    switch (event.number) {
    case 0:
        return read_file(fd, a[1], a[2], 0, false);
    case 1: {
        auto* stream = descriptors.get(fd);
        if (stream && stream->memory) return write_memory(*stream, a[1], a[2], stream->offset, false);
        if (stream && stream->is_epoll())
            return -22;
        if (!stream || !stream->console || !stream->handle)
            return -9;
        // Native console writes accept at most 256 bytes. Returning a real
        // short write lets Linux stdio retry the rest of its buffered output.
        u64 n = a[2] > 256 ? 256 : a[2];
        if (!n)
            return 0;
        if (copy(a[1], buffer, n, false) != static_cast<i64>(n))
            return -14;
        const auto result = sdk::write(stream->handle, buffer, n);
        return result < 0 ? -5 : result;
    }
    case 3:
        return descriptors.close(fd);
    case 5:
        return stat_file(fd, a[1]);
    case 8:
        return descriptors.seek(fd, static_cast<i64>(a[1]), static_cast<u32>(a[2]));
    case 9:
        return map_memory(a[0], a[1], a[2], a[3], static_cast<u32>(a[4]), a[5]);
    case 10:
        return protect(a[0], a[1], a[2]);
    case 11: {
        if (!valid_range(a[0], a[1]))
            return -22;
        bool removed = false;
        for (u64 d = 0; d < ((a[1] + 4095) & ~u64{4095}); d += 4096) {
            if (!mapped(a[0] + d)) continue;
            const auto error = remove_page(a[0] + d);
            // Prior removals are irreversible. Only an unchanged range
            // can report a recoverable allocation failure to the caller.
            if (error) return removed ? -4096 : error;
            removed = true;
        }
        return 0;
    }
    case 12: {
        if (!a[0])
            return heap_end;
        if (a[0] < 0x44000000 || a[0] >= 0x47000000)
            return heap_end;
        u64 end = (a[0] + 4095) & ~u64{4095}, old = (heap_end + 4095) & ~u64{4095}, cursor = old;
        for (; cursor < end; cursor += 4096) {
            if (page_count == process_max_pages || mapped(cursor) ||
                page_action(ed::operation::page_map, cursor, 3))
                break;
            pages[page_count++] = {cursor, 0, 0, 3, true};
        }
        if (cursor < end) {
            while (cursor > old) {
                cursor -= 4096;
                if (remove_page(cursor))
                    return -4096;
            }
            return heap_end;
        }
        for (cursor = end; cursor < old; cursor += 4096)
            if (remove_page(cursor))
                return -4096;
        heap_end = a[0];
        return heap_end;
    }
    case 16: {
        const auto* endpoint = descriptors.get(fd);
        if (!endpoint) return -9;
        if (static_cast<u32>(a[1]) != 0x541b || (!endpoint->is_pipe() && !endpoint->is_display()))
            return -25;
        u32 pending = endpoint->is_pipe() ? endpoint->pipe_bytes() : endpoint->socket_bytes();
        return copy(a[2], &pending, sizeof(pending), true) == sizeof(pending) ? 0 : -14;
    }
    case 17:
        return read_file(fd, a[1], a[2], a[3], true);
    case 18: {
        auto* stream = descriptors.get(fd);
        if (stream && stream->is_pipe()) return -29;
        if (!stream || !stream->memory) return -9;
        return write_memory(*stream, a[1], a[2], a[3], true);
    }
    case 19: case 20: {
        auto* stream = descriptors.get(fd);
        if (event.number == 19 && (!stream || !stream->memory)) return -38;
        if (stream && stream->is_epoll())
            return -22;
        if (stream && (stream->is_eventfd() || stream->is_socket()))
            return -95;
        if (!stream || (!stream->memory && (!stream->console || !stream->handle)))
            return -9;
        if (a[2] > 16)
            return -22;
        struct vector {
            u64 address, length;
        };
        vector vectors[16]{};
        if (a[2] && copy(a[1], vectors, a[2] * 16, false) != static_cast<i64>(a[2] * 16))
            return -14;
        if (stream->memory) {
            const bool read = event.number == 19;
            const i64 available = read ? stream->memory->read_at(stream->offset, buffer, sizeof(buffer))
                                       : static_cast<i64>(sizeof(buffer));
            if (available < 0) return available;
            u64 done = 0;
            for (u32 i = 0; i < a[2] && done < static_cast<u64>(available); ++i) {
                const auto remaining = static_cast<u64>(available) - done;
                const auto count = vectors[i].length < remaining ? vectors[i].length : remaining;
                if (!count) continue;
                if (!read && !stream->memory->may_write()) return -1;
                if (copy(vectors[i].address, buffer + done, count, read) != static_cast<i64>(count)) {
                    if (!done) return -14;
                    break;
                }
                done += count;
            }
            const i64 result = read ? static_cast<i64>(done) : stream->memory->write_at(stream->offset, buffer, done);
            if (result > 0) stream->offset += static_cast<u64>(result);
            return result;
        }
        i64 written = 0;
        for (u32 i = 0; i < a[2]; ++i) {
            u64 n = vectors[i].length > 256 ? 256 : vectors[i].length;
            if (!n)
                continue;
            if (copy(vectors[i].address, buffer, n, false) != static_cast<i64>(n))
                return written ? written : -14;
            i64 result = sdk::write(stream->handle, buffer, n);
            if (result < 0)
                return written ? written : -5;
            written += result;
            if (static_cast<u64>(result) != vectors[i].length)
                break;
        }
        return written;
    }
    case 32:
        return descriptors.dup(fd);
    case 33:
        return descriptors.dup2(fd, static_cast<u32>(a[1]));
    case 41:
        return identity.display_service ? display.socket(descriptors, fd, static_cast<u32>(a[1]),
                                                     static_cast<u32>(a[2])) : -38;
    case 42:
        return identity.display_service ? display.connect(descriptors, fd, a[1], static_cast<u32>(a[2]), copy) : -38;
    case 51: case 52:
        return display.socket_name(descriptors, fd, a[1], a[2], event.number == 52, copy);
    case 72:
        return descriptors.fcntl(fd, static_cast<u32>(a[1]), a[2]);
    case 77:
        return truncate_memory(fd, a[1]);
    case 319:
        return create_memory_file(a[0], static_cast<u32>(a[1]));
    case 284:
    case 290:
        return descriptors.eventfd(static_cast<u32>(a[0]), event.number == 290 ? static_cast<u32>(a[1]) : 0);
    case 292:
        return descriptors.dup3(fd, static_cast<u32>(a[1]), static_cast<u32>(a[2]));
    case 63: {
        char fields[6][65]{};
        memcpy(fields[0], "Linux", 6);
        memcpy(fields[1], "mwh", 4);
        memcpy(fields[2], "3.2.0-mwh", 10);
        memcpy(fields[3], "MWH compatibility profile", 26);
        memcpy(fields[4], "x86_64", 7);
        memcpy(fields[5], "local", 6);
        return copy(a[0], fields, sizeof(fields), true) == sizeof(fields) ? 0 : -14;
    }
    case 21: {
        char name[256], native[256];
        if (!string(a[0], name, sizeof(name)))
            return -14;
        if (!root_name(name, native, sizeof(native)))
            return -13;
        u32 size = 0, version = 0;
        i64 r = files.stat(native, size, version);
        return r ? file_error(r) : (a[1] & 2) ? -30 : 0;
    }
    case 257:
        if (static_cast<i32>(a[0]) != -100)
            return -95;
        return open_file(a[1], static_cast<u32>(a[2]));
    case 262: {
        char path[256];
        if (!string(a[1], path, sizeof(path)))
            return -14;
        if (!path[0] && static_cast<u32>(a[3]) == 0x1000)
            return stat_file(fd, a[2]);
        return -95;
    }
    case 302: {
        if (a[0] && a[0] != 1)
            return -3;
        if (a[2])
            return -1;
        u64 limit[2]{};
        if (a[1] == 3)
            limit[0] = limit[1] = process_stack_pages * 4096;
        else if (a[1] == 7)
            limit[0] = limit[1] = linux_descriptors::limit;
        else if (a[1] == 9)
            limit[0] = limit[1] = process_max_pages * 4096ull;
        else
            return -22;
        return !a[3] || copy(a[3], limit, sizeof(limit), true) == sizeof(limit) ? 0 : -14;
    }
    case 318: {
        if (a[2] & ~u64{3})
            return -22;
        u64 n = a[1] > 256 ? 256 : a[1];
        if (!n)
            return 0;
        if (sdk::syscall(sys_random_bytes, reinterpret_cast<u64>(buffer), n))
            return -5;
        return copy(a[0], buffer, n, true) == static_cast<i64>(n) ? static_cast<i64>(n) : -14;
    }
    default:
        diagnostic("MWH_UNSUPPORTED syscall=", event.number);
        return -38;
    }
}
int broker_main() {
    if (!files.init())
        return 125;
    descriptors.init(close_file);
    u64 deadline = static_cast<u64>(sdk::syscall(sys_clock_monotonic)) + 5000000000ull;
    while (sdk::read(0, &identity, sizeof(identity)) != sizeof(identity)) {
        if (static_cast<u64>(sdk::syscall(sys_clock_monotonic)) >= deadline)
            return 125;
        sdk::syscall(3);
    }
    if (ed::invoke(ed::make_request(ed::operation::confirm, identity.binding)))
        return 125;
    if (identity.area_count > 32)
        return 125;
    interactium::client desktop;
    if (identity.display_service) x11_bridge::bind(desktop, identity.display_service);
    for (u32 i = 0; i < identity.area_count; ++i) {
        const auto &area = identity.areas[i];
        if (area.end <= area.begin || !valid_range(area.begin, area.end - area.begin))
            return 125;
        for (u64 address = area.begin; address < area.end; address += 4096) {
            if (page_count == process_max_pages || mapped(address))
                return 125;
            pages[page_count++] = {address, 0, 0, static_cast<u8>(area.protection), false};
        }
    }
    if (sdk::syscall(sys_pipe_write, identity.ack_token, reinterpret_cast<u64>(&identity.binding), 8) != 8)
        return 125;
    int status = 0;
    ed::information_waits wait_info{};
    const bool blocking_activity = ed::available_waits(wait_info);
    ed::information_frames frame_info{};
    ed::information_interrupts interrupt_info{};
    const bool signal_frames = ed::available_frames(frame_info);
    const bool async_signals = signal_frames && ed::available_interrupts(interrupt_info);
    ed::information_deadlines deadline_info{};
    configure_linux_signal_frames(signal_frames, async_signals,
                                  async_signals && ed::available_deadlines(deadline_info));
    ed::information_updates update_info{};
    configure_linux_word_updates(blocking_activity && ed::available_updates(update_info));
    ed::information_shared_pages page_info{};
    shared_pages_available = ed::available_shared_pages(page_info);
    configure_linux_descriptors(&descriptors);
    for (;;) {
        // Also service timers while another thread keeps the broker busy.
        u64 next_deadline = ed::deadline_infinite;
        if (!service_linux_deadlines(identity.binding, next_deadline)) {
            status = 125;
            break;
        }
        if (display.active()) {
            if (!display.service(identity.binding, notify_linux_display)) {
                status = 125;
                break;
            }
            // Interactium input is independent of execution-domain activity.
            // Sample it while every Linux thread is parked, without moving an
            // earlier timer or spinning on an empty display connection.
            if (display.active()) {
                const auto now = sdk::syscall(sys_clock_monotonic);
                if (now < 0) { status = 125; break; }
                const u64 sample = static_cast<u64>(now) + 10000000;
                if (sample < next_deadline) next_deadline = sample;
            }
        }
        auto kind = ed::event_kind::syscall;
        i64 got;
        if (async_signals) {
            ed::interrupt_event packet{};
            got = ed::invoke(ed::make_request(ed::operation::receive_interrupts, identity.binding), &packet);
            if (!got) {
                const auto& base = packet.base;
                if (base.version != 2 || base.size != sizeof(packet) || base.profile != ed::profile_x86_64 ||
                    base.reserved || base.reserved_profile || packet.reserved || packet.reserved_tail ||
                    base.binding != identity.binding || base.target_pid != identity.target ||
                    !base.target_tid || !base.token) {
                    status = 125;
                    break;
                }
                event = base;
                kind = packet.kind;
            }
        } else {
            got = ed::invoke(ed::make_request(ed::operation::receive, identity.binding), &event);
        }
        if (got == static_cast<i64>(ed::result::again)) {
            if (blocking_activity) {
                auto wait = ed::make_request(ed::operation::wait_activity,identity.binding);
                wait.timeout_ns = next_deadline;
                const auto result = ed::invoke(wait);
                if (result == static_cast<i64>(ed::result::stale)) break;
                if (result == static_cast<i64>(ed::result::timeout)) continue;
                if (result) { status = 125; break; }
            } else sdk::syscall(3);
            continue;
        }
        if (got == static_cast<i64>(ed::result::stale))
            break;
        if (got) {
            status = 125;
            break;
        }
        if (kind != ed::event_kind::syscall) {
            const auto signal = linux_signal_on_interrupt(identity.binding, event, kind, copy);
            if (signal.action != thread_action::consumed || descriptors.backing_failed()) { status = 125; break; }
            continue;
        }
        diagnostic("MWH_SYSCALL ", event.number);
        if (event.number == 271 && event.arguments[3])
            diagnostic("MWH_PWAIT_SIGSETSIZE ", event.arguments[4]);
        if ((event.number == 281 || event.number == 441) && event.arguments[4])
            diagnostic("MWH_PWAIT_SIGSETSIZE ", event.arguments[5]);
        if (event.number == 202) {
            diagnostic("MWH_FUTEX_OP ", event.arguments[1]);
            diagnostic("MWH_FUTEX_ADDRESS ", event.arguments[0]);
            diagnostic("MWH_FUTEX_VALUE ", event.arguments[2]);
        }
        if (event.number == 9)
            diagnostic("MWH_MMAP_FLAGS ", event.arguments[3]);
        auto complete = ed::make_request(ed::operation::complete, identity.binding, event.token);
        const auto handled = linux_thread_call(identity.binding, event, copy);
        if (handled.action == thread_action::fatal || descriptors.backing_failed()) {
            status = 125;
            break;
        }
        if (handled.action == thread_action::consumed)
            continue;
        const i64 result = handled.action == thread_action::reply ? handled.value : dispatch();
        if ((event.number == 3 || event.number == 33 || event.number == 292 ||
             (event.number == 42 && !result) ||
             result == -23 || result == -28) &&
            !notify_linux_pollers(identity.binding)) {
            status = 125;
            break;
        }
        if (result == -4096 || descriptors.backing_failed()) {
            status = 125;
            break;
        }
        diagnostic("MWH_RESULT ", result);
        if (event.number == 56 && result == -11) {
            // A clone refusal can reflect the whole application tree. Sample
            // our own inherited budget without changing the target's errno.
            process_budget_snapshot budget{};
            if (!sdk::query_process_budget(sdk::pid(), budget) && (budget.flags & process_budget_active)) {
                diagnostic("MWH_CLONE_TREE_PROCESSES ", budget.usage.processes);
                diagnostic("MWH_CLONE_TREE_THREADS ", budget.usage.threads);
                diagnostic("MWH_CLONE_TREE_LIMIT ", budget.limits.threads);
            }
        }
        const auto signal = linux_signal_on_reply(identity.binding, event, copy, result);
        if (signal.action == thread_action::consumed)
            continue;
        if (signal.action == thread_action::fatal) {
            status = 125;
            break;
        }
        complete.value = static_cast<u64>(result);
        if (ed::invoke(complete)) {
            status = 125;
            break;
        }
    }
    if (!release_linux_io_waits())
        status = 125;
    if (descriptors.close_all())
        status = 125;
    // The execution domain retires the target PTEs independently. Balance
    // the broker's remaining mapping references after a normal group exit.
    for (u32 i = 0; i < page_count; ++i)
        if (!drop_view(pages[i])) status = 125;
    if (status)
        ed::invoke(ed::make_request(ed::operation::revoke, identity.binding));
    return status;
}
} // namespace xos::mwh
