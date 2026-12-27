// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../src/kernel/core/execution_domain.hpp"
#include <assert.h>
#include <stdio.h>
static_assert(static_cast<unsigned>(xos::execution_domain::operation::query) == 0);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::revoke) == 6);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::page_map) == 7);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::page_protect) == 8);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::page_remove) == 9);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::thread_pointer) == 10);
static_assert(xos::execution_domain::query_extended == 1);
static_assert(xos::execution_domain::feature_controlled_memory == 2);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::query_contexts) == 11);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::context_finish) == 15);
static_assert(sizeof(xos::execution_domain::context_seed) == 40);
static_assert(sizeof(xos::execution_domain::information_contexts) == 96);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::query_waits) == 16);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::wait_activity) == 20);
static_assert(sizeof(xos::execution_domain::wait_seed) == 64);
static_assert(sizeof(xos::execution_domain::information_waits) == 112);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::query_frames) == 21);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::context_snapshot) == 22);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::context_restore) == 23);
static_assert(sizeof(xos::execution_domain::information_frames) == 128);
static_assert(sizeof(xos::execution_domain::frame_state) == 768);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::query_interrupts) == 24);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::context_interrupt) == 25);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::receive_interrupts) == 26);
static_assert(sizeof(xos::execution_domain::information_interrupts) == 144);
static_assert(sizeof(xos::execution_domain::interrupt_event) == 144);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::query_deadlines) == 27);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::context_delay) == 28);
static_assert(static_cast<unsigned>(xos::execution_domain::event_kind::deadline_wait) == 3);
static_assert(sizeof(xos::execution_domain::information_deadlines) == 160);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::query_updates) == 29);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::word_update_wake) == 30);
static_assert(sizeof(xos::execution_domain::information_updates) == 176);
static_assert(sizeof(xos::execution_domain::update_seed) == 48);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::query_shared_pages) == 31);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::backing_create) == 32);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::page_share) == 33);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::backing_release) == 34);
static_assert(xos::execution_domain::feature_shared_pages == 256 && xos::execution_domain::share_writable == 1);
static_assert(sizeof(xos::execution_domain::information_shared_pages) == 192);
static_assert(xos::execution_domain::feature_initial_none == 512 && xos::execution_domain::map_initial_none == 1);
static_assert(xos::execution_domain::feature_updates == 128);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::query_processes) == 35);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::process_clone) == 36);
static_assert(static_cast<unsigned>(xos::execution_domain::operation::process_wait) == 37);
static_assert(xos::execution_domain::feature_processes == 1024 && xos::execution_domain::bind_process_child == 2);
static_assert(sizeof(xos::execution_domain::information_processes) == 208);
int main() {
    xos::execution_bindings table{};
    for (unsigned i=0; i<16; ++i) {
        auto* item=table.reserve(i<8?1:2);
        assert(item && item->id==i+1); item->broker=i<8?1:2; item->target=100+i;
        if(i==7) assert(!table.reserve(1));
    }
    assert(!table.reserve(3));
    auto* old=table.find(4); assert(old);
    old->process_child=true; old->clone_source=3; old->clone_token=19; old->copy_cursor=0x40000000;
    assert(table.copying_from(3)==old && table.process_child(103));
    *old={};
    assert(!table.copying_from(3) && !table.process_child(103));
    assert(!table.find(4) && !table.target(103));
    auto* replacement=table.reserve(3); assert(replacement && replacement->id==17);
    assert(!replacement->process_child && !replacement->clone_token && !replacement->copy_cursor &&
           !replacement->clone_source && !replacement->published_token);
    table.next_id=xos::u64{1}<<63; table.slots[0]={}; assert(!table.reserve(4));
    table.next_token=(xos::u64{1}<<63)-1;
    assert(table.issue_token()==(xos::u64{1}<<63)-1 && table.issue_token()==0 && table.issue_token()==0);
    xos::execution_request first{}, second{};
    first.binding=second.binding=1;
    assert(first.capture(table.issue_token(),10,20)==false); // exhausted global token
    assert(first.capture(100,10,20) && second.capture(101,12,20));
    first.delivered=true; first.copied=4096;
    assert(!first.capture(102,15,20));
    assert(second.token==101 && second.deadline_ns==32 && !second.delivered && second.copied==0);
    first.resume();
    assert(first.binding==1 && !first.trapped && !first.delivered && !first.token && !first.copied);
    assert(second.trapped && second.token==101);
    assert(!first.capture(102,~xos::u64{0}-10,20));
    assert(!first.trapped && !first.token);
    using xos::execution_domain::event_kind;
    first.interrupt_requested = true;
    assert(!first.capture(0,40,20,event_kind::running) && first.interrupt_requested);
    assert(first.capture(103,40,20,event_kind::running));
    assert(first.kind==event_kind::running && !first.interrupt_requested);
    assert(!first.capture(104,40,20,event_kind::word_wait) && first.kind==event_kind::running);
    first.resume();
    first.interrupt_requested = true;
    assert(first.capture(105,40,20) && first.kind==event_kind::syscall && !first.interrupt_requested);
    xos::execution_wait wait{};
    assert(!wait.claim());
    wait.parked=true;
    assert(wait.waiting_on_word());
    wait.wake_value=-14;
    assert(wait.claim() && !wait.claim() && wait.wake_value==-14);
    wait.parked = true;
    wait.kind = event_kind::deadline_wait;
    assert(!wait.waiting_on_word() && wait.claim() && !wait.claim());
    first.resume();
    assert(first.capture(106, 50, 20, event_kind::deadline_wait));
    assert(first.kind == event_kind::deadline_wait && first.deadline_ns == 70);
    printf("binding=%zu table=%zu\n",sizeof(xos::execution_binding),sizeof(table));
}
