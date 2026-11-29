// SPDX-License-Identifier: Apache-2.0
#include <xos/memory.hpp>
#include <cassert>
#include <cstdio>
#include <sys/mman.h>
#include <vector>
using namespace xos;
namespace { unsigned char* window; u64 test_limit = max_managed_phys; }
namespace xos {
u64 supported_physical_address_limit() { return test_limit; }
void* physical_pointer(u64 address) { assert(address < test_limit); return window + address; }
u64 physical_address(const void* pointer) { return static_cast<const unsigned char*>(pointer) - window; }
}
static boot_info info() {
    boot_info b{}; b.reserved_low_end=0x100000; b.kernel_start=0x100000; b.kernel_end=0x180000;
    return b;
}
static void init(boot_info b, const std::vector<memory_region>& regions) {
    b.region_count=static_cast<u32>(regions.size()); memory_init(b,regions.data());
}
static memory_region ram(u64 begin,u64 bytes) { return {begin,bytes,memory_kind::usable,1}; }
int main() {
    window=static_cast<unsigned char*>(mmap(nullptr,max_managed_phys,PROT_READ|PROT_WRITE,
        MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE,-1,0)); assert(window!=MAP_FAILED);
    auto b=info();
    // A high bank consumes metadata for its pages, not the 4 GiB hole below it.
    init(b,{ram(0,4ull<<20), {4ull<<20,(1ull<<32)-(4ull<<20),memory_kind::reserved,1},
            ram(1ull<<32,8ull<<20),ram(max_managed_phys,4ull<<20)});
    auto before=memory_status(); assert(before.total_pages==11*256);
    assert(before.high_address==(1ull<<32)+(8ull<<20)); assert(before.metadata_bytes<4*page_size);
    assert(before.managed_bytes==11ull<<20); assert(before.usable_bytes==16ull<<20);
    assert(physical_range_overlaps_ram((4ull<<20)-page_size,2*page_size));
    assert(!physical_range_overlaps_ram(8ull<<20,page_size));
    assert(physical_range_overlaps_ram(~u64{0}-4,8));
    std::vector<u64> owned; bool high=false; u64 physical=0;
    while(allocate_user_page(&physical)==memory_result::none) {
        assert(physical>=0x180000 && (physical<4ull<<20 || physical>=1ull<<32));
        assert(*static_cast<u64*>(physical_pointer(physical))==0);
        *static_cast<u64*>(physical_pointer(physical))=physical;
        high=high || physical>=1ull<<32; owned.push_back(physical);
    }
    assert(high && owned.size()==before.free_pages);
    for(auto address:owned) {
        assert(*static_cast<u64*>(physical_pointer(address))==address);
        assert(retain_user_page(address)==memory_result::none && user_page_references(address)==2);
        assert(release_page(address)==memory_result::invalid);
        assert(release_user_page(address)==memory_result::none);
        assert(release_user_page(address)==memory_result::none);
        assert(release_user_page(address)==memory_result::invalid);
    }
    assert(memory_status().free_pages==before.free_pages && !user_pages_status().references);
    assert(release_page(8ull<<20)==memory_result::invalid);
    assert(release_page(b.kernel_start)==memory_result::invalid);
    // Atomic contiguous failure injection; a DMA32 block never comes from high RAM.
    u64 block=99; memory_self_test_fail_after(3);
    assert(allocate_kernel_pages(4,&block)==memory_result::out_of_memory && block==99);
    assert(memory_status().free_pages==before.free_pages);
    memory_self_test_fail_after(-1);
    assert(allocate_kernel_pages(4,&block)==memory_result::none);
    assert(release_kernel_pages(block-1,4)==memory_result::invalid);
    assert(memory_status().free_pages==before.free_pages-4);
    assert(release_kernel_pages(block,4)==memory_result::none);
    assert(release_kernel_pages(block,4)==memory_result::invalid);
    assert(allocate_contiguous_user_pages(4,16384,&block)==memory_result::none && block<1ull<<32 && !(block%16384));
    assert(release_kernel_pages(block,4)==memory_result::invalid);
    for(u32 i=0;i<4;++i) assert(release_user_page(block+i*page_size)==memory_result::none);
    // No low RAM is required for data pages; firmware order and partial pages
    // do not alter ownership. DMA32 exhaustion must leave high RAM untouched.
    b.kernel_start=1ull<<32; b.kernel_end=b.kernel_start+page_size;
    init(b,{ram((1ull<<32)+0x20001,0x1ffff),ram(1ull<<32,0x10000)});
    before=memory_status(); assert(before.total_pages==47);
    assert(allocate_contiguous_user_pages(1,page_size,&block)==memory_result::out_of_memory);
    assert(memory_status().free_pages==before.free_pages);
    assert(allocate_kernel_pages(2,&block)==memory_result::none && block>=1ull<<32);
    assert(release_kernel_pages(block,2)==memory_result::none);
    // CPU/profile clipping, overflowing/overlapping firmware input and metadata
    // exhaustion fail closed without publishing allocatable pages.
    test_limit=1ull<<32; init(info(),{ram(0,4ull<<20),ram(1ull<<32,4ull<<20)});
    assert(memory_status().high_address==4ull<<20);
    init(info(),{ram(0,4ull<<20),ram(2ull<<20,4ull<<20)});
    assert(allocate_page(&physical)==memory_result::out_of_memory);
    init(info(),{ram(~u64{0}-100,200)}); assert(!memory_status().free_pages);
    b=info();b.kernel_end=0x101000;init(b,{ram(0x100000,page_size)});
    assert(!memory_status().free_pages);
    munmap(window,max_managed_phys);
    std::puts("PASS physical RAM: sparse high banks, holes, metadata, references, DMA32, rollback, limits");
}
