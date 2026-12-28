// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Included in xos::pci. Each platform supplies its own configuration access.
namespace {
constexpr u32 function_capacity=1024,resource_capacity=4096;
struct function_record {
 function owner{};u32 identity=0,header=0,class_revision=0,bars[6]{};u8 bar_count=0;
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
bool snapshot(function owner, u64 mmio_limit = dma32_physical_limit){
 const u32 identity=read32(owner,0),header=read32(owner,12);
 if(static_cast<u16>(identity)==0xffff)return true;
 const u8 kind=static_cast<u8>((header>>16)&0x7f);
 const u8 count=kind==0?6:kind==1?2:kind==2?1:0;
 if(!count || function_count==function_capacity)return false;
 function_record record{};record.owner=owner;record.identity=identity;record.header=header;record.bar_count=count;
 record.class_revision=read32(owner,8);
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
  // canonical power-of-two mask, aligned immutable base and fit in the platform MMIO window.
  if(!base){if(type==2)++index;continue;}
  if(!size || (size&(size-1)) || mask!=~(size-1) || (base&(size-1)) ||
     base>=mmio_limit || size>mmio_limit-base){valid=false;break;}
  candidates[candidate_count++]={owner,index,base,size,false};
  if(type==2)++index;
 }
 write16(owner,4,command);
 if(read16(owner,4)!=command || read32(owner,0)!=identity || read32(owner,8)!=record.class_revision || read32(owner,12)!=header)valid=false;
 for(u8 index=0;index<count;++index)if(read32(owner,static_cast<u16>(16+index*4))!=record.bars[index])valid=false;
 if(!valid)return false;
 functions[function_count++]=record;
 for(u8 index=0;index<candidate_count;++index)if(!append(candidates[index]))return false;
 return true;
}
bool snapshot_unchanged(){
 if(state!=resource_state::ready)return false;
 if(!host_resources_unchanged())return false;
 for(u32 i=0;i<function_count;++i){
  const auto& record=functions[i];
  if(read32(record.owner,0)!=record.identity || read32(record.owner,0)!=record.identity ||
     read32(record.owner,8)!=record.class_revision || read32(record.owner,12)!=record.header || read32(record.owner,12)!=record.header)return false;
  for(u8 index=0;index<record.bar_count;++index){
   const u16 offset=static_cast<u16>(16+index*4);
   if(read32(record.owner,offset)!=record.bars[index] || read32(record.owner,offset)!=record.bars[index])return false;
  }
 }
 return true;
}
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
