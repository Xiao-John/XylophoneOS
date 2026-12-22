// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "xos_rtld_mapping.h"
#include "xos_rtld_heap.h"
#include <errno.h>
#include <xos/fault_sha256.hpp>
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>
#include <xos/vm.hpp>

using namespace xos;
#include "dependency_plan.hpp"

extern "C" [[noreturn]] void __real___xos_glibc_start(const startup_info*, void* stack_top);

namespace {
struct dependency {
    int fd;
    const char* path;
    const char* soname;
    u64 bias;
    u32 size;
    const u8* digest;
    u64 span, hole, pages;
    u64 bss_begin, bss_end, relro_begin, relro_end;
};
constexpr dependency inputs[] = {
    {70, "/tests/small.so", "libsmall.so", small_bias, small_bytes, small_digest,
     small_span, small_hole, small_pages, small_bss_begin, small_bss_end, small_relro_begin, small_relro_end},
    {71, "/tests/large.so", "liblarge.so", large_bias, large_bytes, large_digest,
     large_span, large_hole, large_pages, large_bss_begin, large_bss_end, large_relro_begin, large_relro_end},
};
struct elf_scan {
    Elf64_Ehdr header;
    Elf64_Phdr phdrs[64];
};
xos_rtld_pin_plan plan;
xos_rtld_images state;
xos_u32 last_sequence;

[[noreturn]] void fail(const char* stage, long code = 0) {
    sdk::print("D1_RTLD_MAP_FAIL ");
    sdk::print(stage);
    sdk::print(" code=");
    sdk::signed_decimal(code);
    sdk::print("\n");
    sdk::exit(37);
}

u32 inherited_input(const startup_info& startup) {
    if (startup.version == 2) {
        const auto* ext = reinterpret_cast<const startup_extension*>(process_startup_begin + startup_extension_offset);
        if (ext->magic != startup_extension_magic || !(ext->flags & (1u << 8)) || !ext->file_handles[0]) {
            fail("legacy inherited stdin");
        }
        return ext->file_handles[0];
    }
    const auto* exec = reinterpret_cast<const startup_exec_extension*>(process_startup_begin + startup_exec_offset);
    if (exec->magic != startup_exec_magic || exec->reserved || exec->count > 32 ||
        (exec->descriptors & 7) || exec->descriptors < process_startup_begin ||
        exec->descriptors > process_stack_top - u64{exec->count} * sizeof(startup_descriptor)) {
        fail("startup descriptor layout");
    }
    const auto* descriptors = reinterpret_cast<const startup_descriptor*>(exec->descriptors);
    u32 handle = 0;
    for (u32 index = 0; index < exec->count; ++index) {
        const auto& item = descriptors[index];
        if (item.fd != 0) continue;
        if (handle || item.kind != static_cast<u32>(startup_fd_kind::file) || !item.handle || item.reserved) {
            fail("redirected stdin descriptor");
        }
        handle = item.handle;
    }
    if (!handle) fail("missing stdin descriptor");
    return handle;
}

long send(file::op operation, u32 handle, u64 offset = 0, u32 length = 0, u32 flags = 0) {
    state.request.operation = static_cast<xos_file_u16>(operation);
    state.request.handle = handle;
    state.request.offset = offset;
    state.request.length = length;
    state.request.flags = flags;
    state.request.reserved = 0;
    if (operation != file::op::open) { state.request.name_length = 0; }
    return __xos_file_session_call(state.files, &state.request, &state.response);
}

long open_path(const char* path, u32 flags) {
    u32 length = 0;
    while (path[length] != 0 && length + 1 < sizeof(state.request.name)) {
        state.request.name[length] = path[length];
        ++length;
    }
    state.request.name[length] = 0;
    state.request.name_length = length;
    return send(file::op::open, 0, 0, 0, flags);
}

xos_rtld_pin open_pin(const dependency& input) {
    const long opened = open_path(input.path, file::read_only | file::open_pin);
    if (opened != 0 || state.response.value != input.size) { fail("pin open", opened); }
    xos_rtld_pin pin{input.fd, state.response.handle, state.response.reserved, input.size,
                     input.bias, input.span, input.span, {}};
    for (u32 at = 0; input.soname[at] != 0; ++at) { pin.soname[at] = input.soname[at]; }
    if (send(file::op::seek, pin.handle, 73) != 0 || state.response.value != 73) { fail("pin position"); }
    return pin;
}

void verified_scan(const dependency& input, elf_scan& scan) {
    sha256 hash;
    u8 scratch[1024];
    for (u32 at = 0; at < input.size;) {
        const u32 portion = input.size - at < sizeof(scratch) ? input.size - at : sizeof(scratch);
        if (__xos_rtld_pread_pin(input.fd, scratch, portion, at) != portion) { fail("hash same pin"); }
        hash.update(scratch, portion);
        at += portion;
    }
    u8 digest[32];
    hash.finish(digest);
    for (u32 i = 0; i < sizeof(digest); ++i) {
        if (digest[i] != input.digest[i]) { fail("pin digest"); }
    }
    if (__xos_rtld_pread_pin(input.fd, &scan.header, sizeof(scan.header), 0) != sizeof(scan.header)
        || scan.header.e_phnum == 0 || scan.header.e_phnum > 64) { fail("pin ELF header"); }
    const u32 bytes = scan.header.e_phnum * sizeof(Elf64_Phdr);
    if (__xos_rtld_pread_pin(input.fd, scan.phdrs, bytes, scan.header.e_phoff) != bytes) { fail("pin PHDR"); }

    unsigned char identity[5];
    if (__xos_rtld_stat_pin(input.fd) != 0
        || __xos_rtld_read_pin(input.fd, identity, 4) != 4
        || __xos_rtld_pread_pin(input.fd, identity + 4, 1, input.size) != 0
        || __xos_rtld_read_pin(input.fd, identity + 4, 1) != 1
        || identity[0] != ELFMAG0 || identity[1] != ELFMAG1
        || identity[2] != ELFMAG2 || identity[3] != ELFMAG3 || identity[4] != ELFCLASS64) {
        fail("private verifier cursor and EOF");
    }
}

bool same_phdr(void* data, unsigned int index, const Elf64_Phdr* pinned) {
    const auto& scan = *static_cast<const elf_scan*>(data);
    if (index >= scan.header.e_phnum) { return false; }
    const auto* a = reinterpret_cast<const u8*>(&scan.phdrs[index]);
    const auto* b = reinterpret_cast<const u8*>(pinned);
    for (u32 byte = 0; byte < sizeof(*pinned); ++byte) {
        if (a[byte] != b[byte]) { return false; }
    }
    return true;
}

struct vm_sample {
    u64 reserved_bytes, resident_pages, process_pages;
    u32 fragments, limit;
    bool operator==(const vm_sample&) const = default;
};

vm_sample observe_vm() {
    vm_capacity_info capacity{};
    thread_stats threads{};
    if (sdk::vm_capacity(capacity) != 0 ||
        sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&threads)) != 0 ||
        capacity.page_size != vm_page_size || capacity.anonymous_committed_bytes % vm_page_size) {
        fail("observe VM residency");
    }
    return {capacity.anonymous_reserved_bytes, capacity.anonymous_committed_bytes / vm_page_size,
            threads.process_user_pages, capacity.anonymous_used, capacity.anonymous_limit};
}

bool gained(const vm_sample& before, const vm_sample& after, u64 bytes, u64 pages) {
    return after.reserved_bytes == before.reserved_bytes + bytes &&
           after.resident_pages == before.resident_pages + pages &&
           after.process_pages == before.process_pages + pages;
}

void touch_zero_page(u64 address) {
    auto* byte = reinterpret_cast<volatile u8*>(address);
    if (*byte != 0) { fail("BSS page initial contents"); }
    *byte = 0xa5;
    if (*byte != 0xa5) { fail("BSS page write"); }
    *byte = 0;
}

void verify_map_rollback(const dependency& dep, elf_scan& scan, const vm_sample& baseline) {
    constexpr u64 filler = 0x160000000000ULL;
    if (baseline.fragments + 2 >= baseline.limit) { fail("rollback fixture capacity"); }
    // Leave one slot for the image envelope and one for its initial LOAD.
    // The following LOAD, beyond a hole, cannot split the remaining span.
    const u32 slots = baseline.limit - baseline.fragments - 2;
    for (u32 index = 0; index < slots; ++index) {
        const u64 address = filler + 2 * u64{index} * vm_page_size;
        if (sdk::vm_reserve(address, vm_page_size, vm_page_size, true) != static_cast<i64>(address)) {
            fail("fill mapping fragments");
        }
    }
    const auto occupied = observe_vm();
    xos_rtld_mapped output{};
    if (occupied.fragments + 2 != occupied.limit ||
        __xos_rtld_map_fd(dep.fd, &scan.header, 0, same_phdr, &scan, &output) != ENOMEM ||
        output.allocation.start || output.allocation.bytes || observe_vm() != occupied) {
        fail("failed mapping rollback");
    }
    if (sdk::vm_change(vm_operation::unmap, filler, 2 * u64{slots} * vm_page_size) != 0 ||
        observe_vm() != baseline) {
        fail("rollback filler cleanup");
    }
}

void verify_mapping(const dependency& dep, const elf_scan& scan, xos_rtld_mapped& output) {
    if (output.bias != dep.bias || output.allocation.start != dep.bias || output.allocation.bytes != dep.span
        || output.relative_phdr != scan.header.e_phoff) { fail("link map extent"); }
    const auto* phdrs = reinterpret_cast<const Elf64_Phdr*>(output.bias + output.relative_phdr);
    for (u32 i = 0; i < scan.header.e_phnum; ++i) {
        const auto& p = phdrs[i];
        if (p.p_type != PT_LOAD || p.p_memsz == 0) { continue; }
        const u64 page = dep.bias + xos_image_page_start(p.p_vaddr);
        if ((p.p_flags & PF_W) == 0 && xos_image_vm(XOS_VM_COMMIT, 0, page, XOS_VM_PAGE, 0, 3) != -1) {
            fail("R/RX page unexpectedly writable");
        }
        const auto* bytes = reinterpret_cast<const u8*>(dep.bias + p.p_vaddr);
        for (u64 offset = p.p_filesz; offset < p.p_memsz; ++offset) {
            if (bytes[offset] != 0) { fail("BSS not zero"); }
        }
    }
    // A normal native console write checks the entire buffer range without
    // accessing inaccessible user pages. A reserved hole is still unreadable.
    if (sdk::write(1, reinterpret_cast<const void*>(dep.bias + dep.hole), 1) >= 0) {
        fail("uncommitted hole");
    }
    // The downstream GNU loader applies this protection after relocation.
    const u64 relro = dep.bias + dep.relro_begin;
    if (sdk::vm_change(vm_operation::protect, relro, dep.relro_end - dep.relro_begin,
                       vm_protection::read) != 0 ||
        sdk::syscall(sys_thread_stats, relro) >= 0) {
        fail("RELRO data page remains writable");
    }
    auto run = reinterpret_cast<u64 (*)(u64)>(output.bias + scan.header.e_entry);
    if (run(7) != 0xd107 || run(7) != 0xd10e) { fail("mapped shared object execution"); }
}

void exercise_mapping(const dependency& dep, const xos_rtld_pin& pin, bool large, bool expect_eager) {
    elf_scan scan{};
    verified_scan(dep, scan);
    xos_rtld_mapped image{};
    const auto map = [&](int fd) {
        return __xos_rtld_map_fd(fd, &scan.header, 0, same_phdr, &scan, &image);
    };
    if (map(72) != EBADF || image.allocation.bytes != 0) { fail("unknown private descriptor"); }
    xos_image_allocation held{dep.bias, dep.span};
    const auto reserve = [&]() {
        return xos_image_vm(XOS_VM_RESERVE, XOS_VM_EXACT, dep.bias, dep.span, XOS_VM_PAGE, 0);
    };
    if (reserve() != static_cast<i64>(dep.bias) || map(dep.fd) != EEXIST
        || image.allocation.bytes != 0 || reserve() != vm_error_collision) { fail("nonreplace reservation"); }
    __xos_rtld_release_image(&held);
    const auto baseline = observe_vm();
    if (large) { verify_map_rollback(dep, scan, baseline); }
    const u64 deferred = (dep.bss_end - dep.bss_begin) / vm_page_size;
    const u64 initial_pages = expect_eager ? dep.pages : dep.pages - deferred;
    const int result = map(dep.fd);
    if (result != 0) { fail("map verified pin", result); }
    const auto mapped = observe_vm();
    if (!gained(baseline, mapped, dep.span, initial_pages)) { fail("resident pages before BSS touch"); }
    const u64 bss_page = dep.bias + dep.bss_end - vm_page_size;
    touch_zero_page(bss_page);
    const auto touched = observe_vm();
    if (!gained(mapped, touched, 0, expect_eager ? 0 : 1)) { fail("BSS first-touch residency"); }
    verify_mapping(dep, scan, image);
    const auto full = observe_vm();
    if (!gained(baseline, full, dep.span, dep.pages)) { fail("fully touched LOAD residency"); }

    if (large) {
        // The first release directly checks one op5 for all resident leaves.
        if (sdk::vm_change(vm_operation::unmap, dep.bias, dep.span) != 0 || observe_vm() != baseline) {
            fail("whole-image unmap with more than 4096 resident pages");
        }
        image = {};
        const int reopened = map(dep.fd);
        if (reopened != 0 || image.allocation.start != dep.bias ||
            !gained(baseline, observe_vm(), dep.span, initial_pages)) { fail("same-address remap", reopened); }
        touch_zero_page(bss_page);
    }
    __xos_rtld_release_image(&image.allocation);
    if (image.allocation.start || image.allocation.bytes || observe_vm() != baseline) { fail("mapper release"); }
    if (send(file::op::seek, pin.handle, 0, 0, file::seek_current) != 0 || state.response.value != 73) {
        fail("positioned mapping changed the pin cursor");
    }
    sdk::print(large ? "D1_RTLD_LARGE pages=" : "D1_RTLD_SMALL pages=");
    sdk::decimal(dep.pages);
    sdk::print(" mapped="); sdk::decimal(mapped.resident_pages - baseline.resident_pages);
    sdk::print(" first_touch="); sdk::decimal(touched.resident_pages - baseline.resident_pages);
    sdk::print(" fully_touched="); sdk::decimal(full.resident_pages - baseline.resident_pages);
    sdk::print(" holes=reserved relro=read_only pin_cursor=73\n");
    if (large) { sdk::print("D1_RTLD_LARGE_UNMAP rollback=complete release=single remap=zeroed\n"); }
}
}

extern "C" [[noreturn]] void __wrap___xos_glibc_start(const startup_info* startup, void* stack_top) {
    if (reinterpret_cast<u64>(startup) != process_startup_begin || startup->magic != startup_magic ||
        startup->size != sizeof(*startup) || startup->reserved != startup_extension_offset ||
        (startup->version != 2 && startup->version != 3)) {
        fail("startup");
    }
    xos_file_session early{};
    state.files = &early;
    if (send(file::op::read, inherited_input(*startup), 0, 4) != 0
        || state.response.length != 4 || state.response.data[0] != 'A' || state.response.data[1] != 'B'
        || state.response.data[2] != 'C' || state.response.data[3] != 'D') { fail("inherited object early read"); }
    xos_rtld_mapped unused{};
    if (__xos_rtld_map_fd(70, nullptr, 0, nullptr, nullptr, &unused) != ENOTSUP) { fail("absent closure"); }
    const auto* argv = reinterpret_cast<const char* const*>(startup->argv);
    const bool expiry = startup->argc == 2 && sdk::equal(argv[1], "expired");
    const bool expect_eager = startup->argc == 2 && sdk::equal(argv[1], "expect_eager");
    if (startup->argc != 1 && !expiry && !expect_eager) { fail("arguments"); }
    if (!expiry) {
        // Once the expired process has exited, a writer can open both files.
        // A surviving startup pin would refuse this even without a write.
        for (const auto& input : inputs) {
            if (open_path(input.path, file::write_only) != 0
                || send(file::op::close, state.response.handle) != 0) {
                fail("expired phase pin reclamation");
            }
        }
    }
    plan.pins[0] = open_pin(inputs[0]);
    plan.pins[1] = open_pin(inputs[1]);
    plan.count = 2;
    const long now = sdk::syscall(46);
    if (now < 0) { fail("initial clock"); }
    plan.deadline_ns = static_cast<u64>(now) + (expiry ? 50000000ULL : 30000000000ULL);
    state.plan = &plan;
    if (__xos_rtld_attach_images(&state) != 0 || __xos_rtld_attach_images(&state) != EBUSY) { fail("attachment"); }
    if (__xos_rtld_open_pin("missing.so") != -ENOENT
        || __xos_rtld_open_pin("/tests/small.so") != -EINVAL
        || __xos_rtld_open_pin(inputs[0].soname) != inputs[0].fd
        || __xos_rtld_open_pin(inputs[0].soname) != -EALREADY
        || __xos_rtld_open_pin(inputs[1].soname) != inputs[1].fd) { fail("closed SONAME lookup"); }

    if (expiry) {
        const xos_rtld_heap_plan expired_heap{0x130000000000ULL, vm_page_size, plan.deadline_ns};
        if (sdk::vm_reserve(expired_heap.base, expired_heap.bytes, vm_page_size, true)
                != static_cast<i64>(expired_heap.base)
            || __xos_rtld_heap_begin(&expired_heap) != 0) { fail("expired phase setup"); }
        const u32 seq = early.request_sequence;
        char data;
        if (sdk::syscall(47, plan.deadline_ns) != 0
            || __xos_rtld_heap_grow(vm_page_size) != XOS_RTLD_HEAP_FAILED
            || __xos_rtld_heap_seal() != ETIMEDOUT
            || sdk::write(1, reinterpret_cast<const void*>(expired_heap.base), 1) >= 0
            || __xos_rtld_read_pin(inputs[0].fd, &data, 1) != -ETIMEDOUT
            || __xos_rtld_close_pin(inputs[0].fd) != -ETIMEDOUT
            || __xos_rtld_finish_images(&state) != ETIMEDOUT
            || early.request_sequence != seq || early.phase != xos_file_session_active) {
            fail("absolute phase expiry");
        }
        sdk::print("D1_RTLD_PHASE_EXPIRED request=unsent heap=uncommitted\n");
        sdk::exit(54);
    }

    exercise_mapping(inputs[0], plan.pins[0], false, expect_eager);
    if (__xos_rtld_close_pin(inputs[0].fd) != 0
        || __xos_rtld_close_pin(inputs[0].fd) != -EBADF
        || __xos_rtld_open_pin(inputs[0].soname) != -EALREADY
        || send(file::op::fstat, plan.pins[0].handle) != -EBADF) { fail("one native close"); }
    exercise_mapping(inputs[1], plan.pins[1], true, expect_eager);
    if (__xos_rtld_finish_images(&state) != 0
        || __xos_rtld_open_pin(inputs[1].soname) != -ENOTSUP
        || send(file::op::fstat, plan.pins[1].handle) != -EBADF) { fail("phase pin cleanup"); }
    last_sequence = early.request_sequence;
    if (__xos_file_adopt_early_session(&early) != 0) { fail("one session into libc"); }
    state.files = nullptr;
    __real___xos_glibc_start(startup, stack_top);
}

extern "C" xos_u32 d1_dependency_sequence() { return last_sequence; }
