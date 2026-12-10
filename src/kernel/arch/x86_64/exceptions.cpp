// SPDX-License-Identifier: MIT AND Apache-2.0
#include <xos/fault.hpp>
#include <xos/format.hpp>
#include <xos/platform.hpp>
#include <xos/task.hpp>
#include "frame.hpp"
#include "interrupt_entry.hpp"
#include "io_bitmap.hpp"
#include "smp.hpp"

namespace xos::arch {
extern "C" {
extern const u64 exception_stub_table[32];
extern const u64 irq_stub_table[16];
extern u8 kernel_stack_top[];
extern void irq0_stub();
extern void irq1_stub();
extern void irq4_stub();
extern void irq12_stub();
extern void syscall_stub();
extern void reschedule_stub();
extern void shootdown_stub();
extern void spurious_stub();
extern void local_timer_stub();
extern void interrupt_return_iret();
extern void enter_frame_iret();
// Each LSTAR entry addresses only its statically assigned CPU's stack slots.
// Keep the assembly entry table in sync with the supported fixed CPU profile.
static_assert(cpu_capacity == 4);
extern const u64 execution_syscall_stub_table[cpu_capacity];
u64 execution_kernel_rsp[cpu_capacity]{};
u64 execution_user_rsp[cpu_capacity]{};
void gdt_load(const void* pointer);

extern "C" void* interrupt_dispatch(void* frame);
}

namespace {
struct [[gnu::packed]] gdt_entry {
    u16 limit_low;
    u16 base_low;
    u8 base_middle;
    u8 access;
    u8 granularity;
    u8 base_high;
};

struct [[gnu::packed]] tss_entry {
    u16 limit_low;
    u16 base_low;
    u8 base_middle;
    u8 access;
    u8 granularity;
    u8 base_high;
    u32 base_upper;
    u32 reserved;
};

struct [[gnu::packed, gnu::aligned(16)]] task_state_segment {
    u32 reserved0;
    u64 rsp0;
    u64 rsp1;
    u64 rsp2;
    u64 reserved1;
    u64 ist[7];
    u64 reserved2;
    u16 reserved3;
    u16 io_map_base;
};

struct [[gnu::packed]] gdt_table {
    gdt_entry null;
    gdt_entry code;
    gdt_entry data;
    tss_entry tss;
    gdt_entry user_code;
    gdt_entry user_data;
};

struct [[gnu::packed]] idt_entry {
    u16 offset_low;
    u16 selector;
    u8 ist;
    u8 type_attributes;
    u16 offset_middle;
    u32 offset_high;
    u32 zero;
};

struct [[gnu::packed]] descriptor_pointer {
    u16 limit;
    u64 base;
};

struct tss_with_bitmap { task_state_segment state; io_bitmap ports; };
static_assert(__builtin_offsetof(tss_with_bitmap, ports) == sizeof(task_state_segment));
struct exception_state {
    alignas(16) gdt_table gdt;
    alignas(16) tss_with_bitmap tss;
    alignas(16) u8 double_fault_stack[8192];
    alignas(16) u8 nmi_stack[4096];
} cpu_exceptions[cpu_capacity];
alignas(16) idt_entry idt[256];
descriptor_pointer idt_pointer;

void fill_code_entry(gdt_entry& entry, u8 access) {
    entry.limit_low = 0;
    entry.base_low = 0;
    entry.base_middle = 0;
    entry.access = access;
    entry.granularity = 0x20;
    entry.base_high = 0;
}

void fill_data_entry(gdt_entry& entry, u8 access, bool flat) {
    entry.limit_low = 0xffff;
    entry.base_low = 0;
    entry.base_middle = 0;
    entry.access = access;
    entry.granularity = flat ? 0xcf : 0xcf;
    entry.base_high = 0;
}

void fill_tss_entry(tss_entry& entry, u64 base) {
    const u64 limit = __builtin_offsetof(tss_with_bitmap, ports) + sizeof(io_bitmap) - 1;
    entry.limit_low = static_cast<u16>(limit & 0xffff);
    entry.base_low = static_cast<u16>(base & 0xffff);
    entry.base_middle = static_cast<u8>((base >> 16) & 0xff);
    entry.access = 0x89;
    entry.granularity = static_cast<u8>((limit >> 16) & 0x0f);
    entry.base_high = static_cast<u8>((base >> 24) & 0xff);
    entry.base_upper = static_cast<u32>(base >> 32);
    entry.reserved = 0;
}

void fill_gate(idt_entry& gate, u64 offset, u8 selector, u8 ist, u8 attributes) {
    gate.offset_low = static_cast<u16>(offset & 0xffff);
    gate.selector = selector;
    gate.ist = ist;
    gate.type_attributes = attributes;
    gate.offset_middle = static_cast<u16>((offset >> 16) & 0xffff);
    gate.offset_high = static_cast<u32>(offset >> 32);
    gate.zero = 0;
}

u64 read_cr2() {
    u64 value;
    __asm__ volatile("mov %%cr2, %0" : "=r"(value));
    return value;
}

bool is_user_return_fault(const interrupt_frame& frame) {
    if ((frame.vector != 12 && frame.vector != 13) || frame.cs != 0x08) return false;
    const u64 faulting_instruction = frame.rip;
    const bool at_return = faulting_instruction == reinterpret_cast<u64>(&interrupt_return_iret) ||
        faulting_instruction == reinterpret_cast<u64>(&enter_frame_iret);
    // A same-CPL IRET fault ends before rsp/ss in this exception frame. The
    // abandoned IRET target follows it, so this slot is that target's CS.
    return at_return && (frame.ss & 3) == 3;
}
}

void exceptions_init_cpu(u64 stack_top) {
    const u32 cpu = current_cpu_id();
    auto& local = cpu_exceptions[cpu];
    auto& gdt = local.gdt;
    auto& tss = local.tss;
    auto& double_fault_stack = local.double_fault_stack;
    auto& nmi_stack = local.nmi_stack;
    descriptor_pointer gdt_pointer{};
    gdt = gdt_table{};
    tss.state = task_state_segment{};
    tss.ports.deny_all();
    fill_code_entry(gdt.code, 0x9a);
    fill_data_entry(gdt.data, 0x92, true);
    fill_code_entry(gdt.user_code, 0xfa);
    fill_data_entry(gdt.user_data, 0xf2, true);
    tss.state.rsp0 = stack_top;
    tss.state.ist[0] = reinterpret_cast<u64>(double_fault_stack) + sizeof(double_fault_stack);
    tss.state.ist[1] = reinterpret_cast<u64>(nmi_stack) + sizeof(nmi_stack);
    tss.state.io_map_base = static_cast<u16>(__builtin_offsetof(tss_with_bitmap, ports));
    fill_tss_entry(gdt.tss, reinterpret_cast<u64>(&tss));

    gdt_pointer.limit = static_cast<u16>(sizeof(gdt_table) - 1);
    gdt_pointer.base = reinterpret_cast<u64>(&gdt);
    gdt_load(&gdt_pointer);
    // Clear inherited selectors once, before any thread's FS base is selected.
    // An idle-to-user transition must preserve the selected thread's TLS base.
    const u16 null_selector = 0;
    __asm__ volatile("mov %w0, %%fs; mov %w0, %%gs" :: "r"(null_selector) : "memory");
    const u16 tss_selector = 0x18;
    __asm__ volatile("ltr %w0" : : "r"(tss_selector));

    __asm__ volatile("lidt %0" : : "m"(idt_pointer));
    execution_kernel_rsp[cpu] = stack_top;
    auto write_msr = [](u32 index, u64 value) {
        __asm__ volatile("wrmsr" : : "c"(index), "a"(static_cast<u32>(value)),
                         "d"(static_cast<u32>(value >> 32)) : "memory");
    };
    u32 low = 0, high = 0;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(0xc0000080u));
    write_msr(0xc0000081u, u64{0x08} << 32);
    write_msr(0xc0000082u, execution_syscall_stub_table[cpu]);
    write_msr(0xc0000084u, 0x77700); // mask TF/IF/DF/IOPL/NT/RF/VM/AC until IRET
    write_msr(0xc0000080u, (u64{high} << 32) | low | 1);
}

void exceptions_init() {
    for (u32 vector = 0; vector < 256; ++vector) {
        idt[vector] = idt_entry{};
    }
    for (u32 vector = 0; vector < 32; ++vector) {
        const u64 offset = exception_stub_table[vector];
        fill_gate(idt[vector], offset, 0x08,
                  static_cast<u8>(vector == 8 ? 1 : (vector == 2 ? 2 : 0)), 0x8e);
    }
    for (u32 irq = 0; irq < 16; ++irq) fill_gate(idt[32 + irq], irq_stub_table[irq], 0x08, 0, 0x8e);
    fill_gate(idt[128], reinterpret_cast<u64>(&syscall_stub), 0x08, 0, 0xee);

    fill_gate(idt[reschedule_vector], reinterpret_cast<u64>(&reschedule_stub), 0x08, 0, 0x8e);
    fill_gate(idt[shootdown_vector], reinterpret_cast<u64>(&shootdown_stub), 0x08, 0, 0x8e);
    fill_gate(idt[spurious_vector], reinterpret_cast<u64>(&spurious_stub), 0x08, 0, 0x8e);
    fill_gate(idt[local_timer_vector], reinterpret_cast<u64>(&local_timer_stub), 0x08, 0, 0x8e);

    idt_pointer.limit = static_cast<u16>(sizeof(idt) - 1);
    idt_pointer.base = reinterpret_cast<u64>(&idt);
    exceptions_init_cpu(reinterpret_cast<u64>(kernel_stack_top));
}

void set_kernel_stack(u64 top) {
    const u32 cpu = current_cpu_id();
    cpu_exceptions[cpu].tss.state.rsp0 = top;
    execution_kernel_rsp[cpu] = top;
}

bool set_user_io_permissions(u32 first, u32 length, bool pc_speaker) {
    auto& tss = cpu_exceptions[current_cpu_id()].tss;
    tss.ports.deny_all();
    if (length != 0 && !tss.ports.set_range(first, length, true)) { return false; }
    if (length == 0 && first != 0) { return false; }
    if (pc_speaker && !tss.ports.allow_pc_speaker()) { return false; }
    return true;
}

u64 exception_idt_address() {
    return reinterpret_cast<u64>(&idt);
}
}

static void* dispatch_interrupt(void* raw_frame) {
    auto* frame = static_cast<xos::arch::interrupt_frame*>(raw_frame);
    const xos::u32 vector = static_cast<xos::u32>(frame->vector);
    if (vector == 129) { return xos::arch::execution_domain_entry(frame); }
    if (vector == 128) { return xos::arch::syscall_entry(frame); }
    if (vector == xos::arch::reschedule_vector || vector == xos::arch::local_timer_vector)
        return xos::arch::reschedule_entry(frame);
    if (vector == 32) { return xos::arch::timer_entry(frame); }
    if (vector > 32 && vector < 48) { return xos::arch::input_entry(frame); }
    if (vector < 32) {
        if ((frame->cs & 3) == 3) { return xos::arch::user_fault(frame); }
        xos::fault_info info{};
        info.vector = vector;
        info.error = frame->error;
        info.rip = frame->rip;
        info.cs = frame->cs;
        info.rflags = frame->rflags;
        info.has_cr2 = vector == 14;
        info.cr2 = info.has_cr2 ? xos::arch::read_cr2() : 0;
        xos::panic(info);
    }
    return frame;
}

extern "C" void* interrupt_dispatch(void* raw_frame) {
    using namespace xos::arch;
    auto* frame = static_cast<interrupt_frame*>(raw_frame);
    const bool interrupted_user = (frame->cs & 3) == 3;
    if (frame->vector == shootdown_vector) {
        poll_remote_enforcement();
        local_apic_acknowledge();
        if (!interrupted_user) return frame;
    }
    if (frame->vector == spurious_vector && !interrupted_user) return frame; // no in-service bit to EOI
    if (frame->vector < 32 && (frame->cs & 3) == 0) {
        if (!is_user_return_fault(*frame)) return dispatch_interrupt(frame);
        kernel_gate_enter();
        auto* returned = static_cast<interrupt_frame*>(recover_user_return_fault(frame));
        cpu_interrupt_leave(returned);
        kernel_gate_leave();
        return returned;
    }
    if (frame->vector == reschedule_vector || frame->vector == local_timer_vector)
        local_apic_acknowledge();
    kernel_gate_enter();
    cpu_interrupt_enter(frame);
    // Device/PIT IRQs still need their normal acknowledgement when the
    // interrupted process was closed remotely. A stale syscall/fault does not.
    auto* returned = static_cast<interrupt_frame*>(
        (frame->cs & 3) == 3 && !cpu_dispatch_allowed() &&
        (frame->vector < 32 || frame->vector == 128 || frame->vector == 129)
            ? reschedule_entry(frame) : dispatch_interrupt(frame));
    if ((returned->cs & 3) == 3 && !cpu_dispatch_allowed())
        returned = static_cast<interrupt_frame*>(reschedule_entry(returned));
    if (interrupted_user)
        returned = static_cast<interrupt_frame*>(validate_user_return(returned));
    xos::arch::cpu_interrupt_leave(returned);
    kernel_gate_leave();
    return returned;
}

namespace xos {
[[noreturn]] void trigger_fault(fault_trigger kind) {
    switch (kind) {
    case fault_trigger::divide_error:
        __asm__ volatile("xor %%edx, %%edx\n\txor %%ecx, %%ecx\n\t"
                         "mov $1, %%eax\n\tdiv %%ecx"
                         : : : "eax", "ecx", "edx");
        break;
    case fault_trigger::invalid_opcode:
        __asm__ volatile("ud2");
        break;
    case fault_trigger::page_fault: {
        volatile u64* address = reinterpret_cast<volatile u64*>(static_cast<u64>(0xdead0000));
        (void)*address;
        break;
    }
    case fault_trigger::general_protection:
        __asm__ volatile("int $0x30");
        break;
    case fault_trigger::double_fault:
        __asm__ volatile("mov %0, %%rsp\n\tud2"
                         : : "r"(static_cast<u64>(0xdead0000)) : "memory");
        break;
    }
    __builtin_unreachable();
}
}
