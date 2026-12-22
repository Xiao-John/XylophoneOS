// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/abi_types.hpp>
#if XOS_FILES_UNCERTAIN_PROBE
#include <xos/sdk.hpp>
#endif

namespace xos::user::files_resources {

enum class exhaustion : u32 {
    handles,
    descriptions,
    objects,
    identities,
    handle_generation,
    description_references,
    fat_locks,
    anonymous_names,
    count,
};

struct usage {
    u32 sessions;
    u32 handles;
    u32 busiest_session;
    u32 descriptions;
    u32 objects;
};

struct volume_usage {
    bool mounted;
    bool free_known;
    u64 total_bytes;
    u64 free_bytes;
};

// Private service state at one completed sweep. Limits are table capacities
// and are independent of kernel or libc admission.
struct snapshot {
    usage used;
    usage sampled_peak;
    u32 session_limit;
    u32 handles_per_session;
    u32 description_limit;
    u32 object_limit;
    u32 cleanup_pending;
    u32 closing_descriptions;
    u32 pinned_objects;
    u32 staging_active;
    u32 identity_entries;
    u32 identities_issued;
    u32 identity_limit;
    volume_usage volume;
    u64 rejections[static_cast<u32>(exhaustion::count)];
    u64 responses_no_space;
};

#if XOS_FILES_UNCERTAIN_PROBE
// A console write accepts at most 256 bytes. Keep each line indivisible and
// drop it if the buffer or diagnostic transport cannot deliver it.
class line {
public:
    void append(const char* text) {
        for (; *text; ++text) {
            if (size_ == sizeof(data_)) { return; }
            data_[size_++] = *text;
        }
    }

    void append(u64 value) {
        char digits[20];
        u32 next = sizeof(digits);
        do {
            digits[--next] = static_cast<char>('0' + (value % 10));
            value /= 10;
        } while (value != 0);
        for (; next < sizeof(digits); ++next) {
            if (size_ == sizeof(data_)) { return; }
            data_[size_++] = digits[next];
        }
    }

    void append_usage(const usage& value) {
        append(value.sessions); append(",");
        append(value.handles); append(",");
        append(value.busiest_session); append(",");
        append(value.descriptions); append(",");
        append(value.objects);
    }

    void start(const char* kind, u64 sampled_at_ns) {
        size_ = 0;
        append(kind); append(" v=1 t="); append(sampled_at_ns);
    }

    void emit() {
        if (size_ == sizeof(data_)) { return; }
        append("\n");
        (void)sdk::syscall(sys_handle_write, 1, reinterpret_cast<u64>(data_), size_);
    }

private:
    char data_[256];
    u32 size_ = 0;
};

inline void emit(const snapshot& value, u64 sampled_at_ns) {
    line text;
    text.start("F20_FILES_POOLS", sampled_at_ns);
    text.append(" used="); text.append_usage(value.used);
    text.append(" peak="); text.append_usage(value.sampled_peak);
    text.append(" limit=");
    text.append(value.session_limit); text.append(",");
    text.append(value.handles_per_session); text.append(",");
    text.append(value.description_limit); text.append(",");
    text.append(value.object_limit);
    text.append(" cleanup="); text.append(value.cleanup_pending);
    text.append(" staging="); text.append(value.staging_active);
    text.emit();

    text.start("F20_FILES_STORAGE", sampled_at_ns);
    text.append(" identities=");
    text.append(value.identity_entries); text.append(",");
    text.append(value.identities_issued); text.append(",");
    text.append(value.identity_limit);
    text.append(" bytes=");
    if (!value.volume.mounted) {
        text.append("unavailable");
    } else {
        text.append(value.volume.total_bytes); text.append(",");
        if (value.volume.free_known) { text.append(value.volume.free_bytes); }
        else { text.append("unknown"); }
    }
    text.emit();

    text.start("F20_FILES_REJECT", sampled_at_ns);
    text.append(" count=");
    for (u32 index = 0; index < static_cast<u32>(exhaustion::count); ++index) {
        if (index != 0) { text.append(","); }
        text.append(value.rejections[index]);
    }
    text.append(" no_space="); text.append(value.responses_no_space);
    text.emit();
}
#endif

}
