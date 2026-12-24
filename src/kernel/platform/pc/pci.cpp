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
constexpr u32 function_capacity=1024,resource_capacity=4096;
struct function_record {
 function owner{};u32 identity=0,header=0,bars[6]{};u8 bar_count=0;
};
struct resource_record {
 function owner{};u8 index=0;u64 base=0,size=0;bool conflict=false;
};
struct physical_resource {u64 base=0,size=0;};
enum class resource_state:u8 {empty,building,ready,failed};
function_record functions[function_capacity]{};resource_record resources[resource_capacity]{};
physical_resource protected_ranges[max_memory_regions+8]{};
u32 function_count=0,resource_count=0,protected_count=0;
resource_state state=resource_state::empty;
bool q35_ecam=false;u32 q35_ecam_low=0,q35_ecam_high=0;

bool same(function left,function right){return left.bus==right.bus && left.slot==right.slot && left.number==right.number;}
bool intersects(u64 left,u64 left_size,u64 right,u64 right_size){
 return left<right+right_size && right<left+left_size;
}
bool protect(u64 base,u64 size){
 if(!size || size>~u64{0}-base || protected_count==max_memory_regions+8)return false;
 protected_ranges[protected_count++]={base,size};return true;
}
bool protected_overlap(u64 base,u64 size){
 for(u32 i=0;i<protected_count;++i)if(intersects(base,size,protected_ranges[i].base,protected_ranges[i].size))return true;
 return false;
}
bool append(resource_record candidate){
 if(resource_count==resource_capacity)return false;
 candidate.conflict=protected_overlap(candidate.base,candidate.size);
 for(u32 i=0;i<resource_count;++i)if(intersects(candidate.base,candidate.size,resources[i].base,resources[i].size)){
  candidate.conflict=true;resources[i].conflict=true;
 }
 resources[resource_count++]=candidate;return true;
}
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
bool snapshot(function owner){
 const u32 identity=read32(owner,0),header=read32(owner,12);
 if(static_cast<u16>(identity)==0xffff)return true;
 const u8 kind=static_cast<u8>((header>>16)&0x7f);
 const u8 count=kind==0?6:kind==1?2:kind==2?1:0;
 if(!count || function_count==function_capacity)return false;
 function_record record{};record.owner=owner;record.identity=identity;record.header=header;record.bar_count=count;
 for(u8 index=0;index<count;++index)record.bars[index]=read32(owner,static_cast<u16>(16+index*4));
 const u16 command=read16(owner,4);if(command==0xffff)return false;
 write16(owner,4,static_cast<u16>(command&~7u));
 if(read16(owner,4)&7){write16(owner,4,command);return false;}
 resource_record candidates[6]{};u8 candidate_count=0;
 bool valid=true;
 for(u8 index=0;index<count && valid;++index){
  const u32 low=record.bars[index];if(low&1)continue;
  const u32 type=(low>>1)&3;if(type!=0 && type!=2){valid=false;break;}
  if(type==2 && index+1>=count){valid=false;break;}
  const u32 high=type==2?record.bars[index+1]:0;
  const u16 offset=static_cast<u16>(16+index*4);
  write32(owner,offset,0xffffffffu);if(type==2)write32(owner,offset+4,0xffffffffu);
  const u32 mask_low=read32(owner,offset)&~15u;
  const u32 mask_high=type==2?read32(owner,offset+4):0xffffffffu;
  write32(owner,offset,low);if(type==2)write32(owner,offset+4,high);
  if(read32(owner,offset)!=low || (type==2 && read32(owner,offset+4)!=high)){valid=false;break;}
  const u64 mask=(u64{mask_high}<<32)|mask_low,size=~mask+1;
  const u64 base=(u64{high}<<32)|(low&~15u);
  // A zero BAR is unimplemented. Every implemented aperture must have a
  // canonical power-of-two mask, aligned immutable base and fit in DMA32.
  if(!base){if(type==2)++index;continue;}
  if(!size || (size&(size-1)) || mask!=~(size-1) || (base&(size-1)) ||
     base>=dma32_physical_limit || size>dma32_physical_limit-base){valid=false;break;}
  candidates[candidate_count++]={owner,index,base,size,false};
  if(type==2)++index;
 }
 write16(owner,4,command);
 if(read16(owner,4)!=command || read32(owner,0)!=identity || read32(owner,12)!=header)valid=false;
 for(u8 index=0;index<count;++index)if(read32(owner,static_cast<u16>(16+index*4))!=record.bars[index])valid=false;
 if(!valid)return false;
 functions[function_count++]=record;
 for(u8 index=0;index<candidate_count;++index)if(!append(candidates[index]))return false;
 return true;
}
bool snapshot_unchanged(){
 if(state!=resource_state::ready)return false;
 if(q35_ecam && (read32({0,0,0},0)!=0x29c08086u || read32({0,0,0},0x60)!=q35_ecam_low ||
                  read32({0,0,0},0x64)!=q35_ecam_high))return false;
 for(u32 i=0;i<function_count;++i){
  const auto& record=functions[i];
  if(read32(record.owner,0)!=record.identity || read32(record.owner,0)!=record.identity ||
     read32(record.owner,12)!=record.header || read32(record.owner,12)!=record.header)return false;
  for(u8 index=0;index<record.bar_count;++index){
   const u16 offset=static_cast<u16>(16+index*4);
   if(read32(record.owner,offset)!=record.bars[index] || read32(record.owner,offset)!=record.bars[index])return false;
  }
 }
 return true;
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
bool memory_bar(function f,u8 index,bar& result){
 result={};if(index>=6 || !snapshot_unchanged())return false;
 for(u32 i=0;i<resource_count;++i){const auto& resource=resources[i];
  if(same(resource.owner,f) && resource.index==index && !resource.conflict){
   result={resource.base,resource.size,true};return true;
  }
 }
 return false;
}
bool resources_unchanged(function owner){
 bool accepted=false;
 for(u32 i=0;i<resource_count;++i)if(same(resources[i].owner,owner) && !resources[i].conflict)accepted=true;
 return accepted && snapshot_unchanged();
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
namespace {
struct reset_observer { u64 instance; volatile u8* status; bool bootstrap_pending; bool nvme; };
reset_observer reset_observers[device_max_grants];
bool stopped(const reset_observer& observer) {
    if (!observer.status) return false;
    if (!observer.nvme) return *observer.status == 0;
    // NVMe Base 2.0e: clearing CC.EN resets queues; CSTS.RDY=0 confirms
    // completion. This observer never configures or submits storage commands.
    auto* configuration = reinterpret_cast<volatile u32*>(observer.status);
    const u32 cc = configuration[0], csts = configuration[2];
    return cc != ~u32{0} && csts != ~u32{0} && !(cc & 1) && !(csts & 1);
}
pci::function device_function(u64 instance) {
    const u32 bdf = static_cast<u32>(instance - 1);
    return {static_cast<u8>(bdf >> 8), static_cast<u8>((bdf >> 3) & 31), static_cast<u8>(bdf & 7)};
}
u16 capability(pci::function function, u8 wanted) {
    if (!(pci::read16(function, 6) & 0x10)) return 0;
    u16 offset = static_cast<u16>(pci::read32(function, 0x34) & 0xff);
    for (u32 count = 0; offset && count < 48; ++count) {
        if (offset < 0x40 || offset > 0xfc || (offset & 3)) return 0;
        const u32 header = pci::read32(function, offset);
        if (static_cast<u8>(header) == wanted) return offset;
        offset = static_cast<u16>((header >> 8) & 0xff);
    }
    return 0;
}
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
bool observe_supported_reset(u64 instance, pci::function function,
                             const device_grants::description& resources, reset_observer* reserved) {
    const u32 identity = resources.configuration[0];
    const u16 product = static_cast<u16>(identity >> 16);
    const bool sound = product == 0x1059 && (resources.configuration[2] >> 16) == 0x0401;
    const bool nvme = (resources.configuration[2] >> 8) == 0x010802;
    if (!nvme && (static_cast<u16>(identity) != 0x1af4 ||
        (product != 0x1000 && product != 0x1041 && product != 0x1001 && product != 0x1042 && !sound))) return false;
    // A prior lifetime must have been disabled and unmapped. A BDF is not a
    // device-generation identity and must never authorize a cached pointer.
    reset_observer* available = reserved;
    if (!reserved) {
        for (const auto& observer : reset_observers) if (observer.instance == instance) return false;
        for (auto& observer : reset_observers) if (!observer.instance && !available) available = &observer;
    }
    if (!available) return false;
    if (nvme) {
        if (resources.bars[0].length < 4096) return false;
        const u64 address = pci::reset_mapping_begin +
            static_cast<u64>(available - reset_observers) * page_size;
        if (map_pci_device_page(address, resources.bars[0].physical) != memory_result::none) return false;
        *available = {instance, reinterpret_cast<volatile u8*>(address + 0x14), reserved != nullptr, true};
        return true;
    }
    if (!(pci::read16(function, 6) & 0x10)) return false;
    u32 offset = resources.configuration[0x34 / 4] & 0xff;
    for (u32 count = 0; offset && count < 48; ++count) {
        if (offset < 0x40 || offset > 0xf0 || (offset & 3)) return false;
        const u32 header = resources.configuration[offset / 4];
        if ((header & 0xff) == 9 && (header >> 24) == 1 && ((header >> 16) & 0xff) >= 16) {
            const u32 index = resources.configuration[offset / 4 + 1] & 0xff;
            const u64 start = resources.configuration[offset / 4 + 2];
            const u64 length = resources.configuration[offset / 4 + 3];
            if (index >= 6 || (start & 3) || length < 56 || start > resources.bars[index].length ||
                length > resources.bars[index].length - start) return false;
            const u64 physical = resources.bars[index].physical + start + 20;
            const u64 address = pci::reset_mapping_begin +
                static_cast<u64>(available - reset_observers) * page_size;
            if (map_pci_device_page(address, physical & ~(page_size - 1)) != memory_result::none) return false;
            auto* status = reinterpret_cast<volatile u8*>(address + (physical & (page_size - 1)));
            *available = {instance, status, reserved != nullptr, false}; return true;
        }
        offset = (header >> 8) & 0xff;
    }
    return false;
}
i64 inspect_device(u64 instance, u64 rights, device_grants::description& out, bool bootstrap) {
    out = {};
    const auto function = device_function(instance);
    const u32 identity = pci::read32(function, 0);
    if (static_cast<u16>(identity) == 0xffff) return device_no_device;
    // Display and the legacy ATA controller remain kernel-owned. Unused
    // network functions, modern-capable Virtio block, NVM Express controllers
    // and the exact modern Virtio audio function can be granted. Queue/protocol
    // handling stays in user space; other multimedia devices remain excluded.
    const u32 class_code = pci::read32(function, 8) >> 8, device_class = class_code >> 16;
    const u16 product = static_cast<u16>(identity >> 16);
    const bool block = class_code == 0x010802 || (device_class == 1 && static_cast<u16>(identity) == 0x1af4 &&
        (product == 0x1001 || product == 0x1042));
    const bool sound = (class_code >> 8) == 0x0401 && identity == 0x10591af4;
    // The first isolated profile admits native NVMe on the root bus. Virtio
    // transports that can bypass a platform IOMMU are not admitted as DMA
    // owners until their ACCESS_PLATFORM contract is implemented end to end.
    if (rights & device_right_dma) {
        if (!dma_isolation_active() && !dma_unisolated_compatibility_enabled()) return device_denied;
        if (dma_isolation_required() && (class_code != 0x010802 || function.bus)) return device_denied;
    }
    if ((device_class != 2 && !block && !sound) || (pci::read32(function, 12) & 0x7f0000)) return device_denied;
    if (bootstrap && (!block || rights != (device_right_query | device_right_mmio | device_right_dma)))
        return device_denied;
    // An unresolved reset or failed unmap also excludes a later MMIO-only
    // grant. Its old observer cannot be erased by changing requested rights.
    for (const auto& observer : reset_observers) if (observer.instance == instance) return device_no_device;
    const u16 command = pci::read16(function, 4);
    if (!bootstrap && (command & 4)) return device_busy;
    const u16 msi = capability(function, 5), msix = capability(function, 0x11);
    if (msi > 0xe8 || msix > 0xf4) return device_io;
    if ((msi && (pci::read16(function, msi + 2) & 1)) ||
        (msix && (pci::read16(function, msix + 2) & 0x8000))) return device_busy;
    reset_observer* reserved = nullptr;
    if (bootstrap) {
        // Reserve before the first hardware write. Any later inspection or
        // readback failure keeps this tombstone, even if no MMIO observer
        // could be mapped; ordinary grants cannot bypass the reset gate.
        for (auto& observer : reset_observers) if (!observer.instance && !reserved) reserved = &observer;
        if (!reserved) return device_resources;
        *reserved = {instance, nullptr, true, false};
        // Only the initial Files identity can reach this path, after the
        // grant store has excluded another owner. Pausing bus mastering is
        // not reset completion; user space must reset before first DMA.
        pci::write16(function, 4, static_cast<u16>((command & ~4u) | 0x400));
        const u16 paused = pci::read16(function, 4);
        if (paused == 0xffff || (paused & 4) || !(paused & 0x400)) return device_io;
    }
    bool mmio = false;
    for (u8 index = 0; index < 6; ++index) {
        pci::bar bar{};
        if (pci::memory_bar(function, index, bar) && !(bar.address & 4095) && !(bar.size & 4095)) {
            out.bars[index] = {bar.address, bar.size}; mmio = true;
        }
    }
    if ((rights & device_right_mmio) && !mmio) return device_no_device;
    const u32 route = pci::read32(function, 0x3c);
    out.irq = static_cast<u8>(route);
    out.irq_available = (route & 0xff00) && exclusive_irq(function, out.irq);
    if ((rights & device_right_irq) && !out.irq_available) return device_busy;
    if (!(rights & device_right_irq)) {
        // A polling grant cannot drive an unbound INTx line. MSI/MSI-X was
        // already checked disabled. Notification suppression is only a hint.
        pci::write16(function, 4, static_cast<u16>(pci::read16(function, 4) | 0x400));
        if (!(pci::read16(function, 4) & 0x400)) return device_io;
    }
    for (u32 word = 0; word < 64; ++word) out.configuration[word] = pci::read32(function, static_cast<u16>(word * 4));
    // Discovery exposes BAR types and capability offsets, not physical bases.
    for (u32 word = 4; word < 10; ++word) out.configuration[word] &= 15;
    out.configuration[12] = 0;
    if (msi) {
        out.configuration[msi / 4 + 1] = 0;
        if ((pci::read16(function, msi + 2) & 0x80) && msi <= 0xf4) out.configuration[msi / 4 + 2] = 0;
    }
    if ((rights & device_right_dma) && !observe_supported_reset(instance, function, out, reserved))
        return device_no_device;
    return 0;
}
}
i64 device_inspect(u64 instance, u64 rights, device_grants::description& out) {
    return inspect_device(instance, rights, out, false);
}
i64 device_bootstrap_inspect(u64 instance, u64 rights, device_grants::description& out) {
    return inspect_device(instance, rights, out, true);
}
bool device_memory_enable(u64 instance) {
    const auto function = device_function(instance);
    if (!pci::resources_unchanged(function)) return false;
    const u16 command = pci::read16(function, 4);
    pci::write16(function, 4, static_cast<u16>(command | 2));
    const u16 observed = pci::read16(function, 4);
    return observed != 0xffff && (observed & 2) != 0;
}
bool device_dma_start(u64 instance) {
    // Recheck at the hardware authority sink so a failed or absent remapper can
    // never be converted into PCI bus-master authority by another caller.
    if (!dma_isolation_active() && !dma_unisolated_compatibility_enabled()) return false;
    const auto function = device_function(instance);
    reset_observer* observed = nullptr;
    for (auto& observer : reset_observers) if (observer.instance == instance) observed = &observer;
    if (!observed || !observed->status || (observed->bootstrap_pending && !stopped(*observed))) return false;
    pci::write16(function, 4, static_cast<u16>(pci::read16(function, 4) | 6));
    const u16 command = pci::read16(function, 4);
    if (command == 0xffff || (command & 6) != 6) return false;
    observed->bootstrap_pending = false;
    return true;
}
bool device_dma_stop(u64 instance) {
    const auto function = device_function(instance);
    pci::write16(function, 4, static_cast<u16>(pci::read16(function, 4) & ~4u));
    if (pci::read16(function, 4) & 4) return false;
    // VirtIO 1.2 §2.4.1 forbids queue interaction after reset status reaches 0.
    // The user driver performs reset; this narrow lifecycle observer only
    // reads its completion. BME/PCIe Transactions Pending alone is not proof.
    for (const auto& observer : reset_observers)
        if (observer.instance == instance) return stopped(observer);
    return false;
}
void device_disable(u64 instance) {
    const auto function = device_function(instance);
    bool unresolved_bootstrap = false;
    // Read while memory decoding is still enabled. A failed bootstrap reset
    // must remain unavailable even when no new DMA object was allocated.
    for (const auto& observer : reset_observers) if (observer.instance == instance)
        unresolved_bootstrap = !observer.status || (observer.bootstrap_pending && !stopped(observer));
    pci::write16(function, 4, static_cast<u16>((pci::read16(function, 4) & ~6u) | 0x400));
    const u16 disabled = pci::read16(function, 4);
    if (disabled == 0xffff || (disabled & 6) || !(disabled & 0x400)) return;
    for (auto& observer : reset_observers) if (observer.instance == instance) {
        if (unresolved_bootstrap) return; // retain the observer as a quarantine record
        const u64 address = reinterpret_cast<u64>(observer.status) & ~(page_size - 1);
        // A failed unmap remains occupied and prevents future admission. No
        // caller can obtain a fresh grant backed by this old observer.
        if (unmap_pci_device_page(address) == memory_result::none) observer = {};
    }
}
bool device_irq_enable(u64 instance, u8 irq) {
    const auto function = device_function(instance);
    pci::write16(function, 4, static_cast<u16>(pci::read16(function, 4) & ~0x400u));
    const u16 command = pci::read16(function, 4);
    if (command == 0xffff || (command & 0x400)) return false;
    irq_unmask(irq);
    return true;
}
}
