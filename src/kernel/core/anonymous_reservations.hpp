// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/types.hpp>
#include <xos/vm_abi.hpp>
#include "vm_areas.hpp"

namespace xos::anonymous_vm {
constexpr u64 arena_begin = 0x100000000000ull;
constexpr u64 arena_end = 0x200000000000ull;
constexpr u64 page = 4096;
constexpr u64 max_alignment = 1ull << 40;
constexpr u64 max_reservation = 4ull << 40;
constexpr u64 max_total = 8ull << 40;
constexpr u32 max_fragments = vma::anonymous_limit;
constexpr u32 max_page_batch = 4096;
constexpr i64 invalid = -1, resources = -4, collision = -7, closing = -8;
using request = xos::vm_request;
struct region { u64 begin, end; };

// Compatibility policy facade over the process's unified address-area map.
// Anonymous operations can never rewrite image/stack/TLS/shared/device owners.
class reservations {
    vma::map areas_;
    static bool aligned(u64 n, u64 a) { return (n & (a - 1)) == 0; }
    static bool interval(u64 address, u64 length) {
        return vma::map::valid(address,length) && address>=arena_begin && address<arena_end && length<=arena_end-address;
    }
    static bool valid_reserve(u64 hint, u64 length, u64 alignment, bool exact) {
        return length && aligned(length,page) && length<=max_reservation && alignment>=page &&
            alignment<=max_alignment && !(alignment & (alignment-1)) &&
            (!hint || (aligned(hint,page) && hint>=arena_begin && hint<arena_end)) &&
            (!exact || (hint && aligned(hint,alignment) && interval(hint,length)));
    }
public:
    vma::map& areas() { return areas_; }
    const vma::map& areas() const { return areas_; }
    u32 count() const { return areas_.count(vma::kind::anonymous); }
    u64 bytes() const { return areas_.bytes(vma::kind::anonymous); }
    vm_capacity_info capacity_info(u32 demand_zero_resident = 0) const {
        vm_capacity_info result{};
        result.version=vm_abi_version; result.size=sizeof(result);
        result.anonymous_limit=vma::anonymous_limit; result.other_limit=vma::other_limit;
        result.page_size=page; result.arena_begin=arena_begin; result.arena_end=arena_end;
        result.maximum_reservation=max_reservation; result.maximum_reserved=max_total;
        result.maximum_alignment=max_alignment; result.maximum_page_batch=max_page_batch;
        result.map_storage_bytes=sizeof(vma::map);
        result.anonymous_committed_bytes = u64{demand_zero_resident} * page;
        for(u32 i=0;i<areas_.size();++i) {
            const auto a=areas_.at(i);
            const u64 length=a.end-a.begin;
            if(a.type==vma::kind::anonymous) {
                ++result.anonymous_used; result.anonymous_reserved_bytes+=length;
                if(a.committed)result.anonymous_committed_bytes+=length;
            } else {
                ++result.other_used; result.other_reserved_bytes+=length;
                if (a.type == vma::kind::pager) result.other_committed_bytes += u64{a.pager_resident} * page;
                else if(a.committed)result.other_committed_bytes+=length;
            }
        }
        return result;
    }
    region at(u32 index) const {
        for(u32 i=0;i<areas_.size();++i) {const auto a=areas_.at(i);if(a.type==vma::kind::anonymous) {if(!index)return {a.begin,a.end};--index;}}
        return {};
    }
    bool contains(u64 begin,u64 length) const { return interval(begin,length) && areas_.contains(begin,length,vma::kind::anonymous); }
    bool needs_split(u64 begin,u64 length) const {
        if(!interval(begin,length))return false;
        const auto a=areas_.find(begin);return a.type==vma::kind::anonymous && a.begin<begin && a.end>begin+length;
    }
    bool can_unmap(u64 begin,u64 length) const { return interval(begin,length) && areas_.can_erase(begin,length,vma::kind::anonymous); }
    void clear() { areas_.clear(); }
    void swap(reservations& other) { areas_.swap(other.areas_); }
    i64 reserve(u64 hint,u64 length,u64 alignment,bool exact) {
        if(!valid_reserve(hint,length,alignment,exact))return invalid;
        const u64 begin=exact?hint:areas_.find_gap(arena_begin,arena_end,length,alignment,hint);
        if(!begin)return resources;
        if(areas_.overlaps(begin,begin+length))return exact?collision:resources;
        if(bytes()>max_total-length)return resources;
        const auto result=areas_.insert({begin,begin+length,0,vma::kind::anonymous,0,false});
        return result?result:static_cast<i64>(begin);
    }
    i64 unmap(u64 begin,u64 length) {
        return interval(begin,length)?areas_.erase(begin,length,vma::kind::anonymous):invalid;
    }
    i64 enable_demand_zero(u64 begin, u64 length, u32 protection) {
        if (!interval(begin, length) || (protection != 1 && protection != 3)) return invalid;
        return areas_.change(begin, length, vma::kind::anonymous, 0, static_cast<u8>(protection),
                            false, false, vma::demand_zero_update::enable);
    }
    i64 check_pages(u64 begin, u64 length, u32 operation, u32 protection) const {
        if (!interval(begin, length) || operation < 2 || operation > 4) return invalid;
        return areas_.check_change(begin, length, vma::kind::anonymous, 0, static_cast<u8>(protection),
            operation != 4, operation == 3 && protection == 0,
            operation == 3 ? vma::demand_zero_update::preserve : vma::demand_zero_update::clear);
    }
    i64 stage_pages(u64 begin,u64 length,u32 operation,u32 protection) {
        if(!interval(begin,length))return invalid;
        if(operation==5)return unmap(begin,length);
        if(operation<2 || operation>4)return invalid;
        return areas_.change(begin,length,vma::kind::anonymous,0,static_cast<u8>(protection),
            operation!=4,operation==3 && protection==0,
            operation==3 ? vma::demand_zero_update::preserve : vma::demand_zero_update::clear);
    }
    i64 apply(const request& r,bool process_closing) {
        if(r.version!=1 || r.size!=sizeof(request) || r.reserved0 || r.reserved1 || r.reserved2)return invalid;
        if(r.operation==1) {
            if((r.flags & ~u32{1}) || r.protection || !valid_reserve(r.address,r.length,r.alignment,(r.flags&1)!=0))return invalid;
            return process_closing?closing:reserve(r.address,r.length,r.alignment,(r.flags&1)!=0);
        }
        if(r.operation==0) {
            if(r.flags || r.address || r.length || r.alignment || r.protection)return invalid;
            return process_closing?closing:0;
        }
        if(r.operation==5) {
            if(r.flags || r.alignment || r.protection || !interval(r.address,r.length))return invalid;
            return process_closing?closing:unmap(r.address,r.length);
        }
        return invalid;
    }
};
}
