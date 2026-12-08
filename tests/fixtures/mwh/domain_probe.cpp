// SPDX-License-Identifier: Apache-2.0
#include <xos/execution_domain.hpp>
#include <xos/sdk.hpp>
#include <xos/text.hpp>
#include <string.h>
using namespace xos;
namespace ed = execution_domain;
static void check(bool ok, const char* what) {
    if (ok) return;
    sdk::write(2,"F11_FAIL ",9); sdk::write(2,what,strlen(what)); sdk::write(2,"\n",1);
    sdk::syscall(2,90); for (;;) {}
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
struct setup { u64 broker, binding; u32 send, ack; const char* mode; };
static i64 bind_target(u64 target,void* context) {
    auto& s=*static_cast<setup*>(context);
    auto request=ed::make_request(ed::operation::bind);
    request.target_pid=target; request.broker_pid=s.broker; request.timeout_ns=!strcmp(s.mode,"timeout")?100000000ull:3000000000ull;
    if(!strncmp(s.mode,"contexts",8)) {request.flags=ed::bind_contexts;request.length=3;request.timeout_ns=!strcmp(s.mode,"contexts_timeout")?1000000000ull:10000000000ull;}
    i64 bound=ed::invoke(request); check(bound>0,"bind"); s.binding=bound;
    check(sdk::syscall(sys_process_start,target,0)==process_error_state,"start requires confirmation");
    check(ed::invoke(ed::make_request(ed::operation::confirm,bound))==static_cast<i64>(ed::result::denied),"foreign broker");
    if(request.flags==ed::bind_contexts) {
        const ed::operation operations[]={ed::operation::context_prepare,ed::operation::context_start,
                                        ed::operation::context_abort,ed::operation::context_finish};
        for(auto operation:operations)
            check(ed::invoke(ed::make_request(operation,bound,1))==static_cast<i64>(ed::result::denied),"context foreign controller");
    }
    check(sdk::syscall(sys_process_authority,target,1)==process_error_state,"bound authority frozen");
    pipe_send(s.send,bound); check(pipe_read(s.ack)==1,"confirmed ack"); return 0;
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
    const char* target_args[]={path};
    i64 target=sdk::spawn_file_options(path,1,target_args,target_options);
    // Broker exit may invalidate the building target before start completes.
    if(!strcmp(mode,"controller_exit") || !strcmp(mode,"contexts_controller_exit")) { check(pipe_read(s.ack)==2,"controller sees trap");return; }
    bool expect_kill=!strcmp(mode,"timeout") || !strcmp(mode,"broker_exit") || !strcmp(mode,"broker_exit_building") || !strcmp(mode,"killed") || !strcmp(mode,"contexts_broker_exit") || !strcmp(mode,"contexts_timeout") || !strcmp(mode,"contexts_revoke");
    const i64 expected_code=!strcmp(mode,"contexts_group_exit")?23:!strcmp(mode,"contexts_final_status")?-17:0;
    if (!expect_kill) check(target>0,"start target");
    if(target>0) {
        process_status status{}; check(sdk::wait(target,status)==0,"wait target");
        check(expect_kill ? status.outcome==process_outcome::killed :
            status.outcome==process_outcome::exited && status.code==expected_code,"target outcome");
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
    ed::information info{}; check(ed::available(info),"query feature");
    check(ed::available_extended(info),"query extended feature");
    ed::information_contexts contexts{};check(ed::available_contexts(contexts),"query contexts feature");
    auto malformed=ed::make_request(ed::operation::query);malformed.flags=2;info.version=99;
    check(ed::invoke(malformed,&info)==static_cast<i64>(ed::result::shape) && info.version==99,"query unchanged");
    if(argc==2 && !strcmp(argv[1],"capacity")) {capacity();sdk::write(2,"F11_DOMAIN_PASS\n",16);return 0;}
    if(argc==2 && (!strcmp(argv[1],"stress") || !strcmp(argv[1],"contexts_stress"))) {
        const bool contexts_stress=!strcmp(argv[1],"contexts_stress");
        const auto before=sdk::stats();
        for(u32 i=0;i<100;++i) { run_one(contexts_stress?"/bin/contexts":"/bin/write_exit",contexts_stress?"contexts":"normal");const auto after=sdk::stats();
            check(before.tasks==after.tasks && before.completions==after.completions && before.free_pages==after.free_pages,"stress reclaim"); }
    } else if(argc>=3) { run_one(argv[1],argv[2]); }
    else { run_one("/bin/write_exit","normal"); run_one("/bin/unknown_call","normal"); }
    sdk::write(2,"F11_DOMAIN_PASS\n",16); return 0;
}
