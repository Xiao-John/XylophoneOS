// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../src/ports/aurora_desktop/session_model.hpp"
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <initializer_list>

namespace {
using namespace mobius::session;
u32 checks=0;
void check(bool value,const char* reason) {
    ++checks;
    if(!value) { std::fprintf(stderr,"FAIL %s\n",reason); std::exit(1); }
}
struct backend {
    u32 calls=0;
    u64 next_pid=100;
    error answer=error::ok;
    bool missing_identity=false;
    error launch(const char*,u64& pid,u64& generation) {
        ++calls;
        if(answer==error::ok && !missing_identity) { pid=next_pid++; generation=1; }
        return answer;
    }
};
command request(operation action,u64 id,const char* app="",u64 target=0) {
    command value{};
    value.action=action; value.request_id=id; value.deadline_ns=1000+request_ns;
    value.controller_generation=4; value.desktop_generation=8; value.target=target;
    for(u32 i=0;i<app_id_capacity-1 && app[i];++i) value.app_id[i]=app[i];
    return value;
}
void header(const response& result,operation action,u64 id) {
    check(result.action==action,"response operation");
    check(result.request_id==id && result.controller_generation==4 && result.desktop_generation==8,"response identity");
    response copy{};
    check(decode(encode(result),copy),"response round trip");
}
void wire_validation() {
    const auto input=request(operation::launch,2,"friends.net");
    const auto original=encode(input);
    command decoded{};
    check(decode(original,decoded) && same_text(decoded.app_id,input.app_id),"request round trip");
    for(const u32 offset:{0U,4U,12U,60U,127U}) {
        auto damaged=original;
        damaged.bytes[offset]^=0x80;
        check(!decode(damaged,decoded),"malformed request header or padding");
    }
    for(const u32 offset:{16U,24U,32U,40U}) {
        auto damaged=original;
        put_u64(damaged.bytes+offset,0);
        check(!decode(damaged,decoded),"missing nonzero header field");
    }
    auto damaged=original; put_u32(damaged.bytes+8,999);
    check(!decode(damaged,decoded),"unknown command");
    damaged=original; put_u32(damaged.bytes+56,app_id_capacity);
    check(!decode(damaged,decoded),"overlong app id");
    damaged=original; damaged.bytes[64]='/';
    check(!decode(damaged,decoded),"path as app id denied");
    damaged=original; damaged.bytes[64]=0;
    check(!decode(damaged,decoded),"embedded null");
    response source{};
    source.action=operation::hello_result; source.request_id=1; source.deadline_ns=5;
    source.controller_generation=4; source.desktop_generation=8;
    auto reply_frame=encode(source); reply_frame.bytes[447]=1;
    response output{};
    check(!decode(reply_frame,output),"unused response record rejected");
    reply_frame=encode(source); put_u32(reply_frame.bytes+56,app_capacity+1);
    check(!decode(reply_frame,output),"response count overflow");
    reply_frame=encode(source); put_u64(reply_frame.bytes+48,1);
    check(!decode(reply_frame,output),"unknown positive result");
}
void negotiation_and_deadlines() {
    model server(4,8); backend worker;
    auto value=request(operation::launch,1,"friends.net");
    check(server.handle(value,1000,worker).result==error::denied,"hello required");
    check(worker.calls==0,"prehello has no effect");
    value=request(operation::hello,2);
    auto result=server.handle(value,1000,worker);
    header(result,operation::hello_result,2);
    check(result.result==error::ok && server.ready(),"hello ready");
    value=request(operation::hello,3);
    check(server.handle(value,1000,worker).result==error::busy,"duplicate handshake new id busy");
    value=request(operation::launch,4,"friends.net"); value.desktop_generation=9;
    check(server.handle(value,1000,worker).result==error::denied,"foreign generation");
    value=request(operation::launch,4,"friends.net"); value.controller_generation=5;
    check(server.handle(value,1000,worker).result==error::denied,"controller generation change");
    value=request(operation::launch,4,"friends.net"); value.deadline_ns=1000;
    check(server.handle(value,1000,worker).result==error::timeout,"equal deadline expired");
    value=request(operation::launch,5,"friends.net"); value.deadline_ns=1000+launch_ns+1;
    check(server.handle(value,1000,worker).result==error::invalid,"future deadline bounded");
    value=request(operation::launch,6,"friends.net"); value.deadline_ns=std::numeric_limits<u64>::max();
    check(server.handle(value,1000,worker).result==error::invalid,"infinite deadline rejected");
    value=request(operation::launch,6,"friends.net"); value.target=10;
    check(server.handle(value,1000,worker).result==error::invalid,"launch payload shape");
    check(worker.calls==0,"invalid and expired have no effect");
    value=request(operation::launch,6,"friends.net");
    result=server.handle(value,1000,worker);
    check(result.result==error::ok && worker.calls==1,"valid deadline boundary accepted");
    header(result,operation::launch_result,6);
    value=request(operation::list_running,5);
    check(server.handle(value,1000,worker).result==error::invalid,"nonmonotonic request rejected");
    value=request(operation::list_running,7); value.request_id=0;
    check(server.handle(value,1000,worker).result==error::invalid,"zero id rejected");
}
void lifecycle_and_replay() {
    model server(4,8); backend worker;
    check(server.handle(request(operation::hello,1),1000,worker).result==error::ok,"lifecycle handshake");
    const auto launch=request(operation::launch,2,"friends.net");
    auto result=server.handle(launch,1000,worker);
    check(result.count==1 && result.records[0].phase==state::running && server.active_count()==1,"running launch");
    check(server.active(0) && !server.active(app_capacity),"bounded active table");
    const u64 first_pid=result.records[0].pid;
    auto replay=launch; replay.deadline_ns=1;
    result=server.handle(replay,1000,worker);
    check(result.result==error::ok && result.records[0].pid==first_pid && worker.calls==1,"expired retry returns original");
    replay=request(operation::launch,2,"friends.other");
    check(server.handle(replay,1000,worker).result==error::invalid && worker.calls==1,"same id different app");
    replay=request(operation::query_request,2,"",2);
    check(server.handle(replay,1000,worker).result==error::invalid,"same id different operation");
    result=server.handle(request(operation::query_request,3,"",2),1000,worker);
    header(result,operation::request_result,3);
    check(result.result==error::ok && result.records[0].pid==first_pid,"query running");
    check(server.handle(request(operation::query_request,4,"",99),1000,worker).result==error::not_found,"unknown request");
    record changed{};
    check(!server.complete(0,1,0,changed) && !server.complete(999,1,0,changed),"foreign completion ignored");
    check(server.complete(first_pid,2,-9,changed),"known completion");
    check(changed.phase==state::exited && changed.outcome==2 && changed.exit_code==-9,"actual exit retained");
    check(!server.complete(first_pid,1,0,changed) && server.active_count()==0,"completion unique");
    result=server.handle(request(operation::query_request,5,"",2),1000,worker);
    check(result.records[0].phase==state::exited && result.records[0].exit_code==-9,"query terminal result");
    result=server.handle(launch,1000+request_ns+1,worker);
    check(result.result==error::ok && result.records[0].phase==state::exited && worker.calls==1,"terminal replay without relaunch");
    result=server.handle(request(operation::launch,6,"friends.other"),1000,worker);
    check(result.result==error::ok && result.records[0].pid!=first_pid && server.active_count()==1,"slot reused for new launch");
    result=server.handle(request(operation::list_running,7),1000,worker);
    header(result,operation::running_snapshot,7);
    check(result.count==1 && same_text(result.records[0].app_id,"friends.other"),"snapshot current only");
    result=server.handle(request(operation::close_application,8,"",6),1000,worker);
    check(result.result==error::unsupported && server.active_count()==1,"graceful close unsupported no kill");
}
void capacity_and_failures() {
    model server(4,8); backend worker;
    (void)server.handle(request(operation::hello,1),1000,worker);
    for(u64 i=2;i<5;++i) check(server.handle(request(operation::launch,i,"friends.net"),1000,worker).result==error::ok,"three applications allowed");
    check(server.active_count()==app_capacity && worker.calls==app_capacity,"full slot count");
    auto result=server.handle(request(operation::launch,5,"friends.net"),1000,worker);
    check(result.result==error::resources && result.count==1 && result.records[0].phase==state::failed,"fourth app rejected");
    check(worker.calls==app_capacity,"full capacity no backend");
    record changed{};
    check(server.complete(server.active(1)->pid,1,0,changed),"free middle slot");
    result=server.handle(request(operation::launch,5,"friends.net"),1000,worker);
    check(result.result==error::resources && worker.calls==app_capacity,"resource rejection remains idempotent after free");
    worker.answer=error::not_found;
    result=server.handle(request(operation::launch,6,"friends.missing"),1000,worker);
    check(result.result==error::not_found && result.records[0].detail==static_cast<i64>(error::not_found),"backend definite error retained");
    const auto failed_calls=worker.calls;
    result=server.handle(request(operation::launch,6,"friends.missing"),1000,worker);
    check(result.result==error::not_found && worker.calls==failed_calls,"backend failure replay");
    worker.answer=error::ok; worker.missing_identity=true;
    result=server.handle(request(operation::launch,7,"friends.broken"),1000,worker);
    check(result.result==error::failed && server.active_count()==2,"successful backend requires identity");
}
void history_bound() {
    model server(4,8); backend worker;
    (void)server.handle(request(operation::hello,1),1000,worker);
    for(u64 i=0;i<history_capacity;++i) {
        const auto result=server.handle(request(operation::launch,i+2,"friends.net"),1000,worker);
        check(result.result==error::ok,"history launch");
        record changed{};
        check(server.complete(result.records[0].pid,1,0,changed),"history terminal retained");
    }
    const u32 calls=worker.calls;
    auto result=server.handle(request(operation::launch,history_capacity+2,"friends.net"),1000,worker);
    check(result.result==error::resources && worker.calls==calls && server.active_count()==0,"history bound rejects without eviction");
    result=server.handle(request(operation::query_request,history_capacity+3,"",2),1000,worker);
    check(result.result==error::ok && result.records[0].phase==state::exited,"oldest retained under pressure");
    result=server.handle(request(operation::launch,2,"friends.net"),1000,worker);
    check(result.result==error::ok && result.records[0].phase==state::exited && worker.calls==calls,"oldest replay under pressure");
}
}
int main() {
    wire_validation(); negotiation_and_deadlines(); lifecycle_and_replay(); capacity_and_failures(); history_bound();
    std::printf("MOBIUS_SESSION_CHECKS=%u\n",checks);
}
