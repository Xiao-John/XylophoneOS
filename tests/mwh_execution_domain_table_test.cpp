// SPDX-License-Identifier: Apache-2.0
#include "../src/kernel/core/execution_domain.hpp"
#include <assert.h>
#include <stdio.h>
int main() {
    xos::execution_bindings table{};
    for (unsigned i=0; i<16; ++i) {
        auto* item=table.reserve(i<8?1:2);
        assert(item && item->id==i+1); item->broker=i<8?1:2; item->target=100+i;
        if(i==7) assert(!table.reserve(1));
    }
    assert(!table.reserve(3));
    auto* old=table.find(4); assert(old); *old={};
    assert(!table.find(4) && !table.target(103));
    auto* replacement=table.reserve(3); assert(replacement && replacement->id==17);
    table.next_id=xos::u64{1}<<63; table.slots[0]={}; assert(!table.reserve(4));
    table.next_token=(xos::u64{1}<<63)-1;
    assert(table.issue_token()==(xos::u64{1}<<63)-1 && table.issue_token()==0 && table.issue_token()==0);
    printf("binding=%zu table=%zu\n",sizeof(xos::execution_binding),sizeof(table));
}
