// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "runtime.hpp"
#include "page_update.hpp"
#include "linux_descriptors.hpp"
#include "linux_display.hpp"
#include "linux_identity.hpp"
#include "linux_processes.hpp"
#include "linux_spawn.hpp"
#include "linux_threads.hpp"
#include <string.h>
#include <xos/interactium_client.hpp>
#include <xos/thread_abi.hpp>
#include <xos/vm.hpp>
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
static mapped_page root_pages[process_max_pages];
static u8 previous_protection[process_max_pages];
struct process_slot {
    u64 binding, target, next_map, heap_end;
    u64 expected_tid, expected_generation;
    u32 pid, page_count, capacity, exit_signal;
    mapped_page* pages;
    bool collected;
    u32 status;

    // The initial launch keeps its existing static ledger. A child reserves
    // the same address capacity but commits only the entries it consumes.
    bool ensure_pages(u32 count) {
        if (count <= capacity) return true;
        if (count > process_max_pages) return false;
        const u64 length = (u64{count} * sizeof(mapped_page) + 4095) & ~u64{4095};
        const u64 used = u64{capacity} * sizeof(mapped_page);
        if (sdk::vm_change(vm_operation::commit, reinterpret_cast<u64>(pages) + used,
                           length - used, vm_protection::read_write)) return false;
        capacity = static_cast<u32>(length / sizeof(mapped_page));
        return true;
    }
};
static process_slot processes[linux_process_limit];
static process_slot* active = processes;
static bool processes_available, images_available, process_views_available;
static linux_spawn_wait spawn_wait;
static bool has_children() {
    for (u32 i = 1; i < linux_process_limit; ++i)
        if (processes[i].pid) return true;
    return false;
}
static void select_process(u32 index) {
    active = &processes[index];
    descriptors.select_process(index);
    select_linux_process(index, !index && has_children());
}
static bool release_ledger(process_slot& slot) {
    if (slot.pages && slot.pages != root_pages &&
        sdk::vm_change(vm_operation::unmap, reinterpret_cast<u64>(slot.pages), sizeof(root_pages)))
        return false;
    slot.pages = nullptr;
    slot.capacity = slot.page_count = 0;
    return true;
}
static i64 copy(u64 address, void *bytes, u64 length, bool write) {
    auto r = ed::make_request(ed::operation::copy, active->binding, event.token);
    r.address = address;
    r.buffer = reinterpret_cast<u64>(bytes);
    r.length = length;
    r.flags = write ? ed::copy_write : 0;
    return ed::invoke(r);
}
static i64 page_action(ed::operation action, u64 address, u64 protection = 0, const void *data = nullptr,
                       u64 length = 0) {
    auto r = ed::make_request(action, active->binding, event.token);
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
    auto request = ed::make_request(action, active->binding, create ? event.token : 0);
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
        for (u32 i = 0; i < active->page_count; ++i) {
            const auto& page = active->pages[i];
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
    for (u32 i = 0; i < active->page_count; ++i)
        if (active->pages[i].address == address)
            return &active->pages[i];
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
    *page = active->pages[--active->page_count];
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
    u64 address = fixed ? hint : active->next_map;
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
    if (additional > process_max_pages - active->page_count ||
        !active->ensure_pages(active->page_count + static_cast<u32>(additional)))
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
            auto request = ed::make_request(ed::operation::page_share, active->binding, event.token);
            request.address = at;
            request.buffer = memory->address(offset + made);
            request.value = protection;
            request.flags = writable ? ed::share_writable : 0;
            if (ed::invoke(request)) break;
            memory->retain_view(writable);
            active->pages[active->page_count++] = {at, description->identity, offset + made, static_cast<u8>(protection),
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
        active->pages[active->page_count++] = {at, description ? description->identity : 0, offset + made,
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
        active->next_map = address + length + 4096;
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
            return active->heap_end;
        if (a[0] < 0x44000000 || a[0] >= 0x47000000)
            return active->heap_end;
        u64 end = (a[0] + 4095) & ~u64{4095}, old = (active->heap_end + 4095) & ~u64{4095}, cursor = old;
        for (; cursor < end; cursor += 4096) {
            if (!active->ensure_pages(active->page_count + 1) || mapped(cursor) ||
                page_action(ed::operation::page_map, cursor, 3))
                break;
            active->pages[active->page_count++] = {cursor, 0, 0, 3, true};
        }
        if (cursor < end) {
            while (cursor > old) {
                cursor -= 4096;
                if (remove_page(cursor))
                    return -4096;
            }
            return active->heap_end;
        }
        for (cursor = end; cursor < old; cursor += 4096)
            if (remove_page(cursor))
                return -4096;
        active->heap_end = a[0];
        return active->heap_end;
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
        return active == processes && identity.display_service ? display.socket(descriptors, fd, static_cast<u32>(a[1]),
                                                     static_cast<u32>(a[2])) : -38;
    case 42:
        return active == processes && identity.display_service ? display.connect(descriptors, fd, a[1], static_cast<u32>(a[2]), copy) : -38;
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
        if (static_cast<u32>(a[0]) && static_cast<u32>(a[0]) != active->pid)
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
// A reservation is handed directly from the controller to this broker. An
// empty reply is a resource refusal. A broken protocol ends this instance.
static i64 reserve_child(process_slot& child) {
    const u64 action = reserve_process;
    if (sdk::syscall(sys_pipe_write, identity.ack_token, reinterpret_cast<u64>(&action),
                     sizeof(action)) != sizeof(action)) return -4096;
    const auto now = sdk::syscall(sys_clock_monotonic);
    if (now < 0 || sdk::syscall(sys_pipe_wait, 0, 0, static_cast<u64>(now) + 5000000000ull)) return -4096;
    process_reservation reply{};
    if (sdk::read(0, &reply, sizeof(reply)) != sizeof(reply)) return -4096;
    if (!reply.binding && !reply.target) return -11;
    if (!reply.binding || !reply.target) return -4096;
    child.binding = reply.binding;
    child.target = reply.target;
    return ed::invoke(ed::make_request(ed::operation::confirm, child.binding)) ? -4096 : 0;
}
static i64 clone_child(process_slot& child, const linux_fork_options& options, u32 pid, u64 view_stack) {
    auto clone = ed::make_request(view_stack ? ed::operation::process_view : ed::operation::process_clone,
                                  active->binding, event.token);
    clone.address = view_stack;
    clone.value = child.binding;
    // The only runnable caller is trapped and all pages are private. Stage
    // glibc's child TID in its TLS word before the snapshot and restore the
    // parent before replying. No operation may interleave the copy batches.
    auto word = ed::make_request(ed::operation::word_atomic, active->binding, event.token);
    word.address = options.child_tid;
    word.flags = ed::word_exchange;
    word.value = pid;
    i64 previous = 0;
    if (options.set_tid) {
        previous = ed::invoke(word);
        if (previous < 0) return previous == static_cast<i64>(ed::result::address) ? -14 : -4096;
    }
    i64 result;
    do {
        result = ed::invoke(clone);
    } while (result == static_cast<i64>(ed::result::again));
    if (options.set_tid) {
        word.flags = ed::word_compare_exchange;
        word.length = pid;
        word.value = static_cast<u64>(previous);
        if (ed::invoke(word) != pid) return -4096;
    }
    if (view_stack && result == static_cast<i64>(ed::result::address)) return -14;
    if (result == static_cast<i64>(ed::result::resources)) return -11;
    if (result == static_cast<i64>(ed::result::state)) return -95;
    return result == static_cast<i64>(child.target) ? 0 : -4096;
}
static i64 fork_process(bool view) {
    if (!processes_available) return -38;
    linux_fork_options options{};
    if (view) {
        if (!process_views_available) return -38;
        if (!spawn_stack_valid(event.arguments[1])) return -22;
        if (spawn_wait.child_pid || has_children()) return -95;
    } else if (const auto error = decode_linux_fork(event.number, event.arguments, options)) return error;
    const auto pid = prepare_linux_process(event, view);
    if (pid < 0) return pid;
    for (u32 i = 0; i < active->page_count; ++i)
        if (active->pages[i].memory_slot) return -95;
    u32 index = 1;
    while (index < linux_process_limit && processes[index].pid) ++index;
    if (index == linux_process_limit) return -11;
    auto& child = processes[index];
    auto result = descriptors.inherit(index);
    if (result) return result;
    const auto ledger = sdk::vm_reserve(0, sizeof(root_pages));
    if (ledger <= 0) result = -12;
    else {
        child.pages = reinterpret_cast<mapped_page*>(ledger);
        if (!child.ensure_pages(active->page_count)) result = -12;
    }
    if (!result) result = reserve_child(child);
    if (!result) result = clone_child(child, options, static_cast<u32>(pid), view ? event.arguments[1] : 0);
    if (result) {
        if (child.binding) {
            const auto revoke = ed::invoke(ed::make_request(ed::operation::revoke, child.binding));
            if (revoke && revoke != static_cast<i64>(ed::result::stale)) result = -4096;
        }
        descriptors.select_process(index);
        if (descriptors.close_all()) result = -4096;
        descriptors.select_process(0);
        if (!release_ledger(child)) result = -4096;
        child = {};
        return result;
    }
    child.pid = static_cast<u32>(pid);
    child.next_map = active->next_map;
    child.heap_end = active->heap_end;
    child.page_count = active->page_count;
    memcpy(child.pages, active->pages, u64{child.page_count} * sizeof(mapped_page));
    inherit_linux_process(index, child.binding, options.clear_tid ? options.child_tid : 0);
    diagnostic("MWH_FORK_PID ", pid);
    return pid;
}
static thread_result create_process() {
    const bool view = spawn_clone(event.number, event.arguments);
    const i64 pid = fork_process(view);
    if (!view || pid <= 0) return {thread_action::reply, pid};
    // The child may already be at its first trap. No child event is
    // dispatched before the sole parent thread enters this indefinite wait.
    auto park = ed::make_request(ed::operation::context_delay, active->binding, event.token);
    park.timeout_ns = ed::deadline_infinite;
    if (ed::invoke(park)) return {thread_action::fatal, 0};
    spawn_wait = {event.target_tid, static_cast<u32>(pid), false};
    diagnostic("MWH_VIEW_BEGIN ", pid);
    return {thread_action::consumed, 0};
}
static bool release_spawn(u32 pid, bool replaced) {
    if (!spawn_wait.holds(pid)) return true;
    auto wake = ed::make_request(ed::operation::context_interrupt, processes[0].binding);
    wake.value = spawn_wait.parent_tid;
    if (ed::invoke(wake)) return false;
    spawn_wait.released = true;
    diagnostic(replaced ? "MWH_VIEW_EXEC " : "MWH_VIEW_EXIT ", pid);
    return true;
}
static bool resume_spawn(ed::event_kind kind) {
    if (kind != ed::event_kind::deadline_wait || !spawn_wait.can_resume(event.target_tid)) return false;
    auto complete = ed::make_request(ed::operation::complete, active->binding, event.token);
    complete.value = spawn_wait.child_pid;
    if (ed::invoke(complete)) return false;
    diagnostic("MWH_VIEW_RESUME ", spawn_wait.child_pid);
    spawn_wait = {};
    return true;
}
// Both first launch and replacement use this exact page layout. Capacity
// must be committed before the irreversible kernel operation. Validation
// and allocation leave the old page ledger intact on every failure.
static i64 prepare_areas(const launch_message& message) {
    if (!message.area_count || message.area_count > 32) return -4096;
    u64 count = 0;
    for (u32 i = 0; i < message.area_count; ++i) {
        const auto& area = message.areas[i];
        if (area.reserved || (area.protection != 1 && area.protection != 3 && area.protection != 5) ||
            area.end <= area.begin || (area.end & 4095) || !valid_range(area.begin, area.end - area.begin))
            return -4096;
        for (u32 j = 0; j < i; ++j)
            if (message.areas[j].begin < area.end && area.begin < message.areas[j].end) return -4096;
        count += (area.end - area.begin) / 4096;
    }
    if (count > process_max_pages - process_stack_pages - 1 || !active->ensure_pages(static_cast<u32>(count)))
        return -12;
    return 0;
}
static void install_areas(const launch_message& message) {
    active->next_map = 0x48000000;
    active->heap_end = 0x44000000;
    active->page_count = 0;
    for (u32 i = 0; i < message.area_count; ++i) {
        const auto& area = message.areas[i];
        for (u64 address = area.begin; address < area.end; address += 4096)
            active->pages[active->page_count++] = {address, 0, 0, static_cast<u8>(area.protection), false};
    }
}
static bool send_bytes(const void* value, u32 count) {
    auto* bytes = static_cast<const u8*>(value);
    while (count) {
        const auto size = count > process_pipe_bytes ? process_pipe_bytes : count;
        if (sdk::syscall(sys_pipe_wait, identity.ack_token, size, event.deadline_ns) ||
            sdk::syscall(sys_pipe_write, identity.ack_token | pipe_write_atomic_flag,
                         reinterpret_cast<u64>(bytes), size) != size) return false;
        bytes += size;
        count -= size;
    }
    return true;
}
static thread_result replace_image() {
    constexpr thread_result failed{thread_action::fatal, 0};
    if (!images_available) return {thread_action::reply, -38};
    if (!linux_can_replace(event)) return {thread_action::reply, -95};
    image_arguments arguments;
    if (const auto error = arguments.capture(event.arguments, copy)) return {thread_action::reply, error};
    const u64 action = reserve_image;
    image_reply reply{};
    if (!send_bytes(&action, sizeof(action)) || !send_bytes(&arguments.header, sizeof(arguments.header)) ||
        !send_bytes(arguments.data, arguments.header.bytes) ||
        sdk::syscall(sys_pipe_wait, 0, 0, event.deadline_ns) ||
        sdk::read(0, &reply, sizeof(reply)) != sizeof(reply)) return failed;
    const auto& image = reply.image;
    if (reply.error) {
        if (reply.error >= 0 || reply.error <= -4096 || image.binding || image.target) return failed;
        return {thread_action::reply, reply.error};
    }
    if (!image.binding || !image.target || image.binding == active->binding || image.target == active->target ||
        image.ack_token || image.display_service) return failed;
    auto abort = [&](i64 error) -> thread_result {
        const auto result = ed::invoke(ed::make_request(ed::operation::revoke, image.binding));
        if (result || error == -4096) return failed;
        return {thread_action::reply, error};
    };
    if (ed::invoke(ed::make_request(ed::operation::confirm, image.binding))) return abort(-4096);
    if (const auto error = prepare_areas(image)) return abort(error);
    auto request = ed::make_request(ed::operation::process_replace, active->binding, event.token);
    request.buffer = reinterpret_cast<u64>(&reply.entry);
    request.length = sizeof(reply.entry);
    request.value = image.binding;
    if (const auto result = ed::invoke(request)) {
        if (result == static_cast<i64>(ed::result::resources)) return abort(-12);
        if (result == static_cast<i64>(ed::result::state)) return abort(-95);
        return abort(-4096);
    }
    // The old token is consumed. No copy, syscall reply or signal frame
    // may address the former image. Dispatch is serialized until the new
    // ledger, Linux dispositions and surviving descriptors are ready.
    active->expected_tid = event.target_tid;
    active->expected_generation = event.image_generation + 1;
    for (u32 i = 0; i < active->page_count; ++i)
        if (!drop_view(active->pages[i])) return failed;
    install_areas(image);
    const auto closed = descriptors.close_on_exec();
    if (closed == -4096) return failed;
    if (closed) diagnostic("MWH_EXEC_CLOSE_ERROR ", closed);
    linux_image_replaced();
    diagnostic("MWH_EXEC_PID ", active->pid);
    diagnostic("MWH_EXEC_GENERATION ", static_cast<i64>(active->expected_generation));
    if (!release_spawn(active->pid, true)) return failed;
    return {thread_action::consumed, 0};
}
static bool release_process(u32 index) {
    select_process(index);
    bool ok = release_linux_io_waits();
    if (descriptors.close_all()) ok = false;
    for (u32 i = 0; i < active->page_count; ++i)
        if (!drop_view(active->pages[i])) ok = false;
    if (!release_ledger(*active)) ok = false;
    active->exit_signal = linux_exit_signal();
    active->binding = 0;
    return ok;
}
struct pending_wait {
    linux_wait_options options;
    u64 tid;
    bool interrupted;
};
static pending_wait waiting;
static thread_result wait_process() {
    linux_wait_options options{};
    const auto error = decode_linux_wait(event.arguments, options);
    if (error) return {thread_action::reply, error};
    if (active != processes) return {thread_action::reply, -10};
    bool found = false;
    for (u32 i = 1; i < linux_process_limit; ++i) {
        auto& child = processes[i];
        if (!options.matches(child.pid)) continue;
        found = true;
        if (!child.collected) {
            alignas(8) process_status status{};
            auto request = ed::make_request(ed::operation::process_wait, active->binding, event.token);
            request.target_pid = child.target;
            request.buffer = reinterpret_cast<u64>(&status);
            request.length = sizeof(status);
            const auto got = ed::invoke(request);
            if (got == static_cast<i64>(ed::result::again)) continue;
            if (got || status.pid != child.target) return {thread_action::fatal, -5};
            if (child.binding) {
                if (!release_process(i)) return {thread_action::fatal, -5};
                select_process(0);
            }
            child.status = linux_wait_status(status, child.exit_signal);
            child.collected = true;
        }
        // A failed Linux copyout leaves a waitable zombie, even after the
        // native completion and its CPU accounting have been consumed.
        if (options.address && copy(options.address, &child.status, sizeof(child.status), true) != sizeof(child.status))
            return {thread_action::reply, -14};
        const auto pid = child.pid;
        child = {};
        diagnostic("MWH_WAIT_PID ", pid);
        return {thread_action::reply, pid};
    }
    if (!found || options.nohang) return {thread_action::reply, found ? 0 : -10};
    auto park = ed::make_request(ed::operation::context_delay, active->binding, event.token);
    park.timeout_ns = ed::deadline_infinite;
    if (ed::invoke(park)) return {thread_action::fatal, -5};
    waiting = {options, event.target_tid, false};
    diagnostic("MWH_WAIT_PARK ", options.selector);
    return {thread_action::consumed, 0};
}
static bool wake_waiter() {
    if (!waiting.tid || waiting.interrupted) return true;
    for (u32 i = 1; i < linux_process_limit; ++i) {
        const auto& child = processes[i];
        if (child.binding || !waiting.options.matches(child.pid)) continue;
        auto wake = ed::make_request(ed::operation::context_interrupt, processes[0].binding);
        wake.value = waiting.tid;
        if (ed::invoke(wake)) return false;
        waiting.interrupted = true;
        break;
    }
    return true;
}
static bool retry_wait(ed::event_kind kind) {
    // op37 requires a fresh syscall token. A parked wait has no watchdog.
    // Re-enter the original SYSCALL with its original registers, as in the
    // signal restart path, only after a matching child has retired.
    if (kind != ed::event_kind::deadline_wait || !waiting.interrupted || event.target_tid != waiting.tid)
        return false;
    ed::frame_state state{};
    auto request = ed::make_request(ed::operation::context_snapshot, active->binding, event.token);
    request.buffer = reinterpret_cast<u64>(&state);
    request.length = sizeof(state);
    if (ed::invoke(request) || state.rax != 61 || state.instruction < process_user_begin + 2) return false;
    state.instruction -= 2;
    request.action = ed::operation::context_restore;
    if (ed::invoke(request)) return false;
    waiting = {};
    return true;
}
static bool service_syscall() {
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
    auto complete = ed::make_request(ed::operation::complete, active->binding, event.token);
    auto handled = linux_thread_call(active->binding, event, copy, spawn_wait.holds(active->pid));
    if (handled.action == thread_action::unhandled) {
        if (event.number == 56 || event.number == 57)
            handled = create_process();
        else if (event.number == 59) handled = replace_image();
        else if (event.number == 61) handled = wait_process();
    }
    if (handled.action == thread_action::fatal || descriptors.backing_failed()) {
        return false;
    }
    if (handled.action == thread_action::consumed)
        return true;
    const i64 result = handled.action == thread_action::reply ? handled.value : dispatch();
    if ((event.number == 3 || event.number == 33 || event.number == 292 ||
         (event.number == 42 && !result) ||
         result == -23 || result == -28) &&
        !notify_linux_pollers(active->binding)) {
        return false;
    }
    if (result == -4096 || descriptors.backing_failed()) {
        return false;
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
    const auto signal = linux_signal_on_reply(active->binding, event, copy, result);
    if (signal.action == thread_action::consumed)
        return true;
    if (signal.action == thread_action::fatal) {
        return false;
    }
    complete.value = static_cast<u64>(result);
    return ed::invoke(complete) == 0;
}
enum class step { idle, progress, retired, failed };
static step service_process(bool async_signals, u64& deadline) {
    u64 next = ed::deadline_infinite;
    if (!service_linux_deadlines(active->binding, next)) return step::failed;
    if (next < deadline) deadline = next;
    if (active == processes && display.active()) {
        if (!display.service(active->binding, notify_linux_display)) return step::failed;
        // Interactium input is independent of execution-domain events.
        if (display.active()) {
            const auto now = sdk::syscall(sys_clock_monotonic);
            if (now < 0) return step::failed;
            const auto sample = static_cast<u64>(now) + 10000000;
            if (sample < deadline) deadline = sample;
        }
    }
    auto kind = ed::event_kind::syscall;
    i64 got;
    if (async_signals) {
        ed::interrupt_event packet{};
        got = ed::invoke(ed::make_request(ed::operation::receive_interrupts, active->binding), &packet);
        if (!got) {
            const auto& base = packet.base;
            if (base.version != 2 || base.size != sizeof(packet) || base.profile != ed::profile_x86_64 ||
                base.reserved || base.reserved_profile || packet.reserved || packet.reserved_tail ||
                base.binding != active->binding || base.target_pid != active->target ||
                !base.target_tid || !base.token) return step::failed;
            event = base;
            kind = packet.kind;
        }
    } else {
        got = ed::invoke(ed::make_request(ed::operation::receive, active->binding), &event);
    }
    if (got == static_cast<i64>(ed::result::again)) return step::idle;
    if (got == static_cast<i64>(ed::result::stale)) return step::retired;
    if (got) return step::failed;
    if (active->expected_generation) {
        if (event.target_tid != active->expected_tid || event.image_generation != active->expected_generation)
            return step::failed;
        diagnostic("MWH_EXEC_RESUMED ", static_cast<i64>(event.image_generation));
        active->expected_tid = active->expected_generation = 0;
    }
    if (kind == ed::event_kind::syscall) return service_syscall() ? step::progress : step::failed;
    if (active == processes && spawn_wait.child_pid) return resume_spawn(kind) ? step::progress : step::failed;
    if (active == processes && waiting.tid) return retry_wait(kind) ? step::progress : step::failed;
    const auto signal = linux_signal_on_interrupt(active->binding, event, kind, copy);
    return signal.action == thread_action::consumed && !descriptors.backing_failed() ? step::progress : step::failed;
}
static bool service_peers(u32 origin) {
    // Readiness changes include a last close on process exit. A waiter
    // rechecks its own FD generation and pinned description after capture.
    for (u32 index = 0; index < linux_process_limit; ++index) {
        if (index == origin || !processes[index].binding) continue;
        select_process(index);
        if (!notify_linux_pollers(active->binding, 0, true)) return false;
    }
    return true;
}
static bool wait_for_activity(bool blocking, u64 deadline) {
    if (!blocking) { sdk::yield(); return true; }
    auto wait = ed::make_request(ed::operation::wait_activity, processes[0].binding);
    // The native activity wait watches one binding. During a multi-process
    // launch sample the others at a bounded interval without busy-waiting.
    for (u32 i = 1; i < linux_process_limit; ++i) {
        if (!processes[i].binding) continue;
        const auto now = sdk::syscall(sys_clock_monotonic);
        if (now < 0) return false;
        const auto sample = static_cast<u64>(now) + 1000000;
        if (sample < deadline) deadline = sample;
        if (waiting.tid && waiting.options.matches(processes[i].pid)) wait.binding = processes[i].binding;
        break;
    }
    wait.timeout_ns = deadline;
    const auto result = ed::invoke(wait);
    return !result || result == static_cast<i64>(ed::result::stale) ||
           result == static_cast<i64>(ed::result::timeout);
}
int broker_main() {
    if (!files.init())
        return 125;
    descriptors.init(close_file);
    const u64 handshake_deadline = static_cast<u64>(sdk::syscall(sys_clock_monotonic)) + 5000000000ull;
    while (sdk::read(0, &identity, sizeof(identity)) != sizeof(identity)) {
        if (static_cast<u64>(sdk::syscall(sys_clock_monotonic)) >= handshake_deadline)
            return 125;
        sdk::syscall(3);
    }
    if (ed::invoke(ed::make_request(ed::operation::confirm, identity.binding)))
        return 125;
    active->binding = identity.binding;
    active->target = identity.target;
    active->pid = 1;
    active->pages = root_pages;
    active->capacity = process_max_pages;
    if (prepare_areas(identity)) return 125;
    install_areas(identity);
    interactium::client desktop;
    if (identity.display_service) x11_bridge::bind(desktop, identity.display_service);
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
    const bool deadlines = async_signals && ed::available_deadlines(deadline_info);
    configure_linux_signal_frames(signal_frames, async_signals, deadlines);
    ed::information_processes process_info{};
    processes_available = deadlines && ed::available_processes(process_info);
    ed::information_images image_info{};
    images_available = processes_available && ed::available_images(image_info);
    ed::information_process_views view_info{};
    process_views_available = images_available && ed::available_process_views(view_info);
    ed::information_updates update_info{};
    configure_linux_word_updates(blocking_activity && ed::available_updates(update_info));
    ed::information_shared_pages page_info{};
    shared_pages_available = ed::available_shared_pages(page_info);
    configure_linux_descriptors(&descriptors);
    bool done = false;
    while (!done && !status) {
        bool progress = false;
        u64 deadline = ed::deadline_infinite;
        for (u32 i = 0; i < linux_process_limit; ++i) {
            if (!processes[i].binding) continue;
            select_process(i);
            const auto result = service_process(async_signals, deadline);
            if (result == step::idle) continue;
            if (result == step::failed) {
                diagnostic("MWH_BROKER_FAILED_PID ", processes[i].pid);
                status = 125;
                break;
            }
            if (result == step::retired) {
                if (!i) { done = true; break; }
                if (!release_process(i) || !release_spawn(processes[i].pid, false)) { status = 125; break; }
            }
            progress = true;
            if (!service_peers(i)) { status = 125; break; }
        }
        if (done || status) break;
        if (!wake_waiter() || (!progress && !wait_for_activity(blocking_activity, deadline))) status = 125;
    }
    // The initial PID owns this namespace. Revoke any unjoined descendants
    // before closing the last shared description or the launcher channel.
    for (u32 i = 1; i < linux_process_limit; ++i) {
        if (!processes[i].binding) continue;
        const auto result = ed::invoke(ed::make_request(ed::operation::revoke, processes[i].binding));
        if (result && result != static_cast<i64>(ed::result::stale)) status = 125;
        if (!release_process(i)) status = 125;
    }
    if (status) ed::invoke(ed::make_request(ed::operation::revoke, identity.binding));
    if (!release_process(0)) status = 125;
    return status;
}
} // namespace xos::mwh
