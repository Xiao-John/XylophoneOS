// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Included inside xos::pci after defining the platform's ECAM base and
// host identity. Both single-CPU platforms expose only the root bus.
namespace {
u64 config(function f, u16 offset) {
    return arch::translation::direct + ecam + (u64{f.slot} << 15) + (u64{f.number} << 12) + offset;
}
}
#include "pci_resources.inc"

u32 read32(function f, u16 offset) {
    if (f.bus || f.slot > 31 || f.number > 7 || offset > 252) return ~u32{0};
    return *reinterpret_cast<volatile u32*>(config(f, offset & 0xfc));
}
u16 read16(function f, u16 offset) {
    return static_cast<u16>(read32(f, offset) >> ((offset & 2) * 8));
}
void write32(function f, u16 offset, u32 value) {
    if (f.bus || f.slot > 31 || f.number > 7 || offset > 252 || (offset & 3)) return;
    *reinterpret_cast<volatile u32*>(config(f, offset)) = value;
    arch::device_barrier();
}
void write16(function f, u16 offset, u16 value) {
    if (f.bus || f.slot > 31 || f.number > 7 || offset > 254 || (offset & 1)) return;
    *reinterpret_cast<volatile u16*>(config(f, offset)) = value;
    arch::device_barrier();
}
