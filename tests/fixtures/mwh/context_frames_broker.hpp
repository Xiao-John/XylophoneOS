// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Included by domain_probe after its guest assertions and clock helpers.
struct frame_observation {
    u64 registers[15], stack, rflags, fs_word;
    alignas(16) u8 fxsave[512];
};
static_assert(sizeof(frame_observation)==656);
static int frame_broker(u64 binding) {
    ed::information_frames information{};
    check(ed::available_frames(information),"frame feature discovery");
    ed::frame_state original{}, replacement{}, worker_state{};
    ed::event parent{}, worker_event{};
    u64 metadata[3]{}, aborted_tid=0;
    constexpr u32 worker_rounds=8;
    constexpr u64 tls_base=0x50010000;
    u32 exits=0, phase=0, rounds=0;
    const u64 deadline=now()+10000000000ull;
    auto transfer=[&](u64 token,u64 address,void* output,u64 length) {
        auto request=ed::make_request(ed::operation::copy,binding,token);
        request.address=address;request.buffer=reinterpret_cast<u64>(output);request.length=length;
        check(ed::invoke(request)==static_cast<i64>(length),"frame target observation copy");
    };
    auto state_call=[&](ed::operation operation,u64 token,ed::frame_state& state) {
        auto request=ed::make_request(operation,binding,token);
        request.buffer=reinterpret_cast<u64>(&state);request.length=sizeof(state);
        return ed::invoke(request);
    };
    auto progress=[&](u64 token) {
        u32 before=0,after=0;
        transfer(token,0x50030000,&before,sizeof(before));
        do {
            check(now()<deadline,"frame parent computing heartbeat deadline");
            sdk::syscall(3);
            transfer(token,0x50030000,&after,sizeof(after));
        } while(after==before);
    };
    auto observe=[&](const ed::event& event,const ed::frame_state& expected,bool with_fs) {
        frame_observation actual{};
        transfer(event.token,metadata[2],&actual,sizeof(actual));
        check(!memcmp(actual.registers,reinterpret_cast<const u8*>(&expected)+64,sizeof(actual.registers)),"frame all GPR restored");
        check(actual.stack==expected.stack && actual.rflags==expected.rflags,"frame stack and flags restored");
        check(actual.fs_word==(with_fs?expected.thread_pointer:0),"frame FS restored");
        for(u32 i=0;i<512;++i) {
            const bool meaningful=i<5 || (i>=6 && i<28) ||
                (i>=32 && i<160 && (i-32)%16<10) || (i>=160 && i<416);
            if(meaningful)check(actual.fxsave[i]==expected.fxsave[i],"frame x87 and all XMM restored");
        }
    };
    for(;;) {
        ed::event event{};
        const auto received=ed::invoke(ed::make_request(ed::operation::receive,binding),&event);
        if(received==static_cast<i64>(ed::result::again)) {
            auto wait=ed::make_request(ed::operation::wait_activity,binding);wait.timeout_ns=deadline;
            const auto result=ed::invoke(wait);
            if(result==static_cast<i64>(ed::result::stale))break;
            check(result==0,"frame activity wait");continue;
        }
        if(received==static_cast<i64>(ed::result::stale))break;
        check(received==0,"frame receive");
        if(event.number==210) {
            check(phase++==0,"frame initial phase");
            transfer(event.token,event.arguments[0],metadata,sizeof(metadata));
            check(state_call(ed::operation::context_snapshot,event.token,original)==0,"frame initial snapshot");
            check(original.binding==binding && original.token==event.token && original.target_pid==event.target_pid &&
                original.target_tid==event.target_tid && original.image_generation==event.image_generation,"frame identity");
            check(original.rax==210 && original.rbx==0x102 && original.rcx==metadata[0] && original.rdx==0x104 &&
                original.rsi==0x105 && original.rdi==event.arguments[0] && original.rbp==0x107 && original.r8==0x108 &&
                original.r9==0x109 && original.r10==0x10a && original.r11==0x203 && original.r12==0x10c &&
                original.r13==0x10d && original.r14==0x10e && original.r15==0x10f,"frame initial all GPR");
            check(original.instruction==metadata[0] && original.rflags==0x203 && original.thread_pointer==0,"frame initial control state");
            check(original.fxsave[0]==0x7f && original.fxsave[1]==3 && original.fxsave[4]==0x80 &&
                original.fxsave[39]==0x80 && original.fxsave[40]==0xff && original.fxsave[41]==0x3f,"frame initial x87 one");
            for(u32 i=0;i<16;++i) {
                u64 values[2]{};memcpy(values,original.fxsave+160+i*16,16);
                check(values[0]==0x11000000+i && values[1]==0x22000000+i,"frame initial all XMM");
            }
            auto request=ed::make_request(ed::operation::context_snapshot,binding,event.token);
            request.length=sizeof(original);request.buffer=1;
            check(ed::invoke(request)==static_cast<i64>(ed::result::address),"frame bad snapshot output");
            request.buffer=reinterpret_cast<u64>(&replacement)+8;
            check(ed::invoke(request)==static_cast<i64>(ed::result::address),"frame unaligned snapshot output");
            alignas(16) static const ed::frame_state read_only{};
            request.buffer=reinterpret_cast<u64>(&read_only);
            check(ed::invoke(request)==static_cast<i64>(ed::result::address),"frame readonly snapshot output");
            request.buffer=reinterpret_cast<u64>(&replacement);request.length=sizeof(original)-1;
            check(ed::invoke(request)==static_cast<i64>(ed::result::shape),"frame wrong snapshot size");
            request.length=sizeof(original);request.flags=1;
            check(ed::invoke(request)==static_cast<i64>(ed::result::shape),"frame unknown snapshot flag");
            request.flags=0;request.value=1;
            check(ed::invoke(request)==static_cast<i64>(ed::result::shape),"frame extra snapshot field");
            request.value=0;
            auto reject=[&](ed::frame_state candidate,ed::result error) {
                check(state_call(ed::operation::context_restore,event.token,candidate)==static_cast<i64>(error),"frame reject candidate");
                ed::frame_state unchanged{};
                check(state_call(ed::operation::context_snapshot,event.token,unchanged)==0 &&
                    !memcmp(&unchanged,&original,sizeof(original)),"frame rejection retains complete state and token");
            };
            auto candidate=original;candidate.version=2;reject(candidate,ed::result::shape);
            candidate=original;candidate.reserved=1;reject(candidate,ed::result::shape);
            candidate=original;candidate.flags=1;reject(candidate,ed::result::shape);
            candidate=original;candidate.reserved_tail[4]=1;reject(candidate,ed::result::shape);
            candidate=original;candidate.rflags|=0x3000;reject(candidate,ed::result::shape);
            candidate=original;candidate.rflags&=~u64{0x200};reject(candidate,ed::result::shape);
            candidate=original;candidate.fxsave[27]|=0x80;reject(candidate,ed::result::shape);
            candidate=original;candidate.fxsave[24]|=0x40;reject(candidate,ed::result::shape);
            candidate=original;candidate.fxsave[28]^=1;reject(candidate,ed::result::shape);
            const u32 reserved_offsets[]={5,7,42,416,511};
            for(u32 offset:reserved_offsets) {
                candidate=original;candidate.fxsave[offset]|=offset==7?0x80:1;reject(candidate,ed::result::shape);
            }
            for(u32 field=0;field<5;++field) {
                candidate=original;u64 value=0;
                auto* bytes=reinterpret_cast<u8*>(&candidate)+24+field*8;
                memcpy(&value,bytes,8);++value;memcpy(bytes,&value,8);
                reject(candidate,ed::result::stale);
            }
            candidate=original;candidate.instruction=metadata[2];reject(candidate,ed::result::address);
            candidate=original;candidate.instruction=0;reject(candidate,ed::result::address);
            candidate=original;candidate.stack=0x40000008;reject(candidate,ed::result::address);
            candidate=original;candidate.stack=0;reject(candidate,ed::result::address);
            candidate=original;candidate.thread_pointer=0x50010001;reject(candidate,ed::result::address);
            candidate=original;candidate.thread_pointer=0x40000000;reject(candidate,ed::result::address);
            request.action=ed::operation::context_restore;request.length=sizeof(original);request.buffer=1;
            check(ed::invoke(request)==static_cast<i64>(ed::result::address),"frame bad restore input");
            request.buffer=reinterpret_cast<u64>(&original)+8;
            check(ed::invoke(request)==static_cast<i64>(ed::result::address),"frame unaligned restore input");
            alignas(16) u64 tls[worker_rounds+1][2]{};
            for(u32 i=0;i<=worker_rounds;++i)tls[i][0]=tls_base+16*i;
            const u64 mapping_addresses[]={tls_base,0x50021000,0x50030000};
            for(u64 address:mapping_addresses) {
                auto map=ed::make_request(ed::operation::page_map,binding,event.token);map.address=address;map.value=3;
                if(address==tls_base) {map.buffer=reinterpret_cast<u64>(tls);map.length=sizeof(tls);}
                check(ed::invoke(map)==0,"frame fixture mapping");
            }
            ed::context_seed seed{1,sizeof(seed),0,0x50022000,0x50010000,0};
            auto prepare=ed::make_request(ed::operation::context_prepare,binding,event.token);
            prepare.buffer=reinterpret_cast<u64>(&seed);prepare.length=sizeof(seed);
            const auto prepared=ed::invoke(prepare);check(prepared>0,"frame pending reservation");aborted_tid=prepared;
            replacement=original;
            for(u32 i=0;i<15;++i) {
                const u64 value=0x70000000+i;
                memcpy(reinterpret_cast<u8*>(&replacement)+64+i*8,&value,8);
            }
            replacement.instruction=metadata[1];replacement.stack=0x50021008;replacement.rflags=0x203;
            replacement.thread_pointer=0x50010000;
            for(u32 i=160;i<416;++i)replacement.fxsave[i]^=0x5a;
            replacement.fxsave[40]=0;replacement.fxsave[41]=0x40; // ST(0) = 2.
            check(state_call(ed::operation::context_restore,event.token,replacement)==0,"frame handler restore");
            check(state_call(ed::operation::context_restore,event.token,replacement)==static_cast<i64>(ed::result::stale),"frame restore once");
            check(ed::invoke(ed::make_request(ed::operation::complete,binding,event.token))==static_cast<i64>(ed::result::stale),"frame old complete stale");
            continue;
        }
        if(event.number==211) {
            check(phase++==1,"frame handler phase");observe(event,replacement,true);
            auto start=ed::make_request(ed::operation::context_start,binding,event.token);start.value=aborted_tid;
            check(ed::invoke(start)==static_cast<i64>(ed::result::stale),"frame restore aborted unpublished child");
            check(state_call(ed::operation::context_restore,event.token,original)==static_cast<i64>(ed::result::stale),"frame old signal token rejected");
            original.token=event.token;original.rax=0x123456789abcdef0ull;
            check(state_call(ed::operation::context_restore,event.token,original)==0,"frame restore saved state with new token");continue;
        }
        if(event.number==212) {
            check(phase++==2,"frame restored phase");observe(event,original,false);
            ed::frame_state current{};check(state_call(ed::operation::context_snapshot,event.token,current)==0 &&
                current.thread_pointer==0,"frame FS zero restored");
            parent=event;
            ed::context_seed seed{1,sizeof(seed),0,0x50022000,0x50010000,0};
            auto prepare=ed::make_request(ed::operation::context_prepare,binding,event.token);
            prepare.buffer=reinterpret_cast<u64>(&seed);prepare.length=sizeof(seed);
            const auto tid=ed::invoke(prepare);check(tid>0,"frame worker prepare after rollback");
            auto start=ed::make_request(ed::operation::context_start,binding,event.token);start.value=tid;
            check(ed::invoke(start)==0,"frame worker start");continue;
        }
        if(event.number==213) {
            check(phase==3 && rounds<worker_rounds && event.arguments[0]==rounds &&
                event.target_tid!=parent.target_tid && event.token!=parent.token,"frame independent worker token");
            if(!rounds) {
                auto complete=ed::make_request(ed::operation::complete,binding,parent.token);complete.value=1;
                check(ed::invoke(complete)==0,"frame independent parent token remains valid");
            } else {
                check(event.target_tid==worker_state.target_tid && event.token!=worker_event.token &&
                    event.token!=worker_state.token,"frame fresh worker request");
            }
            progress(event.token);
            if(!rounds) {
                static const char heartbeat_marker[]="F13_CONTEXT_FRAMES_HEARTBEAT\n";
                sdk::write(2,heartbeat_marker,sizeof(heartbeat_marker)-1);
            }
            check(state_call(ed::operation::context_snapshot,event.token,worker_state)==0 &&
                worker_state.token==event.token && worker_state.target_tid==event.target_tid &&
                worker_state.rax==213 && worker_state.r13==rounds && worker_state.thread_pointer==tls_base+16*rounds,
                "frame worker TLS and GPR snapshot with computing peer");
            worker_state.thread_pointer+=16;
            worker_state.rax=0x800000000000005aull+rounds;
            worker_state.r12=0x77+rounds;worker_state.rflags=0x246;
            memset(worker_state.fxsave+400,0,16);worker_state.fxsave[400]=static_cast<u8>(0x66+rounds);
            // Alternate x87 and MXCSR rounding together between up and down.
            worker_state.fxsave[1]=(rounds&1)?0x07:0x0b;
            worker_state.fxsave[24]=0x80;worker_state.fxsave[25]=(rounds&1)?0x3f:0x5f;
            check(state_call(ed::operation::context_restore,event.token,worker_state)==0,"frame selected worker restore with computing peer");
            phase=4;continue;
        }
        if(event.number==214) {
            check(phase==4 && event.arguments[0]==rounds && event.target_tid==worker_state.target_tid &&
                event.token!=worker_state.token,"frame restored worker confirmation");
            check(state_call(ed::operation::context_restore,worker_state.token,worker_state)==static_cast<i64>(ed::result::stale),
                "frame consumed worker token rejected");
            check(state_call(ed::operation::context_restore,event.token,worker_state)==static_cast<i64>(ed::result::stale),
                "frame old worker state rejected on fresh token");
            observe(event,worker_state,true);
            progress(event.token);
            worker_event=event;
            if(++rounds<worker_rounds) {
                auto complete=ed::make_request(ed::operation::complete,binding,event.token);
                check(ed::invoke(complete)==0,"frame worker next round");
                phase=3;continue;
            }
            phase=5;
            const u32 stop=1;
            auto request=ed::make_request(ed::operation::copy,binding,event.token);
            request.address=0x50030004;request.buffer=reinterpret_cast<u64>(&stop);
            request.length=sizeof(stop);request.flags=ed::copy_write;
            check(ed::invoke(request)==sizeof(stop),"frame signal computing parent exit");continue;
        }
        check(event.number==60 && event.arguments[0]==0,"frame Linux execution outcome");
        auto finish=ed::make_request(ed::operation::context_finish,binding,event.token);
        check(ed::invoke(finish)==0,"frame context finish");++exits;
        if(exits==1) {
            check(event.target_tid==parent.target_tid && worker_event.token,"frame parent exits before held worker");
            auto complete=ed::make_request(ed::operation::complete,binding,worker_event.token);
            check(ed::invoke(complete)==0,"frame worker finish after computing parent");
        }
    }
    check(phase==5 && rounds==worker_rounds && exits==2,"frame complete lifecycle");
    static const char marker[]="F13_CONTEXT_FRAMES_ROUNDS_PASS 8\nF13_CONTEXT_FRAMES_PASS\n";
    sdk::write(2,marker,sizeof(marker)-1);return 0;
}
