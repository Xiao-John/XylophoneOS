// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// PC configuration mechanism #1. Boot/debug discovery only; no hotplug/SMP claim.
#include <xos/pci.hpp>
#include <xos/memory.hpp>
#include <xos/device_backend.hpp>
#include <xos/dma_isolation.hpp>
#include <xos/platform.hpp>
#include "arch/x86_64/io.hpp"
namespace xos::pci {
namespace {
u32 address(function f,u16 offset){return 0x80000000u|(u32(f.bus)<<16)|(u32(f.slot)<<11)|(u32(f.number)<<8)|(offset&0xfcu);}
u64 next_mapping=0x32000000ull;
// The last sixteen pages belong to renewable reset observers. Display and
// boot mappings below this boundary retain their original lifetime.
constexpr u64 reset_mapping_begin = 0x33000000ull - device_max_grants * page_size;
bool q35_ecam=false;u32 q35_ecam_low=0,q35_ecam_high=0;

bool host_resources_unchanged() {
 return !q35_ecam || (read32({0,0,0},0)==0x29c08086u && read32({0,0,0},0x60)==q35_ecam_low &&
                     read32({0,0,0},0x64)==q35_ecam_high);
}
}
#include "../pci_resources.inc"
namespace {
bool capture_q35_ecam(){
 const function host{0,0,0};
 const u32 identity=read32(host,0);
 if(identity!=read32(host,0))return false;
 if(identity==0x12378086u)return true; // Supported i440fx uses only configuration mechanism #1.
 if(identity!=0x29c08086u)return false; // Unknown hosts may hide an unreported ECAM aperture.
 const u32 low=read32(host,0x60),high=read32(host,0x64);
 if(low!=read32(host,0x60) || high!=read32(host,0x64))return false;
 q35_ecam=true;q35_ecam_low=low;q35_ecam_high=high;
 if(!(low&1))return true;
 const u32 selector=(low>>1)&3;
 if(selector==3)return false;
 const u64 size=selector==0?u64{256}<<20:selector==1?u64{128}<<20:u64{64}<<20;
 const u64 base=((u64{high}<<32)|(low&~u32{7}))&~(size-1);
 return base && protect(base,size);
}
}
u32 read32(function f,u16 offset){if(offset>252)return ~u32{0};arch::out_dword(0xcf8,address(f,offset));return arch::in_dword(0xcfc);}
void write32(function f,u16 offset,u32 value){if(offset>252)return;arch::out_dword(0xcf8,address(f,offset));arch::out_dword(0xcfc,value);}
u16 read16(function f,u16 offset){return u16(read32(f,offset)>>((offset&2)*8));}
void write16(function f,u16 offset,u16 value){if(offset>254 || (offset&1))return;arch::out_dword(0xcf8,address(f,offset));arch::out_word(u16(0xcfc+(offset&2)),value);}
bool find(u16 vendor,u16 device,function& result){
 for(u32 bus=0;bus<256;++bus)for(u8 slot=0;slot<32;++slot){
  function first{u8(bus),slot,0};if(u16(read32(first,0))==0xffff)continue;
  const u8 count=(read32(first,12)&0x800000u)?8:1;
  for(u8 fn=0;fn<count;++fn){function f{u8(bus),slot,fn};const auto id=read32(f,0);if(u16(id)==vendor && u16(id>>16)==device){result=f;return true;}}
 }
 return false;
}
bool initialize_resources(const boot_info& info,const memory_region* regions){
 if(state!=resource_state::empty)return false;
 state=resource_state::building;
 if(!regions || !info.region_count || info.region_count>max_memory_regions){state=resource_state::failed;return false;}
 for(u32 i=0;i<info.region_count;++i)if(!protect(regions[i].base,regions[i].length)){
  state=resource_state::failed;return false;
 }
 // PC platform registers are never PCI-owned, even when E820 leaves their
 // MMIO holes unclassified. Normalized records add relocated APIC/VT-d and
 // loader-provided framebuffer ranges.
 if(!protect(0,0x100000) || !protect(0xfec00000,0x1000) ||
    !protect(0xfed00000,0x1000) || !protect(0xfee00000,0x1000)){
  state=resource_state::failed;return false;
 }
 if(const auto* cpus=boot_cpus(info);cpus && cpus->status==1 &&
    !protect(cpus->interrupt_controller_address,page_size)){state=resource_state::failed;return false;}
 if(const auto* dma=boot_dma(info);dma && dma->status==1 && !protect(dma->register_base,page_size)){
  state=resource_state::failed;return false;
 }
 if(boot_has_display(info)){
  const auto& display=*reinterpret_cast<const boot_display*>(&info+1);
  if(display.status==1 && !protect(display.physical,display.bytes)){state=resource_state::failed;return false;}
 }
 if(!capture_q35_ecam()){state=resource_state::failed;return false;}
 for(u32 bus=0;bus<256;++bus)for(u8 slot=0;slot<32;++slot)for(u8 number=0;number<8;++number)
  if(!snapshot({static_cast<u8>(bus),slot,number})){state=resource_state::failed;return false;}
 state=resource_state::ready;return true;
}
void* map_bar_range(const bar& b,u32 offset,u32 length){
 if(!b.memory || !length || offset>b.size || length>b.size-offset)return nullptr;
 const u64 physical=b.address+offset,first=physical&~(page_size-1),within=physical-first;
 const u64 bytes=(within+length+page_size-1)&~(page_size-1);
 if(bytes>reset_mapping_begin-next_mapping)return nullptr;
 const u64 begin=next_mapping;
 for(u64 i=0;i<bytes;i+=page_size){
  if(map_pci_device_page(begin+i,first+i)!=memory_result::none){for(u64 rollback=0;rollback<i;rollback+=page_size)(void)unmap_page(begin+rollback);return nullptr;}
 }
 next_mapping+=bytes;return reinterpret_cast<void*>(begin+within);
}
}

namespace xos::platform {
// Read only the boot snapshot. A later grant independently revalidates PCI
// ownership and capabilities before permitting any hardware access.
i64 device_pci_boot_entry(u64 index, device_pci_entry& out) {
    static_assert(pci::function_capacity <= device_pci_entry_limit);
    if (pci::state != pci::resource_state::ready) return device_io;
    if (index >= pci::function_count) return device_no_device;
    const auto& record = pci::functions[index];
    const auto owner = record.owner;
    const u64 bdf = (u64{owner.bus} << 8) | (u64{owner.slot} << 3) | owner.number;
    const u32 code = record.class_revision;
    out = {1, sizeof(out), static_cast<u32>(index), pci::function_count, bdf + 1,
           static_cast<u16>(record.identity), static_cast<u16>(record.identity >> 16),
           static_cast<u8>(code >> 24), static_cast<u8>(code >> 16),
           static_cast<u8>(code >> 8), static_cast<u8>(code)};
    return 0;
}
namespace {
bool exclusive_irq(pci::function owner, u8 irq) {
    if (irq != 3 && irq != 5 && irq != 7 && irq != 9 && irq != 10 && irq != 11) return false;
    for (u32 bus = 0; bus < 256; ++bus) for (u8 slot = 0; slot < 32; ++slot) {
        pci::function first{static_cast<u8>(bus), slot, 0};
        if (static_cast<u16>(pci::read32(first, 0)) == 0xffff) continue;
        const u8 count = pci::read32(first, 12) & 0x800000 ? 8 : 1;
        for (u8 number = 0; number < count; ++number) {
            pci::function other{static_cast<u8>(bus), slot, number};
            if (other.bus == owner.bus && other.slot == owner.slot && other.number == owner.number) continue;
            if (static_cast<u16>(pci::read32(other, 0)) == 0xffff) continue;
            const u32 route = pci::read32(other, 0x3c);
            if ((route & 0xff00) && static_cast<u8>(route) == irq) return false;
        }
    }
    return true;
}
#include "../pci_grants.inc"
}
i64 device_inspect(u64 instance, u64 rights, device_grants::description& out) {
    return inspect_device(instance, rights, out, false);
}
i64 device_bootstrap_inspect(u64 instance, u64 rights, device_grants::description& out) {
    return inspect_device(instance, rights, out, true);
}
bool device_memory_enable(u64 instance) { return pci_memory_enable(instance); }
bool device_dma_start(u64 instance) { return pci_dma_start(instance); }
bool device_dma_stop(u64 instance) { return pci_dma_stop(instance); }
void device_disable(u64 instance) { pci_disable(instance); }
bool device_irq_enable(u64 instance, u8 irq) {
    const auto function = device_function(instance);
    pci::write16(function, 4, static_cast<u16>(pci::read16(function, 4) & ~0x400u));
    const u16 command = pci::read16(function, 4);
    if (command == 0xffff || (command & 0x400)) return false;
    irq_unmask(irq);
    return true;
}
}
