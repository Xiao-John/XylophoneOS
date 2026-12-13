// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/abi_types.hpp>

namespace xos::mwh {

// A console handle is the original native stream number, independent of the
// descriptor currently used by the Linux program. Files handles are held once
// per open description. All its aliases use the same read_at cursor.
struct linux_description {
    u32 handle, size, identity, flags, references;
    u64 offset;
    bool console;
};

class linux_descriptors {
public:
    static constexpr u32 limit = 256;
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
            slots_[fd] = {&descriptions_[fd], 1, false};
        }
    }

    linux_description* get(u32 fd) const {
        return fd < limit ? slots_[fd].description : nullptr;
    }
    u64 generation(u32 fd) const {
        return get(fd) ? slots_[fd].generation : 0;
    }

    // Check the table before asking Files to pin a new object. The broker
    // serializes calls. A failed installation leaves the handle with its caller.
    i64 check_open(u32 flags) const {
        if (flags & ~(open_cloexec | nonblock | largefile))
            return -30;
        if (!close_file_)
            return -5;
        if (!next_identity_)
            return -75;
        return vacant(0);
    }
    i64 open(u32 handle, u32 size, u32 flags) {
        const auto fd = check_open(flags);
        if (fd < 0)
            return fd;
        for (auto& description : descriptions_) {
            if (description.references)
                continue;
            description = {handle, size, next_identity_++, largefile | (flags & nonblock), 1, 0, false};
            auto& entry = slots_[static_cast<u32>(fd)];
            entry = {&description, entry.generation + 1, (flags & open_cloexec) != 0};
            return fd;
        }
        return -23;
    }

    i64 close(u32 fd) {
        auto* description = get(fd);
        if (!description)
            return -9;
        slots_[fd].description = nullptr;
        slots_[fd].cloexec = false;
        return release(*description);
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
        return first_error;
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
        auto& entry = slots_[target];
        if (entry.generation == ~u64{0})
            return -75;
        // Retain before replacing, including when target already aliases
        // source. Linux dup2/dup3 discard close errors from the old target.
        auto* previous = entry.description;
        ++source->references;
        entry = {source, entry.generation + 1, (flags & open_cloexec) != 0};
        if (previous)
            (void)release(*previous);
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
            return slots_[fd].cloexec ? 1 : 0;
        case 2: // F_SETFD
            slots_[fd].cloexec = (value & 1) != 0;
            return 0;
        case 3: // F_GETFL
            return description->flags;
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
        if (description->console)
            return -29;
        if (origin > 2)
            return -22;
        const i64 base = origin == 0 ? 0 : origin == 1 ? static_cast<i64>(description->offset)
                                                       : static_cast<i64>(description->size);
        if (delta < -base || delta > 0xffffffffLL - base)
            return -22;
        description->offset = static_cast<u64>(base + delta);
        return base + delta;
    }

private:
    static constexpr u32 open_cloexec = 0x80000, nonblock = 0x800, largefile = 0x8000;
    struct slot {
        linux_description* description;
        u64 generation;
        bool cloexec;
    };
    slot slots_[limit]{};
    linux_description descriptions_[limit]{};
    close_function close_file_ = nullptr;
    u32 next_identity_ = 0;

    i64 vacant(u32 first) const {
        for (u32 fd = first; fd < limit; ++fd)
            if (!slots_[fd].description && slots_[fd].generation != ~u64{0})
                return fd;
        return -24;
    }
    i64 release(linux_description& description) {
        if (--description.references)
            return 0;
        const auto handle = description.handle;
        const bool console = description.console;
        description = {};
        return console ? 0 : close_file_(handle);
    }
};
}
