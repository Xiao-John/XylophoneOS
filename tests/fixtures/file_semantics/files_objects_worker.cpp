// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "files_capacity_fixture.hpp"
namespace {
using namespace files_capacity_fixture;
u32 handles[256];
void path_for(u32 index, char (&path)[16]) {
    path[0]='/'; path[1]='o';
    for(int digit=4;digit>=2;--digit){path[digit]=char('0'+index%10);index/=10;}
    path[5]='.';path[6]='b';path[7]='i';path[8]='n';path[9]=0;
}
void wait_gate(file::client& files,const char* prefix,char phase) {
    char path[32]{};const usize size=sdk::length(prefix);need(size<30,"gate_prefix");
    for(usize i=0;i<size;++i){path[i]=prefix[i];}
    path[size]=phase;
    const auto start=sdk::syscall(sys_clock_monotonic);
    for(;;){
        u32 size_out=0,inode=0;const auto result=files.stat(path,size_out,inode);
        if(result==0)return;
        expect(result,code(file::status::not_found),"gate_stat");
        const auto now=sdk::syscall(sys_clock_monotonic);
        need(now>=start&&now-start<180'000'000'000,"gate_deadline");
        expect(sdk::syscall(sys_sleep_until,now+20'000'000),0,"gate_sleep");
    }
}
void reject(file::client& files,u32 flags){
    u32 handle=71,bytes=72,inode=73;
    expect(files.open(victim,flags,handle,bytes,inode),code(file::status::full),"global_objects_full");
    need(handle==71&&bytes==72&&inode==73,"refusal_outputs_unchanged");
}
int holder(file::client& files,u32 group,const char* prefix,bool abrupt){
    wait_gate(files,prefix,'b');
    for(u32 i=0;i<256;++i){char path[16]{};path_for(group*256+i,path);handles[i]=open(files,path);}
    receipt("F23_OBJECTS_HELD",sdk::pid(),256);
    if(group==0){
        wait_gate(files,prefix,'r');expect(files.close(handles[255]),0,"release_single_object");
        expect(files.close(handles[255]),code(file::status::bad_handle),"stale_token_rejected");
        handles[255]=0;receipt("F23_OBJECTS_RELEASED",sdk::pid(),255);
        wait_gate(files,prefix,'u');char path[16]{};path_for(255,path);handles[255]=open(files,path);
        receipt("F23_OBJECTS_REFILLED",sdk::pid(),256);
    }
    wait_gate(files,prefix,'z');
    if(!abrupt)for(const u32 handle:handles)expect(files.close(handle),0,"close_object");
    receipt("F23_OBJECTS_DONE",sdk::pid(),abrupt?256:0);return 0;
}
int peer(file::client& files,const char* prefix){
    wait_gate(files,prefix,'b');reject(files,file::read_only);reject(files,file::write_only|file::open_truncate);
    const u32 shared=open(files,"/o000.bin");contents(files,shared,"object seed");
    receipt("F23_OBJECTS_SHARED",sdk::pid(),1);wait_gate(files,prefix,'c');
    expect(files.close(shared),0,"close_shared_object");receipt("F23_OBJECTS_DENIED",sdk::pid(),513);
    wait_gate(files,prefix,'r');const auto recovered=open(files,victim);contents(files,recovered,victim_bytes);
    receipt("F23_OBJECTS_RECOVERED",sdk::pid(),sizeof(victim_bytes)-1);wait_gate(files,prefix,'u');
    expect(files.close(recovered),0,"close_recovered_object");receipt("F23_OBJECTS_PEER_FREE",sdk::pid(),0);
    wait_gate(files,prefix,'z');return 0;
}
}
extern "C" int xos_user_main(const xos::startup_info* startup){
    using namespace files_capacity_fixture;expect(startup->argc,4,"argc");
    const auto argv=reinterpret_cast<const char* const*>(startup->argv);
    file::client files;need(files.init(),"files_init");receipt("F23_OBJECTS_READY",sdk::pid(),0);
    if(sdk::equal(argv[1],"peer"))return peer(files,argv[2]);
    need(sdk::equal(argv[1],"zero")||sdk::equal(argv[1],"one"),"holder_role");
    return holder(files,sdk::equal(argv[1],"zero")?0:1,argv[2],sdk::equal(argv[3],"exit"));
}
