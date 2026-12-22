// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "linux_elf.hpp"
namespace xos::mwh {
bool inspect_image(read_function read, void *context, u64 size, u64 base, image_plan &output) {
    elf_header h{};
    image_plan plan{};
    if (size < sizeof(h) || !read(context, 0, &h, sizeof(h)) || h.ident[0] != 0x7f || h.ident[1] != 'E' ||
        h.ident[2] != 'L' || h.ident[3] != 'F' || h.ident[4] != 2 || h.ident[5] != 1 || h.ident[6] != 1 ||
        (h.ident[7] != 0 && h.ident[7] != 3) || h.type != 3 || h.machine != 62 || h.version != 1 ||
        h.ehsize != 64 || h.phentsize != 56 || !h.phnum || h.phnum > 64 || h.phoff > size ||
        u64{h.phnum} * 56 > size - h.phoff || (base & 4095) || base < 0x40000000 || base >= 0x5fe00000)
        return false;
    plan.base = base;
    plan.phnum = h.phnum;
    bool entry = false;
    for (u32 i = 0; i < h.phnum; ++i) {
        program_header p{};
        if (!read(context, h.phoff + u64{i} * 56, &p, sizeof(p)))
            return false;
        if (p.offset > size || p.file_bytes > size - p.offset)
            return false;
        if (p.type == 3) {
            if (plan.interpreter[0] || p.file_bytes < 2 || p.file_bytes > sizeof(plan.interpreter) ||
                !read(context, p.offset, plan.interpreter, static_cast<u32>(p.file_bytes)) ||
                plan.interpreter[0] != '/' || plan.interpreter[p.file_bytes - 1])
                return false;
            for (u64 n = 0; n + 1 < p.file_bytes; ++n)
                if (!plan.interpreter[n])
                    return false;
        }
        if (p.type == 0x6474e551 && (p.flags & 1))
            return false;
        if (p.type == 1 && p.file_bytes > p.memory_bytes)
            return false;
        if (p.type != 1 || !p.memory_bytes)
            continue;
        if (plan.count == 16 || p.file_bytes > p.memory_bytes || (p.flags & ~u32{7}) || !(p.flags & 4) ||
            (p.flags & 3) == 3 || (p.address & 4095) != (p.offset & 4095) ||
            (p.alignment > 1 && ((p.alignment & (p.alignment - 1)) || p.alignment > 0x200000 ||
                                 (p.address & (p.alignment - 1)) != (p.offset & (p.alignment - 1)))) ||
            p.address >= 0x5fe00000 - base || p.memory_bytes > 0x5fe00000 - base - p.address)
            return false;
        const u64 first = (base + p.address) & ~u64{4095},
                  last = (base + p.address + p.memory_bytes + 4095) & ~u64{4095};
        for (u32 j = 0; j < plan.count; ++j) {
            const auto &q = plan.loads[j];
            if (first < ((base + q.address + q.memory_bytes + 4095) & ~u64{4095}) &&
                ((base + q.address) & ~u64{4095}) < last)
                return false;
        }
        if (h.entry >= p.address && h.entry - p.address < p.file_bytes && (p.flags & 1))
            entry = true;
        if (h.phoff >= p.offset && h.phoff - p.offset <= p.file_bytes &&
            u64{h.phnum} * 56 <= p.file_bytes - (h.phoff - p.offset))
            plan.phdr = base + p.address + h.phoff - p.offset;
        plan.loads[plan.count++] = p;
    }
    if (!entry || !plan.count || !plan.phdr)
        return false;
    plan.entry = base + h.entry;
    output = plan;
    return true;
}
} // namespace xos::mwh
