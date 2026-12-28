// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/execution_domain.hpp>
#include <xos/sdk.hpp>
#include <xos/text.hpp>
#include <string.h>
#include "../../../src/user/mwh/page_update.hpp"
using namespace xos;
namespace ed = execution_domain;
static void check(bool ok, const char* what) {
    if (ok) return;
    sdk::write(2,"F11_FAIL ",9); sdk::write(2,what,strlen(what)); sdk::write(2,"\n",1);
    sdk::syscall(2,90); for (;;) {}
}
static void check_value(i64 actual,i64 expected,const char* what) {
    if(actual==expected)return;
    char digits[24];u32 size=0;
    u64 magnitude=actual<0?u64{0}-static_cast<u64>(actual):static_cast<u64>(actual);
    do {digits[size++]=static_cast<char>('0'+magnitude%10);magnitude/=10;}while(magnitude);
    if(actual<0)digits[size++]='-';
    sdk::write(2,"F11_ACTUAL ",11);
    while(size)sdk::write(2,&digits[--size],1);
    sdk::write(2,"\n",1);check(false,what);
}
static u64 now() { return static_cast<u64>(sdk::syscall(46)); }
static void pipe_send(u32 token,u64 value) {
    check(sdk::syscall(sys_pipe_write,token,reinterpret_cast<u64>(&value),8)==8,"pipe send");
}
static u64 pipe_read(u32 token) {
    u64 value=0; const u64 deadline=now()+3000000000ull;
    for (;;) {
        i64 r=sdk::syscall(sys_pipe_read,token,reinterpret_cast<u64>(&value),8);
        if (r==8) return value;
        check(now()<deadline,"pipe timeout"); sdk::syscall(3);
    }
}
static u64 fd_read(u32 fd) {
    u64 value=0; const u64 deadline=now()+3000000000ull;
    for (;;) {
        i64 r=sdk::read(fd,&value,8); if(r==8) return value;
        check(now()<deadline,"fd timeout"); sdk::syscall(3);
    }
}
#include "context_frames_broker.hpp"
#include "word_updates_broker.hpp"
static int word_broker(u64 binding,const char* mode) {
    const bool update = !strncmp(mode, "word_update", 11);
    const bool update_interrupt = !strcmp(mode, "word_update_interrupt");
    const bool update_same = !strcmp(mode, "word_update_same");
    if (update) check_update_profile();
    const bool delay = !strncmp(mode, "word_delay_", 11);
    const bool delay_timeout = !strcmp(mode, "word_delay_timeout");
    const bool delay_interrupt = !strcmp(mode, "word_delay_interrupt");
    const bool delay_exit = !strcmp(mode, "word_delay_broker_exit");
    constexpr u64 delay_ns = 250000000;
    if (delay) {
        ed::information_deadlines information{};
        check(ed::available_deadlines(information), "deadline ABI");
        auto query = ed::make_request(ed::operation::query_deadlines);
        check(ed::invoke(query, reinterpret_cast<u8*>(&information) + 1) ==
              static_cast<i64>(ed::result::address), "deadline query alignment");
        query.flags = 1;
        check(ed::invoke(query, &information) == static_cast<i64>(ed::result::shape), "deadline query flags");
        ed::information_interrupts previous{};
        check(ed::available_interrupts(previous), "previous interrupt ABI preserved");
    }
    const bool timeout=!strcmp(mode,"word_timeout");
    const bool long_wait=!strcmp(mode,"word_long");
    const bool unmap=!strcmp(mode,"word_unmap");
    const bool protect=!strcmp(mode,"word_protect");
    const bool broker_exit=!strcmp(mode,"word_broker_exit");
    const bool controller_exit=!strcmp(mode,"word_controller_exit");
    const bool multiple=update || !strcmp(mode,"word_multi");
    const bool interrupt_first=delay_interrupt || update_interrupt || !strcmp(mode,"word_interrupt_first");
    const bool wake_first=!strcmp(mode,"word_wake_first");
    const bool async=interrupt_first || wake_first;
    bool observed_interrupt=false;
    bool observed_running=false;
    if(async) {
        ed::information_interrupts information{};
        check(ed::available_interrupts(information),"word asynchronous ABI");
    }
    const u64 deadline=now()+50000000000ull;
    ed::event parent{},child{},second_child{};
    u64 parked_at=0;
    u32 exits=0;
    auto atomic=[&](u64 token,u32 kind,u32 value=0,u32 expected=0) {
        auto request=ed::make_request(ed::operation::word_atomic,binding,token);
        request.address=0x50030000;request.flags=kind;request.value=value;request.length=expected;
        return ed::invoke(request);
    };
    auto wake=[&](u64 token,u64 count) {
        auto request=ed::make_request(ed::operation::context_wake,binding,token);
        request.address=0x50030000;request.length=count;
        const auto result=ed::invoke(request);
        if(result<0)check_value(result,0,"word wake rejected");
        return result;
    };
    auto park=[&](u64 token,u64 address,u64 until,i64 timeout_value) {
        ed::wait_seed seed{1,sizeof(seed),0,address,until,7,0,wake_first?37:0,timeout_value,-14};
        auto request=ed::make_request(ed::operation::context_park,binding,token);
        request.buffer=reinterpret_cast<u64>(&seed);request.length=sizeof(seed);return ed::invoke(request);
    };
    for(;;) {
        ed::interrupt_event extended{};
        auto& event=extended.base;
        auto request=ed::make_request(async?ed::operation::receive_interrupts:ed::operation::receive,binding);
        i64 result=ed::invoke(request,async?static_cast<void*>(&extended):static_cast<void*>(&event));
        if(result==static_cast<i64>(ed::result::again)) {
            auto wait=ed::make_request(ed::operation::wait_activity,binding);
            wait.timeout_ns=deadline;
            const auto outcome=ed::invoke(wait);
            if(outcome==static_cast<i64>(ed::result::stale))break;
            check(outcome==0,"word broker blocking wait");continue;
        }
        if(result==static_cast<i64>(ed::result::stale))break;
        check(result==0,"word receive");
        auto complete=ed::make_request(ed::operation::complete,binding,event.token);
        if(async) check(event.version==2 && event.size==sizeof(extended) && !extended.reserved &&
                       !extended.reserved_tail,"word typed event");
        if(extended.kind!=ed::event_kind::syscall) {
            const bool first_wait_interrupt=interrupt_first && !observed_interrupt;
            check(async && !observed_running && event.target_tid==parent.target_tid && !event.number,
                  "word interrupt identity");
            for(const auto argument:event.arguments) check(!argument,"word interrupt has no syscall arguments");
            const auto previous_wait = delay ? ed::event_kind::deadline_wait : ed::event_kind::word_wait;
            check(extended.kind==(first_wait_interrupt?previous_wait:ed::event_kind::running),
                  "word capture kind reflects winner");
            ed::frame_state snapshot{};
            auto get=ed::make_request(ed::operation::context_snapshot,binding,event.token);
            get.buffer=reinterpret_cast<u64>(&snapshot);get.length=sizeof(snapshot);
            check(ed::invoke(get)==0,"word interrupt snapshot");
            if(wake_first) check(snapshot.rax==37,"word wake result preserved");
            complete.value=first_wait_interrupt?static_cast<u64>(-4):snapshot.rax;
            check(ed::invoke(complete)==0,"word interrupt complete");
            if(first_wait_interrupt) {
                auto again=ed::make_request(ed::operation::context_interrupt,binding);
                again.value=event.target_tid;
                check(ed::invoke(again)==0,"word retarget immediately after broker completion");
            } else observed_running=true;
            check(ed::invoke(complete)==static_cast<i64>(ed::result::stale),"word interrupt token once");
            observed_interrupt=true;
            continue;
        }
        if(event.number==56) {
            parent=event;
            alignas(16) const u64 initial[2]={7 | (u64{7}<<32),0};
            for(u32 i=0;i<(multiple?4u:3u);++i) {
                auto map=ed::make_request(ed::operation::page_map,binding,event.token);
                map.address=i==0?0x50010000:i==1?0x50020000:i==2?0x50030000:0x50021000;map.value=3;
                if(i==2) { map.buffer=reinterpret_cast<u64>(initial);map.length=sizeof(initial); }
                check(ed::invoke(map)==0,"word fixture map");
            }
            check(atomic(event.token,ed::word_load)==7,"atomic load");
            check(atomic(event.token,ed::word_exchange,9)==7,"atomic exchange");
            check(atomic(event.token,ed::word_compare_exchange,11,7)==9,"atomic CAS mismatch");
            check(atomic(event.token,ed::word_load)==9,"CAS mismatch unchanged");
            check(atomic(event.token,ed::word_compare_exchange,7,9)==9,"atomic CAS success");
            check(atomic(event.token,ed::word_load)==7,"CAS success published");
            check(atomic(event.token,ed::word_exchange,0xffffffffu)==7,"atomic u32 maximum store");
            check(atomic(event.token,ed::word_load)==4294967295ll,"atomic u32 maximum result");
            check(atomic(event.token,ed::word_compare_exchange,7,0xffffffffu)==4294967295ll,"atomic u32 maximum CAS");
            auto invalid=ed::make_request(ed::operation::word_atomic,binding,event.token);
            invalid.address=0x50030001;
            check(ed::invoke(invalid)==static_cast<i64>(ed::result::address),"atomic alignment");
            invalid.address=0x50030000;invalid.value=1;
            check(ed::invoke(invalid)==static_cast<i64>(ed::result::shape),"atomic load shape");
            auto protection=ed::make_request(ed::operation::page_protect,binding,event.token);
            protection.address=0x50030000;protection.value=1;
            check(ed::invoke(protection)==0 && atomic(event.token,ed::word_load)==7,"atomic readonly load");
            check(atomic(event.token,ed::word_exchange,9)==static_cast<i64>(ed::result::address),"atomic readonly store rejected");
            if (update) {
                ed::update_seed seed{1, sizeof(seed), 0, 0x50030000, 0x50030004, 7, 9, 0, 0};
                check(ed::invoke(update_request(binding, event.token, seed)) == static_cast<i64>(ed::result::address),
                      "update requires writable second word even with zero bounds");
            }
            protection.value=3;check(ed::invoke(protection)==0,"atomic restore writable");
            for(u32 i=0;i<(multiple?2u:1u);++i) {
                ed::context_seed seed{1,sizeof(seed),0,0x50021000+u64{i}*4096,0x50010000+u64{i}*16,0};
                auto prepare=ed::make_request(ed::operation::context_prepare,binding,event.token);
                prepare.buffer=reinterpret_cast<u64>(&seed);prepare.length=sizeof(seed);
                const auto tid=ed::invoke(prepare);check(tid>0,"word child prepare");
                auto start=ed::make_request(ed::operation::context_start,binding,event.token);start.value=tid;
                check(ed::invoke(start)==0,"word child start");
            }
            continue;
        }
        if(event.number==201) {
            if(!child.token)child=event;else {check(multiple && !second_child.token,"word child event once");second_child=event;}
            if(multiple && !second_child.token)continue;
            auto wait=ed::make_request(ed::operation::wait_activity,binding);
            check(ed::invoke(wait)==static_cast<i64>(ed::result::timeout),"delivered requests are not activity");
            check(atomic(event.token,ed::word_exchange,9)==7 && wake(event.token,1)==0,"wake before park");
            auto resume=ed::make_request(ed::operation::complete,binding,parent.token);resume.value=event.target_tid;
            check(ed::invoke(resume)==0,"word parent resume");continue;
        }
        if(event.number==200) {
            ed::wait_seed invalid_seed{1,sizeof(invalid_seed),1,0x50030000,ed::deadline_infinite,7,0,0,-110,-14};
            auto invalid=ed::make_request(ed::operation::context_park,binding,event.token);
            invalid.buffer=reinterpret_cast<u64>(&invalid_seed);invalid.length=sizeof(invalid_seed);
            check(ed::invoke(invalid)==static_cast<i64>(ed::result::shape),"park reserved seed");
            invalid_seed.reserved=0;invalid.length=63;
            check(ed::invoke(invalid)==static_cast<i64>(ed::result::shape),"park seed size");
            check(park(event.token,0x50030000,ed::deadline_infinite,-110)==static_cast<i64>(ed::result::again),"park expected changed");
            check(atomic(event.token,ed::word_exchange,7)==9,"word reset");
            check(park(event.token,0x50030000,0,-110)==static_cast<i64>(ed::result::timeout),"park elapsed deadline");
            check(park(event.token,0x50030001,ed::deadline_infinite,-110)==static_cast<i64>(ed::result::address),"park alignment");
            parked_at=now();
            if (delay) {
                auto timer = ed::make_request(ed::operation::context_delay, binding, event.token);
                timer.address = 0x50030000;
                check(ed::invoke(timer) == static_cast<i64>(ed::result::shape), "deadline excludes word");
                timer.address = 0;
                check(ed::invoke(timer) == static_cast<i64>(ed::result::timeout), "expired delay keeps token");
                timer.timeout_ns = delay_timeout ? parked_at + delay_ns : ed::deadline_infinite;
                timer.value = 73;
                check(ed::invoke(timer) == 0, "deadline accepted");
                check(ed::invoke(timer) == static_cast<i64>(ed::result::stale), "deadline token consumed");
                check(wake(child.token, 1) == 0, "word wake excludes deadline wait");
                if (delay_exit) return 0;
            } else {
                check(park(event.token,0x50030000,timeout?parked_at+50000000ull:ed::deadline_infinite,-110)==0,"parent park");
            }
            check(ed::invoke(complete)==static_cast<i64>(ed::result::stale),"park consumes token");
            if(async) {
                auto interrupt=ed::make_request(ed::operation::context_interrupt,binding);
                interrupt.value=~u64{0};
                check(ed::invoke(interrupt)==static_cast<i64>(ed::result::stale),"word unknown interrupt TID");
                if(wake_first) check(wake(child.token,1)==1,"word wake claims before interrupt");
                interrupt.value=event.target_tid;
                check(ed::invoke(interrupt)==0,"word interrupt requested");
                if(interrupt_first) {
                    check(ed::invoke(interrupt)==0,"word duplicate request coalesces");
                    check(wake(child.token,1)==0,"word interrupted wait cannot wake");
                    ed::event old{};
                    check(ed::invoke(ed::make_request(ed::operation::receive,binding),&old)==
                          static_cast<i64>(ed::result::again),"old receive excludes interrupt");
                }
            }
            if(broker_exit)return 0;
            if(controller_exit) {
                const u64 ack=2;check(sdk::write(1,&ack,8)==8,"word controller ack");
                auto wait=ed::make_request(ed::operation::wait_activity,binding);wait.timeout_ns=deadline;
                check(ed::invoke(wait)==static_cast<i64>(ed::result::stale),"controller retires broker wait");return 0;
            }
            if(multiple) {
                const u64 second = update && !update_same ? 0x50030004 : 0x50030000;
                check(park(child.token,second,ed::deadline_infinite,-110)==0,"second waiter");
                if (update) check_word_update(binding, second_child.token, event.token, second, update_interrupt);
                auto resume=ed::make_request(ed::operation::complete,binding,second_child.token);
                check(ed::invoke(resume)==0,"third context waker resume");
            } else if(timeout || long_wait) {
                check(park(child.token,0x50030004,parked_at+(long_wait?35000000000ull:200000000ull),0)==0,"child timed park");
                if(long_wait) { const u64 ack=2;check(sdk::write(1,&ack,8)==8,"long wait independent instance ack"); }
            } else {
                auto resume=ed::make_request(ed::operation::complete,binding,child.token);
                check(ed::invoke(resume)==0,"word child resume");
            }
            continue;
        }
        if(event.number==202) {
            if(long_wait)check(now()-parked_at>=35000000000ull,"park exceeds old watchdog");
            if(unmap || protect) {
                auto map=ed::make_request(unmap?ed::operation::page_remove:ed::operation::page_protect,binding,event.token);
                map.address=0x50030000;check(ed::invoke(map)==0,"invalidate parked mapping");
                map.action=unmap?ed::operation::page_map:ed::operation::page_protect;map.value=3;
                check(ed::invoke(map)==0,"same address reused");
            }
            check(wake(event.token,0)==0,"zero wake bound");
            const i64 expected_wake=update?0:multiple?(event.target_tid==second_child.target_tid?1:0):
                timeout || unmap || protect || async || delay?0:1;
            check(wake(event.token,1)==expected_wake,"word wake count");
            if(!multiple)for(u32 i=0;i<64;++i) {
                check_value(wake(event.token,0),0,"wake while peer executes");sdk::syscall(3);
            }
            if(!multiple || !expected_wake)check_value(wake(event.token,1),0,"word wake once");
            check(ed::invoke(complete)==0,"word waker resume");continue;
        }
        if(event.number==203) {
            if (delay_timeout) check(now() - parked_at >= delay_ns, "deadline did not complete early");
            const i64 expected=interrupt_first?-4:wake_first?37:delay_timeout?73:timeout?-110:unmap || protect?-14:0;
            check(static_cast<i64>(event.arguments[0])==expected,"word opaque resume result");
            if(wake_first) observed_interrupt=true; // The normal syscall can beat capture.
            if(multiple && !update) {
                check(wake(event.token,1)==1,"bounded wake leaves second waiter");
                check(wake(event.token,1)==0,"second waiter wakes once");
            }
            check(ed::invoke(complete)==0,"word parent validates result");continue;
        }
        check(event.number==60 && !event.arguments[0],"word Linux outcome");
        auto finish=ed::make_request(ed::operation::context_finish,binding,event.token);
        check(ed::invoke(finish)==0,"word context finish");++exits;
    }
    check(exits==(multiple?3u:2u),"word independent exits");
    if(async) check(observed_interrupt,"word interrupt finished");
    if (update) {
        constexpr char marker[] = "F13_WORD_UPDATE_PASS\n";
        sdk::write(2, marker, sizeof(marker) - 1);
    }
    if (delay) {
        constexpr char marker[] = "F13_DEADLINE_PASS\n";
        sdk::write(2, marker, sizeof(marker) - 1);
    }
    return 0;
}
// Keep each record in one console write, even with concurrent kernel traces.
template<usize n, usize count>
static void live_vm_record(const char (&label)[n], const i64 (&fields)[count]) {
    char line[n+21*count];
    usize length=n-1;
    memcpy(line,label,length);
    for(i64 value:fields) {
        line[length++]=' ';
        if(value<0)line[length++]='-';
        u64 magnitude=value<0?u64{0}-static_cast<u64>(value):static_cast<u64>(value);
        char digits[20];u32 size=0;
        do {digits[size++]=static_cast<char>('0'+magnitude%10);magnitude/=10;}while(magnitude);
        while(size)line[length++]=digits[--size];
    }
    line[length++]='\n';
    check_value(sdk::write(2,line,length),static_cast<i64>(length),"live VM record");
}
#include "shared_pages_broker.hpp"
#include "controlled_processes_broker.hpp"
#include "controlled_images_broker.hpp"
#include "controlled_views_broker.hpp"
// The parent runs only userspace instructions between its initial clone trap
// and final exit. A separately trapped child authenticates every VM operation.
static int live_vm_broker(u64 binding,const char* mode) {
    constexpr u64 control=0x50030000, probe=0x52000000;
    const bool read_fault=!strcmp(mode,"live_vm_read_fault");
    const bool none_fault=!strcmp(mode,"live_vm_none_fault");
    const bool unmap_fault=!strcmp(mode,"live_vm_unmap_fault");
    const bool fault=read_fault || none_fault || unmap_fault;
    const u64 deadline=now()+8000000000ull;
    ed::event parent{},worker{};
    u32 exits=0;
    u32 step=0,rejections=0,old_protection=0,expected_word=0;
    auto word=[&](u64 token,u64 offset,u32 kind,u32 value=0) {
        auto request=ed::make_request(ed::operation::word_atomic,binding,token);
        request.address=control+offset;request.flags=kind;request.value=value;
        const auto result=ed::invoke(request);
        check(result>=0,"live VM control word");return static_cast<u32>(result);
    };
    auto progress=[&](u64 token) {
        const u32 before=word(token,0,ed::word_load);
        u32 after=before;
        while(after==before) {
            check(now()<deadline,"live VM parent heartbeat");sdk::syscall(3);
            after=word(token,0,ed::word_load);
        }
        check(word(token,20,ed::word_load)==0,"live VM parent data check");
        return after;
    };
    auto command=[&](u64 token,u32 number,u32 expected) {
        word(token,12,ed::word_exchange,expected);
        word(token,4,ed::word_exchange,number);
        while(word(token,8,ed::word_load)!=number) {
            check(now()<deadline,"live VM parent command acknowledgement");
            check(word(token,20,ed::word_load)==0,"live VM parent command data");sdk::syscall(3);
        }
        check_value(word(token,16,ed::word_load),expected,"live VM parent observed page contents");
        expected_word=expected;
    };
    auto page=[&](u64 token,ed::operation operation,u32 protection=0,u32 initial=0) {
        progress(token);
        ++step;
        auto request=ed::make_request(operation,binding,token);
        request.address=probe;request.value=protection;
        if(operation==ed::operation::page_map) {
            request.buffer=reinterpret_cast<u64>(&initial);request.length=sizeof(initial);
        }
        i64 submitted=0,observed=0;
        bool retried=false;
        const auto action=static_cast<i64>(operation);
        const auto outcome=mwh::update_page(request,[&](const ed::request& next) {
            submitted=ed::invoke(next);
            return submitted;
        },[&]() {
            retried=true;
            ++rejections;
            live_vm_record("F11_LIVE_VM_REJECT",{step,action,old_protection,protection,expected_word,submitted});
            sdk::yield();
            progress(token);
            auto load=ed::make_request(ed::operation::word_atomic,binding,token);
            load.address=probe;load.flags=ed::word_load;
            observed=ed::invoke(load);
            check_value(observed,old_protection?static_cast<i64>(expected_word):static_cast<i64>(ed::result::address),
                        "live VM restored mapping");
            check(now()<deadline,"live VM recovery deadline");
            return true;
        });
        check_value(outcome,0,operation==ed::operation::page_map?"live VM map with computing peer":
                    operation==ed::operation::page_protect?"live VM protect with computing peer":
                    "live VM remove with computing peer");
        progress(token);
        if(retried)live_vm_record("F11_LIVE_VM_RECOVERED",{step,action,old_protection,protection,observed,outcome});
        old_protection=protection;
        if(operation==ed::operation::page_map)expected_word=initial;
    };
    for(;;) {
        ed::event event{};
        const auto result=ed::invoke(ed::make_request(ed::operation::receive,binding),&event);
        if(result==static_cast<i64>(ed::result::again)) {
            auto wait=ed::make_request(ed::operation::wait_activity,binding);wait.timeout_ns=deadline;
            const auto waited=ed::invoke(wait);
            if(waited==static_cast<i64>(ed::result::stale))break;
            check_value(waited,0,"live VM broker wait");continue;
        }
        if(result==static_cast<i64>(ed::result::stale))break;
        check_value(result,0,"live VM receive");
        if(event.number==56) {
            parent=event;
            const u64 setup_addresses[]={0x50010000ull,0x50020000ull,control};
            for(u64 address:setup_addresses) {
                auto map=ed::make_request(ed::operation::page_map,binding,event.token);
                map.address=address;map.value=3;check_value(ed::invoke(map),0,"live VM setup map");
            }
            ed::context_seed seed{1,sizeof(seed),0,0x50021000,0x50010000,0};
            auto prepare=ed::make_request(ed::operation::context_prepare,binding,event.token);
            prepare.buffer=reinterpret_cast<u64>(&seed);prepare.length=sizeof(seed);
            const auto tid=ed::invoke(prepare);check(tid>0,"live VM worker prepare");
            auto start=ed::make_request(ed::operation::context_start,binding,event.token);start.value=tid;
            check_value(ed::invoke(start),0,"live VM worker start");continue;
        }
        if(event.number==301) {
            check(!worker.token && parent.token && event.target_tid!=parent.target_tid,"live VM independent worker trap");
            worker=event;
            auto resume=ed::make_request(ed::operation::complete,binding,parent.token);resume.value=event.target_tid;
            check_value(ed::invoke(resume),0,"live VM parent compute resume");
            progress(worker.token);
            sdk::write(2,"F11_LIVE_VM_HEARTBEAT\n",22);
            auto finish_updates=[&](u32 number) {
                live_vm_record("F11_LIVE_VM_COUNTS",{step,rejections});
                word(worker.token,4,ed::word_exchange,number);
            };
            auto map_and_write=[&](u32 initial,u32 updated) {
                page(worker.token,ed::operation::page_map,1,initial);
                command(worker.token,1,initial);
                page(worker.token,ed::operation::page_protect,3);
                command(worker.token,2,updated); // Populate a real writable TLB entry.
            };
            // A heartbeat can precede preemption. Exercise same-address reuse
            // before each terminal fault so remote coverage spans several maps.
            if(fault) {
                for(u32 cycle=1;cycle<=3;++cycle) {
                    map_and_write(0x13579bdfu+cycle,0x2468ace0u+cycle);
                    page(worker.token,ed::operation::page_remove);
                }
            }
            map_and_write(0x13579bdf,0x2468ace0);
            page(worker.token,ed::operation::page_protect,1);
            if(read_fault) { finish_updates(7);continue; }
            page(worker.token,ed::operation::page_protect,0);
            if(none_fault) { finish_updates(6);continue; }
            page(worker.token,ed::operation::page_protect,5);
            command(worker.token,3,0x2468ace0);
            page(worker.token,ed::operation::page_protect,3);
            command(worker.token,4,0xa55a1234);
            page(worker.token,ed::operation::page_remove);
            if(unmap_fault) { finish_updates(6);continue; }
            page(worker.token,ed::operation::page_map,1,0x76543210);
            command(worker.token,8,0x76543210);
            page(worker.token,ed::operation::page_protect,3);
            command(worker.token,9,0xfedcba98);
            page(worker.token,ed::operation::page_remove);
            // The isolated probe PT is now empty. Repeat same-address creation
            // and removal to exercise real table retirement and reuse.
            for(u32 cycle=0;cycle<16;++cycle) {
                page(worker.token,ed::operation::page_map,3,0x31415926u+cycle);
                command(worker.token,10+cycle,0x31415926u+cycle);
                page(worker.token,ed::operation::page_remove);
            }
            sdk::write(2,"F11_LIVE_VM_UPDATES_PASS\n",25);
            finish_updates(5);continue;
        }
        check(event.number==60 && event.arguments[0]==0,"live VM target exit");
        auto finish=ed::make_request(ed::operation::context_finish,binding,event.token);
        check_value(ed::invoke(finish),0,"live VM context finish");++exits;
        if(exits==1) {
            check(event.target_tid==parent.target_tid,"live VM parent finishes before held worker");
            auto resume=ed::make_request(ed::operation::complete,binding,worker.token);
            check_value(ed::invoke(resume),0,"live VM worker finish resume");
        }
    }
    check(fault?exits==0:exits==2,"live VM independent exits or revoked mapping fault");
    return 0;
}
static int context_broker(u64 binding,const char* mode) {
    const bool main_first=!strcmp(mode,"contexts_main_first");
    const bool broker_exit=!strcmp(mode,"contexts_broker_exit");
    const bool controller_exit=!strcmp(mode,"contexts_controller_exit");
    const bool timeout=!strcmp(mode,"contexts_timeout");
    const bool automatic_abort=!strcmp(mode,"contexts_auto_abort");
    const bool revoke=!strcmp(mode,"contexts_revoke");
    const bool group_exit=!strcmp(mode,"contexts_group_exit");
    const bool final_status=!strcmp(mode,"contexts_final_status");
    const u64 deadline=now()+10000000000ull;
    ed::event parent{},held{};
    u64 child_tid=0,spare_tid=0;
    u32 exits=0;
    for(;;) {
        ed::event event{};
        i64 got=ed::invoke(ed::make_request(ed::operation::receive,binding),&event);
        if(got==static_cast<i64>(ed::result::again)) { check(now()<deadline,"context event timeout");sdk::syscall(3);continue; }
        if(got==static_cast<i64>(ed::result::stale))break;
        check(got==0,"context event");
        auto complete=ed::make_request(ed::operation::complete,binding,event.token);
        if(event.number==56) {
            parent=event;
            alignas(16) static u64 tcb[2];
            for(u32 index=0;index<2;++index) {
                tcb[0]=index?0x50010000:0x50000000; tcb[1]=0;
                auto map=ed::make_request(ed::operation::page_map,binding,event.token);
                map.address=tcb[0];map.buffer=reinterpret_cast<u64>(tcb);map.length=sizeof(tcb);map.value=3;
                check(ed::invoke(map)==0,"context TCB map");
            }
            for(u32 index=0;index<2;++index) {
                auto map=ed::make_request(ed::operation::page_map,binding,event.token);
                map.address=0x50020000+u64{index}*4096;map.value=3;
                check(ed::invoke(map)==0,"context stack map");
            }
            auto fs=ed::make_request(ed::operation::thread_pointer,binding,event.token);
            fs.address=0x50000000;check(ed::invoke(fs)==0,"parent FS");
            ed::context_seed seed{1,sizeof(seed),0,0x50021000,0x50010000,0};
            auto prepare=ed::make_request(ed::operation::context_prepare,binding,event.token);
            prepare.buffer=reinterpret_cast<u64>(&seed);prepare.length=sizeof(seed);
            seed.stack=1;
            check(ed::invoke(prepare)==static_cast<i64>(ed::result::address),"bad context stack");
            seed.stack=0x50021000;seed.reserved=1;
            check(ed::invoke(prepare)==static_cast<i64>(ed::result::shape),"context seed reserved");seed.reserved=0;
            seed.version=2;
            check(ed::invoke(prepare)==static_cast<i64>(ed::result::shape),"context seed version");seed.version=1;
            seed.size=39;
            check(ed::invoke(prepare)==static_cast<i64>(ed::result::shape),"context seed size");seed.size=sizeof(seed);
            seed.thread_pointer=0x50010001;
            check(ed::invoke(prepare)==static_cast<i64>(ed::result::address),"context FS alignment");
            seed.thread_pointer=0x40000000;
            check(ed::invoke(prepare)==static_cast<i64>(ed::result::address),"context FS readonly");seed.thread_pointer=0x50010000;
            i64 first=ed::invoke(prepare);check(first>0,"context prepare");
            auto action=ed::make_request(ed::operation::context_abort,binding,event.token);action.value=static_cast<u64>(first);
            check(ed::invoke(action)==0,"context abort");
            check(ed::invoke(action)==static_cast<i64>(ed::result::stale),"abort stale TID");
            i64 second=ed::invoke(prepare);check(second>first,"context TID no reuse");child_tid=static_cast<u64>(second);
            action.action=ed::operation::context_start;action.value=child_tid;
            seed.stack=0x50022000;
            i64 reserved=ed::invoke(prepare);check(reserved>second,"second reservation");spare_tid=static_cast<u64>(reserved);
            check(ed::invoke(prepare)==static_cast<i64>(ed::result::resources),"context limit");
            auto protect=ed::make_request(ed::operation::page_protect,binding,event.token);
            protect.address=0x50020000;protect.value=1;
            check(ed::invoke(protect)==0,"reserved stack readonly");
            check(ed::invoke(action)==static_cast<i64>(ed::result::address),"start rechecks stack");
            protect.value=3;check(ed::invoke(protect)==0,"reserved stack writable");
            check(ed::invoke(action)==0,"context start");
            check(ed::invoke(action)==static_cast<i64>(ed::result::state),"context start once");
            action.action=ed::operation::context_abort;
            check(ed::invoke(action)==static_cast<i64>(ed::result::state),"started context abort rejected");
            if(revoke || group_exit) {
                auto stop=ed::make_request(revoke?ed::operation::revoke:ed::operation::complete,binding,revoke?0:event.token);
                if(group_exit) { stop.flags=ed::complete_exit;stop.value=23; }
                check(ed::invoke(stop)==0,"active group termination");
                check(ed::invoke(action)==static_cast<i64>(ed::result::stale),"terminated group stale");
                return 0;
            }
            if(broker_exit)return 0;
            if(controller_exit || timeout) {
                if(controller_exit) { const u64 trapped=2;check(sdk::write(1,&trapped,8)==8,"contexts controller ack"); }
                while(ed::invoke(ed::make_request(ed::operation::receive,binding),&held)!=static_cast<i64>(ed::result::stale)) {
                    check(now()<deadline,"contexts cancellation timeout");sdk::syscall(3);
                }
                return 0;
            }
            if(!automatic_abort) { action.value=static_cast<u64>(reserved);check(ed::invoke(action)==0,"spare reservation abort"); }
            // Keep the parent's delivered syscall pending until the child traps.
            continue;
        }
        if(event.number==101) {
            check(event.target_tid==child_tid,"nonprimary event TID");
            check(!held.token,"child event once"); held=event;
            if(automatic_abort) {
                auto wrong_source=ed::make_request(ed::operation::context_start,binding,event.token);wrong_source.value=spare_tid;
                check(ed::invoke(wrong_source)==static_cast<i64>(ed::result::state),"reservation source token ownership");
            }
            auto parent_complete=ed::make_request(ed::operation::complete,binding,parent.token);
            parent_complete.value=child_tid;check(ed::invoke(parent_complete)==0,"parent resume while child pending");
            check(ed::invoke(parent_complete)==static_cast<i64>(ed::result::stale),"parent token stale");
            continue;
        }
        if(event.number==100) {
            check(event.target_tid==parent.target_tid && held.token,"parent progresses with delivered child");
            auto expired=ed::make_request(ed::operation::context_start,binding,event.token);expired.value=spare_tid;
            check(ed::invoke(expired)==static_cast<i64>(ed::result::stale),"unpublished reservation reclaimed");
            auto child_complete=ed::make_request(ed::operation::complete,binding,held.token);
            child_complete.value=0;
            if(main_first) {
                // Child stays trapped while the parent resumes and exits.
                held.arguments[0]=event.token;
                check(ed::invoke(complete)==0,"parent step resume");
            } else {
                check(ed::invoke(child_complete)==0,"child resume");
                held.arguments[0]=event.token;
            }
            continue;
        }
        check(event.number==60 && event.arguments[0]==0,"context Linux outcome");
        auto finish=ed::make_request(ed::operation::context_finish,binding,event.token);
        finish.value=0x100000000ull;
        check(ed::invoke(finish)==static_cast<i64>(ed::result::shape),"context finish i32");
        finish.value=final_status?static_cast<u64>(static_cast<i64>(-17)):0;
        check(ed::invoke(finish)==0,"context finish");
        check(ed::invoke(finish)==static_cast<i64>(ed::result::stale),"finished token stale");
        ++exits;
        if(exits==1) {
            auto resume=ed::make_request(ed::operation::complete,binding,
                main_first?held.token:held.arguments[0]);
            check(ed::invoke(resume)==0,"surviving peer resume");
        }
    }
    check(exits==2,"two independent exits");
    return 0;
}
static int broker(const char* mode) {
    const u64 binding=fd_read(0);
    if(!binding) return 0;
    auto request=ed::make_request(ed::operation::confirm,binding);
    check(ed::invoke(request)==0,"confirm");
    const u64 ack=1; check(sdk::write(1,&ack,8)==8,"ack");
    if (!strcmp(mode,"broker_exit_building")) return 0;
    if (!strcmp(mode, "foreign_probe")) {
        check_value(fd_read(0), 0, "process foreign shutdown");
        return 0;
    }
    if(!strncmp(mode,"process_",8))return controlled_processes::broker(binding,mode);
    if (!strncmp(mode, "image_", 6)) return controlled_images::broker(binding, mode);
    if (!strncmp(mode, "view_", 5)) return controlled_views::serve(binding, mode);
    if(!strncmp(mode,"shared_pages",12))return shared_pages::broker(binding,mode);
    if(!strcmp(mode,"context_frames"))return frame_broker(binding);
    if(!strncmp(mode,"word_",5))return word_broker(binding,mode);
    if(!strncmp(mode,"live_vm",7))return live_vm_broker(binding,mode);
    if(!strncmp(mode,"contexts",8))return context_broker(binding,mode);
    const u64 deadline=now()+4000000000ull;
    for (;;) {
        ed::event event{};
        request=ed::make_request(ed::operation::receive,binding);
        i64 result=ed::invoke(request,reinterpret_cast<void*>(1));
        if (result==static_cast<i64>(ed::result::again)) { check(now()<deadline,"receive timeout"); sdk::syscall(3); continue; }
        if (result==static_cast<i64>(ed::result::stale)) return 0;
        check(result==static_cast<i64>(ed::result::address),"receive bad output");
        check(ed::invoke(request,&event)==0,"receive preserved");
        check(ed::invoke(request,&event)==static_cast<i64>(ed::result::state),"receive once");
        if (!strcmp(mode, "normal") && event.number == 60) {
            auto timer = ed::make_request(ed::operation::context_delay, binding, event.token);
            check(ed::invoke(timer) == static_cast<i64>(ed::result::state), "delay needs a context binding");
            auto update = ed::make_request(ed::operation::word_update_wake, binding, event.token);
            check(ed::invoke(update) == static_cast<i64>(ed::result::state), "update needs a context binding");
        }
        if (!strcmp(mode,"broker_exit")) return 0;
        if (!strcmp(mode,"controller_exit")) {
            const u64 trapped=2;check(sdk::write(1,&trapped,8)==8,"trapped ack");
            while(ed::invoke(ed::make_request(ed::operation::receive,binding),&event)!=static_cast<i64>(ed::result::stale)) {
                check(now()<deadline,"controller revoke timeout");sdk::syscall(3);
            }
            return 0;
        }
        if (!strcmp(mode,"timeout")) {
            while (ed::invoke(ed::make_request(ed::operation::receive,binding),&event)!=static_cast<i64>(ed::result::stale)) {
                check(now()<deadline,"trap timeout expiry"); sdk::syscall(3);
            }
            return 0;
        }
        auto complete=ed::make_request(ed::operation::complete,binding,event.token);
        if (event.number==60) {
            complete.flags=ed::complete_exit; complete.value=event.arguments[0];
            check(ed::invoke(complete)==0,"complete exit");
            check(ed::invoke(complete)==static_cast<i64>(ed::result::stale),"exit stale"); return 0;
        }
        if (!strcmp(mode,"pages_tls") && event.number==10) {
            alignas(16) static const u64 tcb[2] = {0x50000000ull,0x4653544c53504153ull};
            auto map=ed::make_request(ed::operation::page_map,binding,event.token);
            map.address=0x50000000ull; map.buffer=reinterpret_cast<u64>(tcb);
            map.length=sizeof(tcb); map.value=7;
            check(ed::invoke(map)==static_cast<i64>(ed::result::shape),"reject W+X page map");
            map.value=3;
            check(ed::invoke(map)==0,"controlled page map");
            check(ed::invoke(map)==static_cast<i64>(ed::result::state),"reject duplicate page map");
            auto protect=ed::make_request(ed::operation::page_protect,binding,event.token);
            protect.address=0x50000000ull; protect.value=7;
            check(ed::invoke(protect)==static_cast<i64>(ed::result::shape),"reject W+X protection");
            protect.value=1;
            check(ed::invoke(protect)==0,"controlled page read-only");
            protect.value=5; check(ed::invoke(protect)==0,"controlled page RX");
            protect.value=3; check(ed::invoke(protect)==0,"controlled page RW");
            auto tls=ed::make_request(ed::operation::thread_pointer,binding,event.token);
            tls.address=0x50000001ull;
            check(ed::invoke(tls)==static_cast<i64>(ed::result::address),"reject unaligned FS base");
            tls.address=0x50000000ull;
            check(ed::invoke(tls)==0,"controlled target FS base");
            complete.value=0;
        } else if (!strcmp(mode,"pages_tls") && event.number==11) {
            auto remove=ed::make_request(ed::operation::page_remove,binding,event.token);
            remove.address=0x50000000ull;
            check(ed::invoke(remove)==0,"controlled page remove");
            check(ed::invoke(remove)==static_cast<i64>(ed::result::address),"reject duplicate page remove");
            complete.value=0;
        } else if (event.number==0) {
            char bytes[8]={'M','W','H','C','O','P','Y','!'};
            auto copy=ed::make_request(ed::operation::copy,binding,event.token);
            copy.buffer=reinterpret_cast<u64>(bytes); copy.length=8; copy.flags=ed::copy_write;
            copy.address=(event.arguments[1] & ~u64{4095})+8192-4;
            check(ed::invoke(copy)==static_cast<i64>(ed::result::address),"cross-page reject");
            copy.flags=0; copy.length=4;
            check(ed::invoke(copy)==4 && bytes[0]==0 && bytes[3]==0,"cross-page unchanged");
            const char value[8]={'M','W','H','C','O','P','Y','!'};
            copy.flags=ed::copy_write; copy.length=8; copy.address=event.arguments[1];
            copy.buffer=reinterpret_cast<u64>(value);
            check(ed::invoke(copy)==8,"cross-page copyout");
            copy.flags=0; copy.buffer=reinterpret_cast<u64>(bytes);
            check(ed::invoke(copy)==8 && !memcmp(bytes,value,8),"copy roundtrip");
            complete.value=8;
        } else if (event.number==1) {
            char bytes[256]{}; check(event.arguments[2]<sizeof(bytes),"write limit");
            auto copy=ed::make_request(ed::operation::copy,binding,event.token);
            copy.buffer=reinterpret_cast<u64>(bytes); copy.length=event.arguments[2];
            check(ed::invoke(copy)==static_cast<i64>(ed::result::address),"bad target pointer");
            copy.address=event.arguments[1];
            check(ed::invoke(copy)==static_cast<i64>(copy.length),"copy from target");
            check(sdk::write(2,bytes,copy.length)==static_cast<i64>(copy.length),"proxy write");
            copy.flags=ed::copy_write;
            check(ed::invoke(copy)==static_cast<i64>(ed::result::address),"readonly target");
            complete.value=event.arguments[2];
        } else complete.value=static_cast<u64>(-38ll);
        if (!strcmp(mode,"quota")) {
            static char bytes[4096];
            auto copy=ed::make_request(ed::operation::copy,binding,event.token);
            copy.address=event.arguments[1] & ~u64{4095}; copy.buffer=reinterpret_cast<u64>(bytes);
            u64 left=ed::request_copy_limit-event.arguments[2];
            while(left) { copy.length=left>4096?4096:left; check(ed::invoke(copy)==static_cast<i64>(copy.length),"copy quota fill"); left-=copy.length; }
            copy.length=1; check(ed::invoke(copy)==static_cast<i64>(ed::result::resources),"copy quota reject");
        }
        auto wrong=complete; ++wrong.token;
        check(ed::invoke(wrong)==static_cast<i64>(ed::result::stale),"wrong token");
        check(ed::invoke(complete)==0,"complete return");
        check(ed::invoke(complete)==static_cast<i64>(ed::result::stale),"complete once");
    }
}
struct setup { u64 broker, binding; u32 send, ack; const char* mode; u64 reserved_child = 0; };
static i64 bind_target(u64 target,void* context) {
    auto& s=*static_cast<setup*>(context);
    auto request=ed::make_request(ed::operation::bind);
    request.target_pid=target; request.broker_pid=s.broker; request.timeout_ns=!strcmp(s.mode,"timeout")?100000000ull:3000000000ull;
    if(!strncmp(s.mode,"contexts",8) || !strncmp(s.mode,"word_",5) || !strncmp(s.mode,"live_vm",7) || !strcmp(s.mode,"context_frames")) {request.flags=ed::bind_contexts;request.length=3;request.timeout_ns=!strcmp(s.mode,"contexts_timeout")?1000000000ull:10000000000ull;}
    if (!strncmp(s.mode, "process_", 8) || !strncmp(s.mode, "image_", 6) || !strncmp(s.mode, "view_", 5)) {
        request.flags = ed::bind_contexts;
        request.length = 2;
        request.timeout_ns = !strcmp(s.mode, "process_timeout") ? 1000000000ull : 10000000000ull;
        if (!strncmp(s.mode, "view_", 5)) request.timeout_ns = ed::timeout_limit_ns;
    }
    i64 bound=ed::invoke(request); check(bound>0,"bind"); s.binding=bound;
    check(sdk::syscall(sys_process_start,target,0)==process_error_state,"start requires confirmation");
    check(ed::invoke(ed::make_request(ed::operation::confirm,bound))==static_cast<i64>(ed::result::denied),"foreign broker");
    if(!strncmp(s.mode,"shared_pages",12))shared_pages::controller(s.binding);
    if(request.flags==ed::bind_contexts) {
        const ed::operation operations[]={ed::operation::context_prepare,ed::operation::context_start,
                                        ed::operation::context_abort,ed::operation::context_finish};
        for(auto operation:operations)
            check(ed::invoke(ed::make_request(operation,bound,1))==static_cast<i64>(ed::result::denied),"context foreign controller");
        const ed::operation frame_operations[]={ed::operation::context_snapshot,ed::operation::context_restore};
        for(auto operation:frame_operations)
            check(ed::invoke(ed::make_request(operation,bound,1))==static_cast<i64>(ed::result::denied),"frame foreign controller");
        if (!strncmp(s.mode, "word_update", 11)) {
            auto update = ed::make_request(ed::operation::word_update_wake, bound, 1);
            check(ed::invoke(update) == static_cast<i64>(ed::result::denied), "foreign controller update");
        }
        if (!strncmp(s.mode, "word_delay_", 11)) {
            auto timer = ed::make_request(ed::operation::context_delay, bound, 1);
            check(ed::invoke(timer) == static_cast<i64>(ed::result::denied), "foreign controller delay");
        }
        if(!strcmp(s.mode,"word_interrupt_first") || !strcmp(s.mode,"word_wake_first")) {
            auto interrupt=ed::make_request(ed::operation::context_interrupt,bound);
            interrupt.value=1;
            check(ed::invoke(interrupt)==static_cast<i64>(ed::result::denied),"interrupt foreign controller");
        }
    }
    check(sdk::syscall(sys_process_authority,target,1)==process_error_state,"bound authority frozen");
    pipe_send(s.send,bound); check(pipe_read(s.ack)==1,"confirmed ack");
    if (!strncmp(s.mode, "process_", 8))
        s.reserved_child = controlled_processes::reserve(s.broker, s.binding, s.send, s.ack);
    if (!strncmp(s.mode, "image_", 6))
        s.reserved_child = controlled_images::stage(s.broker, s.binding, s.send, s.ack, s.mode);
    if (!strncmp(s.mode, "view_", 5))
        s.reserved_child = controlled_views::reserve_view(s.broker, s.binding, s.send, s.ack);
    return 0;
}
static void run_one(const char* path,const char* mode) {
    pipe_handles input{},output{};
    check(sdk::syscall(sys_pipe_create,reinterpret_cast<u64>(&input))==0,"input pipe");
    check(sdk::syscall(sys_pipe_create,reinterpret_cast<u64>(&output))==0,"output pipe");
    sdk::spawn_options options{}; options.stdio[0]=input.read_token; options.stdio[1]=output.write_token;
    const char* args[]={"domain_probe","broker",mode};
    i64 child=sdk::spawn_file_options("/bin/domain_probe",3,args,options); check(child>0,"spawn broker");
    setup s{static_cast<u64>(child),0,input.write_token,output.read_token,mode};
    sdk::spawn_options target_options{}; target_options.prepare_child=bind_target; target_options.prepare_context=&s;
    const bool image = !strncmp(mode, "image_", 6);
    if (image)
        for (auto& fd : target_options.stdio) fd = -2;
    const char* target_args[]={path};
    i64 target=sdk::spawn_file_options(path,1,target_args,target_options);
    // Broker exit may invalidate the building target before start completes.
    if(!strcmp(mode,"controller_exit") || !strcmp(mode,"contexts_controller_exit") || !strcmp(mode,"word_controller_exit")) { check(pipe_read(s.ack)==2,"controller sees trap");return; }
    bool expect_kill=!strcmp(mode,"timeout") || !strcmp(mode,"broker_exit") || !strcmp(mode,"broker_exit_building") || !strcmp(mode,"killed") || !strcmp(mode,"contexts_broker_exit") || !strcmp(mode,"contexts_timeout") || !strcmp(mode,"contexts_revoke") || !strcmp(mode,"word_broker_exit") || !strcmp(mode,"live_vm_read_fault") || !strcmp(mode,"live_vm_none_fault") || !strcmp(mode,"live_vm_unmap_fault");
    if (!strcmp(mode, "word_delay_broker_exit")) expect_kill = true;
    if (image) {
        check(target > 0, "image original target");
        expect_kill = !strcmp(mode, "image_broker_exit");
        controlled_images::controller(s.reserved_child, s.send, s.ack, mode);
    }
    if (!strncmp(mode, "view_", 5)) {
        check(target > 0, "view start target");
        expect_kill = !strcmp(mode, "view_broker_exit") || !strcmp(mode, "view_parent_revoke");
        if (!expect_kill) controlled_views::watch(s.broker, s.binding, s.reserved_child, s.send, s.ack);
    }
    if (!strncmp(mode, "process_", 8)) {
        check(target > 0, "process start target");
        expect_kill = !strcmp(mode, "process_broker_exit") || !strcmp(mode, "process_timeout") ||
                      !strcmp(mode, "process_parent_revoke");
        if (!expect_kill && strcmp(mode, "process_revoke"))
            controlled_processes::controller(s.reserved_child, s.send, s.ack, mode);
    }
    const bool shared = !strncmp(mode, "shared_pages", 12);
    const bool shared_write = !strcmp(mode, "shared_pages_write_fault");
    const bool shared_exec = !strcmp(mode, "shared_pages_exec_fault");
    const bool shared_fault = shared_write || shared_exec || !strcmp(mode, "shared_pages_none_fault");
    if (!strcmp(mode, "shared_pages_revoke")) expect_kill = true;
    const bool expect_fault=!strcmp(mode,"live_vm_read_fault") || !strcmp(mode,"live_vm_none_fault") || !strcmp(mode,"live_vm_unmap_fault");
    const i64 expected_code=!strcmp(mode,"contexts_group_exit")?23:!strcmp(mode,"contexts_final_status")?-17:0;
    if (!expect_kill || expect_fault || shared) check(target>0,"start target");
    if(!strcmp(mode,"word_long")) {
        check(pipe_read(s.ack)==2,"two parked contexts ready");
        const auto before=sdk::stats();
        run_one("/bin/write_exit","normal");
        const auto after=sdk::stats();
        check(before.tasks==after.tasks && before.completions==after.completions && before.free_pages==after.free_pages,
            "independent instance progresses during long wait");
    }
    if(target>0) {
        process_status status{}; check(sdk::wait(target,status)==0,"wait target");
        const u64 fault_address = shared_write ? shared_pages::readonly : 0x52000000ull;
        check((expect_fault || shared_fault) ? status.outcome==process_outcome::faulted && status.vector==14 &&
            status.address==fault_address && (!shared_exec || status.instruction==fault_address) :
            expect_kill ? status.outcome==process_outcome::killed :
            status.outcome==process_outcome::exited && status.code==expected_code,"target outcome");
        if (shared) {
            check(status.pid == static_cast<u64>(target), "shared status pid");
            live_vm_record("F14_SHARED_STATUS", {target, static_cast<i64>(status.outcome), status.code,
                static_cast<i64>(status.vector), static_cast<i64>(status.address), static_cast<i64>(status.instruction)});
        }
    }
    process_status broker_status{}; check(sdk::wait(child,broker_status)==0 && broker_status.code==0,"wait broker");
    const u32 tokens[]={input.read_token,input.write_token,output.read_token,output.write_token};
    for (u32 token : tokens)
        check(sdk::syscall(sys_pipe_close,token)==0,"close pipe");
}
static void capacity() {
    pipe_handles pipe{}; check(sdk::syscall(sys_pipe_create,reinterpret_cast<u64>(&pipe))==0,"capacity pipe");
    sdk::spawn_options options{};options.stdio[0]=pipe.read_token;
    const char* args[]={"domain_probe","broker","normal"};
    i64 broker=sdk::spawn_file_options("/bin/domain_probe",3,args,options);check(broker>0,"capacity broker");
    const auto before=sdk::stats();
    u64 ids[8]{};
    for(u32 i=0;i<9;++i) {
        i64 child=sdk::syscall(sys_process_create,0,0,0);check(child>0,"capacity child");
        auto request=ed::make_request(ed::operation::bind);request.target_pid=child;request.broker_pid=broker;request.timeout_ns=1000000000;
        i64 result=ed::invoke(request);
        if(i==8) { check(result==static_cast<i64>(ed::result::resources),"broker bound limit");check(sdk::syscall(sys_process_abort,child)==0,"abort unbound"); }
        else { check(result>0,"capacity bind");ids[i]=result; }
    }
    run_one("/bin/write_exit","normal"); // Another broker progresses while the first is full.
    for(u64 id:ids) check(ed::invoke(ed::make_request(ed::operation::revoke,id))==0,"revoke building");
    for(u32 i=0;i<10;++i) sdk::syscall(3);
    const auto after=sdk::stats();
    check(before.tasks==after.tasks && before.completions==after.completions && before.free_pages==after.free_pages,"building reclaim before controller exit");
    pipe_send(pipe.write_token,0);process_status status{};check(sdk::wait(broker,status)==0 && status.code==0,"capacity broker wait");
    sdk::syscall(sys_pipe_close,pipe.read_token);sdk::syscall(sys_pipe_close,pipe.write_token);
}
extern "C" int xos_user_main(const startup_info* startup) {
    const int argc=static_cast<int>(startup->argc);
    const auto* argv=reinterpret_cast<const char* const*>(startup->argv);
    if(argc>=3 && !strcmp(argv[1],"broker")) return broker(argv[2]);
    if (argc == 3 && !strcmp(argv[2], "process_budget")) {
        controlled_processes::run_budget(argv[1], argv[2]);
        return 0;
    }
    ed::information info{}; check(ed::available(info),"query feature");
    check(ed::available_extended(info),"query extended feature");
    ed::information_contexts contexts{};check(ed::available_contexts(contexts),"query contexts feature");
    ed::information_waits waits{};check(ed::available_waits(waits),"query waits feature");
    auto malformed=ed::make_request(ed::operation::query);malformed.flags=2;info.version=99;
    check(ed::invoke(malformed,&info)==static_cast<i64>(ed::result::shape) && info.version==99,"query unchanged");
    if(argc==2 && !strcmp(argv[1],"capacity")) {capacity();sdk::write(2,"F11_DOMAIN_PASS\n",16);return 0;}
    if(argc==2 && (!strcmp(argv[1],"stress") || !strcmp(argv[1],"contexts_stress") || !strcmp(argv[1],"word_stress"))) {
        const bool contexts_stress=!strcmp(argv[1],"contexts_stress");
        const bool word_stress=!strcmp(argv[1],"word_stress");
        const auto before=sdk::stats();
        for(u32 i=0;i<100;++i) { run_one(word_stress?"/bin/word_wait":contexts_stress?"/bin/contexts":"/bin/write_exit",
            word_stress?"word_normal":contexts_stress?"contexts":"normal");const auto after=sdk::stats();
            check(before.tasks==after.tasks && before.completions==after.completions && before.free_pages==after.free_pages,"stress reclaim"); }
    } else if(argc>=3) { run_one(argv[1],argv[2]); }
    else { run_one("/bin/write_exit","normal"); run_one("/bin/unknown_call","normal"); }
    sdk::write(2,"F11_DOMAIN_PASS\n",16); return 0;
}
