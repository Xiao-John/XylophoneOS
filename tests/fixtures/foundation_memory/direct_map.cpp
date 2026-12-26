// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "src/kernel/arch/x86_64/direct_map.hpp"
#include <cassert>
#include <cstdio>
using namespace xos;
static arch::direct_map_tables tables;
static u64 physical(const void* p) { return reinterpret_cast<u64>(p)-reinterpret_cast<u64>(&tables)+0x100000; }
static const u64* pointer(u64 entry) {
    return reinterpret_cast<const u64*>(reinterpret_cast<const u8*>(&tables)+(entry&0x000ffffffffff000ull)-0x100000);
}
static u64 leaf(u64 address) {
    const auto e3=tables.pdpt[address>>30]; if(!(e3&1))return 0;
    assert(!(e3&4) && (e3>>63));
    const auto e2=pointer(e3)[(address>>21)&511]; if(!(e2&1))return 0;
    assert(!(e2&4) && (e2>>63));
    return (e2&128) ? e2 : pointer(e2)[(address>>12)&511];
}
int main() {
    const memory_region regions[]={{0,0x9f001,memory_kind::usable,1},
        {0x9f001,0x60fff,memory_kind::reserved,1},
        {0x100000,0x700000,memory_kind::usable,1},
        {1ull<<32,6ull<<20,memory_kind::usable,1},
        {(1ull<<32)+(6ull<<20),2ull<<20,memory_kind::acpi_nvs,1},
        {max_managed_phys-page_size,2*page_size,memory_kind::usable,1}};
    assert(tables.build(regions,6,max_managed_phys,physical,0x100000,0x300000));
    assert(leaf(0x9e000)&1); assert(!leaf(0x9f000)); assert(!leaf(0xa0000));
    assert(leaf(0x100000)&1); assert(!(leaf(0x100000)&2));
    assert(!(leaf(0x2ff000)&2)); assert(leaf(0x300000)&2); assert(leaf(0x400000)&128);
    assert(!leaf(0x800000)); assert(leaf(1ull<<32)&128);
    assert(!leaf((1ull<<32)+(6ull<<20)));
    assert(leaf(max_managed_phys-page_size)&1);
    for(u64 a=0;a<max_managed_phys;a+=page_size) if(auto e=leaf(a)) assert(!(e&4) && (e>>63));
    assert(tables.edge_count<=6);
    assert(tables.build(regions,6,1ull<<32,physical)); assert(!leaf(1ull<<32));
    const memory_region overlap[]={{0x100000,0x200000,memory_kind::usable,1},{0x200000,0x100000,memory_kind::usable,1}};
    assert(!tables.build(overlap,2,max_managed_phys,physical));
    std::puts("PASS direct map: RAM-only leaves, exact holes, NX/supervisor, >4 GiB and CPU clipping");
}
