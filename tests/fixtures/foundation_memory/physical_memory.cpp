// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/memory.hpp>
#include <cassert>
#include <cstdio>
#include <sys/mman.h>
#include <vector>
using namespace xos;
namespace { unsigned char* window; u64 test_limit = max_managed_phys; u64 physical_accesses; }
namespace xos {
u64 supported_physical_address_limit() { return test_limit; }
void* physical_pointer(u64 address) {
    assert(address < test_limit);
    ++physical_accesses;
    return window + address;
}
u64 physical_address(const void* pointer) { return static_cast<u64>(static_cast<const unsigned char*>(pointer) - window); }
}
static boot_info info() {
    boot_info b{}; b.reserved_low_end=0x100000; b.kernel_start=0x100000; b.kernel_end=0x180000;
    return b;
}
static void init(boot_info b, const std::vector<memory_region>& regions) {
    b.region_count=static_cast<u32>(regions.size()); memory_init(b,regions.data());
}
static memory_region ram(u64 begin,u64 bytes) { return {begin,bytes,memory_kind::usable,1}; }

static void check_page_accounting() {
    // The two payload bytes straddle the final kernel page and the next page.
    auto b = info();
    boot_payload_descriptor payload{0, b.kernel_end - 1, 2};
    b.reserved = reinterpret_cast<u64>(&payload);
    physical_accesses = 0;
    init(b, {ram(0, 1ull << 30)});
    const u64 init_accesses = physical_accesses;
    const auto before = memory_status();
    assert(before.total_pages == 261888 && before.metadata_bytes == 272 * page_size);
    assert(before.reserved_pages == 128 + 1 + 272);
    assert(before.free_pages == before.total_pages - before.reserved_pages);
    const u64 first = b.kernel_end + page_size + before.metadata_bytes;
    auto check_counts = [&](u32 allocated, u32 references) {
        const auto stats = memory_status();
        const auto users = user_pages_status();
        assert(stats.allocated_pages == allocated && stats.free_pages == before.free_pages - allocated);
        assert(stats.reserved_pages == before.reserved_pages);
        assert(users.unique_pages == (references ? 1u : 0u) && users.references == references);
        assert(user_page_references(first) == references);
    };
    check_counts(0, 0);
    u64 page = 0;
    assert(allocate_page(&page) == memory_result::none && page == first);
    assert(retain_user_page(page) == memory_result::invalid);
    assert(release_user_page(page) == memory_result::invalid);
    check_counts(1, 0);
    auto* data = static_cast<u8*>(physical_pointer(page));
    for (u64 i = 0; i < page_size; ++i) data[i] = 0xff;
    assert(release_page(page) == memory_result::none);
    memory_self_test_fail_after(0);
    page = 99;
    assert(allocate_user_page(&page) == memory_result::out_of_memory && page == 99);
    check_counts(0, 0);
    memory_self_test_fail_after(-1);

    // The allocation hint now points at the dirty page, so exactly one bitmap
    // word suffices for the search. Count only the allocator's pointer lookups.
    physical_accesses = 0;
    assert(allocate_user_page(&page) == memory_result::none && page == first);
    const u64 allocation = physical_accesses;
    for (u64 i = 0; i < page_size; ++i) assert(data[i] == 0);
    assert(release_page(page) == memory_result::invalid);
    assert(retain_user_page(page + 1) == memory_result::invalid);
    assert(release_user_page(0) == memory_result::invalid);
    check_counts(1, 1);
    physical_accesses = 0;
    assert(retain_user_page(page) == memory_result::none);
    const u64 retain = physical_accesses;
    check_counts(1, 2);
    physical_accesses = 0;
    assert(release_user_page(page) == memory_result::none);
    const u64 drop = physical_accesses;
    check_counts(1, 1);
    physical_accesses = 0;
    assert(release_user_page(page) == memory_result::none);
    const u64 last_drop = physical_accesses;
    assert(release_user_page(page) == memory_result::invalid);
    assert(retain_user_page(page) == memory_result::invalid);
    check_counts(0, 0);
    std::fprintf(stderr, "Physical pointer calls: init_1g=%llu allocate=%llu retain=%llu release=%llu final=%llu\n",
                 static_cast<unsigned long long>(init_accesses), static_cast<unsigned long long>(allocation),
                 static_cast<unsigned long long>(retain), static_cast<unsigned long long>(drop),
                 static_cast<unsigned long long>(last_drop));
    // One metadata extent to zero, one repeated reservation at the overlap.
    assert(init_accesses <= before.reserved_pages + 2);
    assert(allocation <= 5 && retain <= 1 && drop <= 1 && last_drop <= 4);
}

static void check_ranged_search() {
    constexpr u64 high = dma32_physical_limit;
    constexpr u32 occupied = 128;
    constexpr u64 low_end = (4ull << 20) + 3 * page_size;
    init(info(), {ram(0, low_end), ram(high, (occupied + 2) * page_size)});
    const auto before = memory_status();
    u64 page = 0;
    assert(allocate_page_in_range(high + 5 * page_size, high + 70 * page_size, &page) == memory_result::none);
    assert(page == high + 5 * page_size);
    // The next hint is beyond this range. Wrap without choosing a page outside it.
    assert(allocate_page_in_range(high + 3 * page_size, high + 5 * page_size, &page) == memory_result::none);
    assert(page == high + 3 * page_size);
    assert(release_page(page) == memory_result::none);
    assert(release_page(high + 5 * page_size) == memory_result::none);

    for (u32 i = 0; i < occupied; ++i) {
        assert(allocate_page_in_range(high, high + occupied * page_size, &page) == memory_result::none);
        assert(page >= high && page < high + occupied * page_size);
    }
    // Move the hint beyond the occupied range. Free pages on either side
    // cannot satisfy the request, including in the same bitmap word.
    assert(allocate_page_in_range(high + occupied * page_size, high + (occupied + 2) * page_size, &page)
           == memory_result::none);
    assert(page == high + occupied * page_size);
    const u64 sentinel = page;
    physical_accesses = 0;
    assert(allocate_page_in_range(high, high + occupied * page_size, &page) == memory_result::out_of_memory);
    const u64 full_range_reads = physical_accesses;
    assert(page == sentinel && memory_status().allocated_pages == occupied + 1);
    physical_accesses = 0;
    assert(allocate_page_in_range(low_end, high, &page) == memory_result::out_of_memory);
    const u64 hole_reads = physical_accesses;
    assert(page == sentinel && memory_status().allocated_pages == occupied + 1);
    std::fprintf(stderr, "Range search bitmap reads: occupied span=%llu, firmware hole=%llu\n",
                 static_cast<unsigned long long>(full_range_reads), static_cast<unsigned long long>(hole_reads));
    assert(full_range_reads <= 3 && hole_reads == 0);
    for (u32 i = 0; i <= occupied; ++i)
        assert(release_page(high + i * page_size) == memory_result::none);
    assert(memory_status().free_pages == before.free_pages);
}

static void check_contiguous_search() {
    constexpr u64 low_end = 8ull << 20;
    constexpr u64 high = dma32_physical_limit;
    auto b = info();
    // The kernel and two metadata pages consume the complete DMA32 bank.
    b.kernel_end = low_end - 2 * page_size;
    init(b, {ram(0, low_end), ram(high, 128 * page_size)});
    assert(memory_status().free_pages == 128);
    u64 block = 99;
    physical_accesses = 0;
    assert(allocate_contiguous_user_pages(4, page_size, &block) == memory_result::out_of_memory);
    const u64 dma32_reads = physical_accesses;
    assert(block == 99 && memory_status().free_pages == 128 && !user_pages_status().references);
    std::fprintf(stderr, "Contiguous search bitmap reads: exhausted DMA32 bank=%llu\n",
                 static_cast<unsigned long long>(dma32_reads));
    assert(dma32_reads <= 30);

    // Reserve less kernel RAM. The first free pages are unaligned, followed
    // by two possible aligned blocks. The allocator chooses the first one.
    b.kernel_end = low_end - 12 * page_size;
    init(b, {ram(0, low_end), ram(high, 128 * page_size)});
    const auto before = memory_status();
    assert(allocate_contiguous_user_pages(4, 4 * page_size, &block) == memory_result::none);
    assert(block == low_end - 8 * page_size);
    for (u32 i = 0; i < 4; ++i) {
        assert(user_page_references(block + i * page_size) == 1);
        assert(release_user_page(block + i * page_size) == memory_result::none);
    }
    const u64 obstruction = low_end - 6 * page_size;
    assert(allocate_page_in_range(obstruction, obstruction + page_size, &block) == memory_result::none);
    assert(block == obstruction);
    assert(allocate_contiguous_user_pages(4, 4 * page_size, &block) == memory_result::none);
    assert(block == low_end - 4 * page_size);
    for (u32 i = 0; i < 4; ++i)
        assert(release_user_page(block + i * page_size) == memory_result::none);
    assert(release_page(obstruction) == memory_result::none);
    assert(memory_status().free_pages == before.free_pages && !user_pages_status().references);
}

int main() {
    window=static_cast<unsigned char*>(mmap(nullptr,max_managed_phys,PROT_READ|PROT_WRITE,
        MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE,-1,0)); assert(window!=MAP_FAILED);
    check_page_accounting();
    check_ranged_search();
    check_contiguous_search();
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
    // The kernel and payload consume the two large banks. Four isolated
    // pages remain, with no two-page run for the dense 4928-byte metadata.
    constexpr u64 high_ram = dma32_physical_limit;
    constexpr u64 payload_bytes = 4ull << 20;
    constexpr u64 low_gap = 2ull << 20;
    constexpr u64 high_gap = high_ram + payload_bytes + page_size;
    constexpr u64 canary = 0x4d45544144415441ull;
    auto write_page = [](u64 address, u64 value) {
        *static_cast<u64*>(physical_pointer(address)) = value;
    };
    auto read_page = [](u64 address) {
        return *static_cast<u64*>(physical_pointer(address));
    };
    b = info();
    boot_payload_descriptor payload{};
    payload.address = high_ram;
    payload.size = payload_bytes;
    b.reserved = reinterpret_cast<u64>(&payload);
    write_page(b.kernel_start, canary);
    write_page(high_ram, canary);
    write_page(low_gap, canary);
    std::vector<memory_region> fragments{
        ram(high_gap + 4 * page_size, page_size), ram(low_gap, page_size),
        ram(high_ram, payload_bytes), ram(high_gap, page_size),
        ram(b.kernel_start, b.kernel_end - b.kernel_start),
        ram(high_gap + 2 * page_size, page_size),
    };
    // Plan failure must not write an extent before discovering the shortfall.
    auto insufficient = fragments;
    insufficient.erase(insufficient.begin());
    insufficient.erase(insufficient.begin() + 2);
    insufficient.pop_back();
    init(b, insufficient);
    assert(memory_status().total_pages == 0 && memory_status().metadata_bytes == 0);
    assert(allocate_page(&physical) == memory_result::out_of_memory);
    assert(read_page(low_gap) == canary && read_page(b.kernel_start) == canary && read_page(high_ram) == canary);
    init(b, fragments);
    before = memory_status();
    assert(before.total_pages == 1156 && before.metadata_bytes == 2 * page_size);
    assert(before.reserved_pages == 1154 && before.free_pages == 2 && !before.allocated_pages);
    assert(read_page(b.kernel_start) == canary && read_page(high_ram) == canary);
    assert(release_page(high_gap) == memory_result::invalid);
    assert(release_page(high_gap + 2 * page_size) == memory_result::invalid);
    assert(allocate_contiguous_user_pages(1, page_size, &block) == memory_result::none && block == low_gap);
    assert(read_page(block) == 0 && user_page_references(block) == 1);
    assert(allocate_user_page(&physical) == memory_result::none && physical == high_gap + 4 * page_size);
    assert(read_page(physical) == 0 && user_page_references(physical) == 1);
    assert(allocate_page(&physical) == memory_result::out_of_memory && physical == high_gap + 4 * page_size);
    assert(retain_user_page(physical) == memory_result::none && user_page_references(physical) == 2);
    assert(release_user_page(physical) == memory_result::none && release_user_page(physical) == memory_result::none);
    assert(release_user_page(block) == memory_result::none);
    assert(memory_status().reserved_pages == before.reserved_pages &&
           memory_status().free_pages == before.free_pages && !user_pages_status().references);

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
    std::puts("PASS physical RAM: sparse high banks, holes, fragmented metadata, references, DMA32, rollback, limits");
}
