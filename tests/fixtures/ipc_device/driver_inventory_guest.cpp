// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/device.hpp>

using namespace xos;
namespace {
bool checks() {
    device_pci_entry output{};
    auto* bytes = reinterpret_cast<u8*>(&output);
    for (u32 i = 0; i < sizeof(output); ++i) bytes[i] = 0x5a;
    const auto intact = [&]() {
        for (u32 i = 0; i < sizeof(output); ++i) if (bytes[i] != 0x5a) return false;
        return true;
    };
    if (device::pci_boot_entry(0, output) != device_denied || !intact()) return false;
    device_resource_input input{};
    const device_request valid{1, sizeof(device_request), device_operation::pci_boot_entry, 0,
        0, reinterpret_cast<u64>(&input), sizeof(input), sizeof(output), reinterpret_cast<u64>(&output), 0, 0};
    auto request = valid;
    const auto expect = [&](i64 result) {
        const auto actual = sdk::syscall(sys_device, reinterpret_cast<u64>(&request));
        request = valid;
        return actual == result && intact();
    };
    if (!expect(device_denied)) return false;
    input.index = ~u64{0};
    if (!expect(device_denied)) return false;
    input = {0, 1};
    if (!expect(device_invalid)) return false;
    input = {};
    request.flags = 1;
    if (!expect(device_invalid)) return false;
    request.reserved = 1;
    if (!expect(device_invalid)) return false;
    request.object_token = 1;
    if (!expect(device_invalid)) return false;
    request.deadline_ns = 1;
    if (!expect(device_invalid)) return false;
    request.input_length = 8;
    if (!expect(device_invalid)) return false;
    request.output_length = sizeof(device_output);
    if (!expect(device_invalid)) return false;
    request.output_length = 31;
    if (!expect(device_invalid)) return false;
    ++request.input_address;
    if (!expect(device_invalid)) return false;
    ++request.output_address;
    if (!expect(device_invalid)) return false;
    request.output_address = 0;
    if (!expect(device_fault)) return false;
    request.input_address = 0;
    if (!expect(device_fault)) return false;
    request.operation = static_cast<device_operation>(17);
    if (!expect(device_invalid)) return false;
    device_output old{};
    return device::bootstrap_claim(old) == device_denied && !old.token && !old.address;
}
}
extern "C" int xos_user_main(const startup_info*) {
    if (!checks()) { sdk::print("PCI_INVENTORY_ABI_FAIL\n"); return 1; }
    sdk::print("PCI_INVENTORY_ABI_PASS\n");
    return 0;
}
