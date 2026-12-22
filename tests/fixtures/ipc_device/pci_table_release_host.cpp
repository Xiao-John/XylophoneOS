// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/memory.hpp>
#include <cassert>
#include <cstdlib>
#include <cstdio>
#include <cstring>

namespace xos {
namespace {
constexpr u64 present = 1, user = 4, huge = 128, address_mask = 0x000ffffffffff000ull;
constexpr u64 first = 0x32ff0000, second = first + page_size;
u64 pml4[512], pdpt[512], pd[512], pt[512];
u32 calls, flushes, releases;
memory_result forced = memory_result::none;
u64 index_of(u64 address, u32 shift) { return (address >> shift) & 511; }
u64 read_cr3() { return 0x1000; }
u64* table(u64 entry) {
    switch (entry & address_mask) {
    case 0x1000: return pml4;
    case 0x2000: return pdpt;
    case 0x3000: return pd;
    case 0x4000: return pt;
    default: std::abort();
    }
}
void flush_tlb() { assert(pd[index_of(first, 21)] == 0); ++flushes; }
void reset() {
    std::memset(pml4, 0, sizeof(pml4)); std::memset(pdpt, 0, sizeof(pdpt));
    std::memset(pd, 0, sizeof(pd)); std::memset(pt, 0, sizeof(pt));
    pml4[0] = 0x2007; pdpt[0] = 0x3003; pd[5] = 0x8003;
    pd[index_of(first, 21)] = 0x4003;
    pt[index_of(first, 12)] = 0xe4000003;
    calls = flushes = releases = 0; forced = memory_result::none;
}
}
memory_result unmap_page_in(u64 space, u64 address, u64* physical) {
    ++calls; assert(space == 0x1000 && physical == nullptr);
    if (forced != memory_result::none) return forced;
    if (!pd[index_of(address, 21)] || !(pt[index_of(address, 12)] & present))
        return memory_result::not_mapped;
    pt[index_of(address, 12)] = 0;
    return memory_result::none;
}
memory_result release_page(u64 physical) {
    assert(physical == 0x4000 && flushes == releases + 1 && pd[index_of(first, 21)] == 0);
    assert(pml4[0] == 0x2007 && pdpt[0] == 0x3003 && pd[5] == 0x8003);
    ++releases; return memory_result::none;
}
namespace arch { [[noreturn]] void halt() { std::abort(); } }

// The runner extracts this complete function from production paging.cpp.
#include "pci_table_release.inc"

void run() {
    reset();
    assert(unmap_pci_device_page(0x31000000) == memory_result::invalid);
    assert(unmap_pci_device_page(0x33000000) == memory_result::invalid);
    assert(unmap_pci_device_page(first + 1) == memory_result::invalid && calls == 0);
    forced = memory_result::not_mapped;
    assert(unmap_pci_device_page(first) == memory_result::not_mapped && releases == 0 && flushes == 0);
    reset(); pt[index_of(second, 12)] = 0xe5000003;
    assert(unmap_pci_device_page(first) == memory_result::none);
    assert(releases == 0 && flushes == 0 && pt[index_of(second, 12)] == 0xe5000003);
    assert(unmap_pci_device_page(second) == memory_result::none && releases == 1 && flushes == 1);
    assert(unmap_pci_device_page(second) == memory_result::not_mapped && releases == 1);
    reset(); pt[511] = u64{1} << 10;
    assert(unmap_pci_device_page(first) == memory_result::none && releases == 0);
    reset();
    assert(unmap_pci_device_page(first) == memory_result::none && releases == 1);
}
}
int main() { xos::run(); std::puts("PCI_TABLE_RELEASE_PASS bounds failed_unmap live_neighbor empty_table flush_before_reuse"); }
