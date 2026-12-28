// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "driver_inventory.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {
using namespace xos;
using namespace xos::driver;
static_assert(sys_device == 112 && u32(device_operation::pci_boot_entry) == 16);
static_assert(sizeof(device_request) == 64 && sizeof(device_resource_input) == 16);
static_assert(sizeof(device_pci_entry) == 32 && alignof(device_pci_entry) == 8);
static_assert(device_pci_entry_limit == 1024);

constexpr device_pci_entry nic{1, 32, 0, 1, 41, 0x1af4, 0x1041, 2, 0, 0, 1};
constexpr device_pci_entry sound{1, 32, 0, 1, 57, 0x1af4, 0x1059, 4, 1, 0, 1};
device_pci_entry entries[device_pci_entry_limit];
u32 available, calls;
i64 missing;

void table(std::initializer_list<device_pci_entry> rows) {
    calls = available = 0;
    missing = device_no_device;
    for (auto row : rows) {
        row.index = available;
        row.count = static_cast<u32>(rows.size());
        entries[available++] = row;
    }
}

void expect_rejection(device_pci_entry bad, i64 result = device_io) {
    auto output = sound;
    entries[0] = bad;
    const i64 error = device::pci_boot_entry(0, output);
    assert(error == result && !std::memcmp(&output, &sound, sizeof(output)));
}

void check_sdk() {
    table({nic});
    device_pci_entry output{};
    assert(!device::pci_boot_entry(0, output) && !std::memcmp(&output, &nic, sizeof(output)));
    auto bad = nic;
    bad.version = 2; expect_rejection(bad);
    bad = nic; bad.size = 31; expect_rejection(bad);
    bad = nic; bad.index = 1; bad.count = 2; expect_rejection(bad);
    bad = nic; bad.count = 0; expect_rejection(bad);
    bad = nic; bad.count = device_pci_entry_limit + 1; expect_rejection(bad);
    bad = nic; bad.instance = 0; expect_rejection(bad);
    bad = nic; bad.instance = 65537; expect_rejection(bad);
    bad = nic; bad.vendor = 0xffff; expect_rejection(bad);
    table({});
    for (auto error : {device_denied, device_invalid, device_no_device, device_fault}) {
        missing = error;
        expect_rejection(nic, error);
    }
}

constexpr auto ignore = [](const device_pci_entry&, match) {};

void expect_incomplete(i64 error) {
    // Ensure a failed second read cannot reuse the previous inventory or its pin.
    inventory result{};
    result.count = 3;
    result.net.add(41, 41);
    result.pcm.add(57, 0);
    assert(enumerate(result, 0, 41, device::pci_boot_entry, ignore) == error);
    assert(!result.count && !result.net.count && !result.pcm.count);
    assert(!result.net.choose(41) && !result.net.choose(0) && !result.pcm.choose(0));
}

void check_enumeration() {
    inventory result{};
    auto alternate = nic;
    alternate.instance = 49;
    alternate.device = 0x1000;
    table({nic, alternate, sound});
    assert(!enumerate(result, 0, 49, device::pci_boot_entry, ignore));
    assert(calls == 3 && result.count == 3 && result.net.count == 2 && result.pcm.count == 1);
    assert(result.net.choose(49) == 49 && !result.net.choose(0) && result.pcm.choose(0) == 57);
    assert(!result.net.choose(57) && !result.net.choose(41)); // Only the pin verified during this scan.
    assert(!enumerate(result, 0, 57, device::pci_boot_entry, ignore) && !result.net.choose(57));

    // A sealed instance takes precedence even if its stale identity looks like a NIC.
    u32 visited = 0;
    const match expected[]{match::bootstrap, match::net, match::pcm};
    assert(!enumerate(result, 41, 41, device::pci_boot_entry,
                      [&](const device_pci_entry& row, match kind) {
                          assert(row.index == visited && kind == expected[visited]);
                          ++visited;
                      }));
    assert(visited == 3 && !result.net.choose(41) && result.net.choose(0) == 49);
    table({nic, sound});
    entries[0].vendor = 0x8086;
    entries[1].subclass = 0;
    assert(!enumerate(result, 0, 0, device::pci_boot_entry, ignore));
    assert(!result.net.count && !result.pcm.count);
    table({nic, sound});
    entries[0].class_code = 4;
    entries[1].device = 0x1041;
    assert(!enumerate(result, 0, 0, device::pci_boot_entry, ignore));
    assert(!result.net.count && !result.pcm.count);

    table({nic, nic}); expect_incomplete(device_io);
    table({sound, nic}); expect_incomplete(device_io);
    table({nic, sound}); entries[1].count = 3; expect_incomplete(device_io);
    table({nic, sound}); entries[1].index = 0; expect_incomplete(device_io);
    table({nic, sound}); available = 1; expect_incomplete(device_no_device);
    missing = device_denied; expect_incomplete(device_denied);
    table({nic}); entries[0].count = 0; expect_incomplete(device_io);
    table({nic}); entries[0].count = device_pci_entry_limit + 1; expect_incomplete(device_io);
    table({}); expect_incomplete(0);
    assert(calls == 1);
    missing = device_io; expect_incomplete(device_io);

    // At the limit there must be no extra out-of-range syscall to detect EOF.
    available = device_pci_entry_limit;
    calls = 0;
    for (u32 index = 0; index < available; ++index) {
        entries[index] = nic;
        entries[index].index = index;
        entries[index].count = available;
        entries[index].instance = index + 1;
    }
    entries[available - 1].instance = 65536;
    assert(!enumerate(result, 0, 65536, device::pci_boot_entry, ignore));
    assert(calls == available && result.count == available && result.net.choose(65536) == 65536);
}
}

namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    assert(number == sys_device && first && !(first & 7) && !second && !third);
    const auto& request = *reinterpret_cast<const device_request*>(first);
    assert(request.version == 1 && request.size == 64 && request.operation == device_operation::pci_boot_entry);
    assert(!request.flags && !request.object_token && !request.deadline_ns && !request.reserved);
    assert(request.input_address && !(request.input_address & 7) && request.input_length == 16);
    assert(request.output_address && !(request.output_address & 7) && request.output_length == 32);
    const auto& input = *reinterpret_cast<const device_resource_input*>(request.input_address);
    auto& output = *reinterpret_cast<device_pci_entry*>(request.output_address);
    assert(!input.reserved);
    ++calls;
    if (input.index >= available) {
        std::memset(&output, 0xa5, sizeof(output)); // The SDK must isolate even a clobbered error reply.
        return missing;
    }
    output = entries[input.index];
    return 0;
}
}

int main() {
    check_sdk();
    check_enumeration();
    std::puts("driver_inventory_host: SDK validation, matching, sealed devices and incomplete snapshots passed");
}
