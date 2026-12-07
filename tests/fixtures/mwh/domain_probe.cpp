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
static int broker(const char* mode) {
    const u64 binding=fd_read(0);
    if(!binding) return 0;
    auto request=ed::make_request(ed::operation::confirm,binding);
    check(ed::invoke(request)==0,"confirm");
    const u64 ack=1; check(sdk::write(1,&ack,8)==8,"ack");
    if (!strcmp(mode,"broker_exit_building")) return 0;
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
    i64 bound=ed::invoke(request); check(bound>0,"bind"); s.binding=bound;
    check(sdk::syscall(sys_process_start,target,0)==process_error_state,"start requires confirmation");
    check(ed::invoke(ed::make_request(ed::operation::confirm,bound))==static_cast<i64>(ed::result::denied),"foreign broker");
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
    if(!strcmp(mode,"controller_exit")) { check(pipe_read(s.ack)==2,"controller sees trap");return; }
    bool expect_kill=!strcmp(mode,"timeout") || !strcmp(mode,"broker_exit") || !strcmp(mode,"broker_exit_building") || !strcmp(mode,"killed");
    if (!expect_kill) check(target>0,"start target");
    if(target>0) {
        process_status status{}; check(sdk::wait(target,status)==0,"wait target");
        check(expect_kill ? status.outcome==process_outcome::killed :
            status.outcome==process_outcome::exited && status.code==0,"target outcome");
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
    auto malformed=ed::make_request(ed::operation::query);malformed.flags=1;info.version=99;
    check(ed::invoke(malformed,&info)==static_cast<i64>(ed::result::shape) && info.version==99,"query unchanged");
    if(argc==2 && !strcmp(argv[1],"capacity")) {capacity();sdk::write(2,"F11_DOMAIN_PASS\n",16);return 0;}
    if(argc==2 && !strcmp(argv[1],"stress")) {
        const auto before=sdk::stats();
        for(u32 i=0;i<100;++i) { run_one("/bin/write_exit","normal");const auto after=sdk::stats();
            check(before.tasks==after.tasks && before.completions==after.completions && before.free_pages==after.free_pages,"stress reclaim"); }
    } else if(argc>=3) { run_one(argv[1],argv[2]); }
    else { run_one("/bin/write_exit","normal"); run_one("/bin/unknown_call","normal"); }
    sdk::write(2,"F11_DOMAIN_PASS\n",16); return 0;
}
