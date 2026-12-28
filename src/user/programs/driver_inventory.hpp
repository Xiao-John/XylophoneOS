// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/device.hpp>

namespace xos::driver {

enum class match : u8 { none, bootstrap, net, pcm };

// A matching identity is only a candidate. The grant backend checks current
// resource ownership, and the chosen driver must validate its capabilities.
inline match classify(const device_pci_entry& entry, u64 sealed_disk) {
    if (entry.instance == sealed_disk) return match::bootstrap;
    if (entry.vendor != 0x1af4) return match::none;
    if ((entry.device == 0x1041 || entry.device == 0x1000) &&
        entry.class_code == 2 && entry.subclass == 0) return match::net;
    if (entry.device == 0x1059 && entry.class_code == 4 && entry.subclass == 1)
        return match::pcm;
    return match::none;
}

struct candidates {
    u32 count = 0;
    u64 single = 0;
    u64 pinned = 0;

    void add(u64 instance, u64 pin) {
        single = ++count == 1 ? instance : 0;
        if (pin && instance == pin) pinned = instance;
    }
    u64 choose(u64 pin) const { return pin ? (pinned == pin ? pin : 0) : single; }
};

struct inventory {
    candidates net{}, pcm{};
    u32 count = 0;
};

// Stream the bounded table. Never act on a prefix, even if it contained a
// single match: a second matching function may occur in the missing suffix.
template<typename read_entry, typename visit_entry>
inline i64 enumerate(inventory& out, u64 sealed_disk, u64 network_pin, read_entry read, visit_entry visit) {
    out = {};
    inventory pending{};
    u64 previous = 0;
    for (u32 index = 0; ; ++index) {
        device_pci_entry entry{};
        const i64 result = read(index, entry);
        if (result == device_no_device && !index) return 0;
        if (result) return result;
        if (!index) pending.count = entry.count;
        if (!pending.count || pending.count > device_pci_entry_limit ||
            entry.count != pending.count || entry.index != index || entry.instance <= previous ||
            entry.instance > 65536) return device_io;
        previous = entry.instance;
        const auto kind = classify(entry, sealed_disk);
        if (kind == match::net) pending.net.add(entry.instance, network_pin);
        if (kind == match::pcm) pending.pcm.add(entry.instance, 0);
        visit(entry, kind);
        if (index + 1 == pending.count) break;
    }
    out = pending;
    return 0;
}
} // namespace xos::driver
