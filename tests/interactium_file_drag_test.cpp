// SPDX-License-Identifier: Apache-2.0 AND LicenseRef-MITNC-1.0
#include <cassert>
#include <cstring>
#include "../src/user/interactium/service.hpp"
using namespace xos;using namespace xos::interactium;
int main(){
    window_manager model;
    const auto desk=model.create(1,{0,0,800,600,window_role::desktop,0,0});
    const auto app=model.create(2,{400,0,300,200,window_role::normal,0,0});
    assert(model.raise_and_focus(desk,1));
    assert(model.hit_test(450,50).id==app);
    assert(model.hit_test(50,50).id==desk);
    assert(model.configure(desk,1,{0,0,0,800,600,flag_visible,0}));
    assert(model.raise_and_focus(desk,1));
    assert(model.hit_test(450,50).id==app);
    service wm;const auto a=wm.connect(11),b=wm.connect(22);
    const auto one=wm.create_window(a,{0,0,300,200,window_role::normal,0,0});
    const auto two=wm.create_window(b,{400,0,300,200,window_role::normal,0,0});
    assert(wm.configure_window(a,one,{0,0,0,300,200,flag_visible,0}));
    assert(wm.configure_window(b,two,{0,400,0,300,200,flag_visible,0}));
    display_event press{};press.kind=3;press.sequence=1;press.buttons=1;press.x=10;press.y=10;
    assert(wm.queue_input(press));
    const u8 offer[]="{file offer}";
    assert(wm.begin_file_drag(b,one,offer,sizeof(offer))==-2);
    assert(wm.begin_file_drag(a,one,offer,max_file_offer+1)==-2);
    assert(wm.begin_file_drag(a,one,offer,sizeof(offer))==0);
    assert(wm.begin_file_drag(a,one,offer,sizeof(offer))==-3);
    display_event release=press;release.sequence=2;release.buttons=0;release.x=450;
    assert(wm.queue_input(release));assert(wm.file_drag_status(a,one)==1);
    file_drop_payload drop{};
    assert(!wm.take_file_drop(a,two,drop));
    assert(wm.take_file_drop(b,two,drop));assert(drop.x==450&&drop.length==sizeof(offer));
    assert(std::memcmp(drop.offer,offer,sizeof(offer))==0);
    assert(!wm.take_file_drop(b,two,drop));
    assert(wm.complete_file_drop(a,two,drop.serial,0)==-2);
    assert(wm.complete_file_drop(b,two,drop.serial+1,0)==-2);
    assert(wm.complete_file_drop(b,two,drop.serial,0)==0);
    assert(wm.file_drag_status(a,one)==2);
    assert(wm.complete_file_drop(b,two,drop.serial,0)==-2);
    press.sequence=3;wm.queue_input(press);
    assert(wm.begin_file_drag(a,one,offer,sizeof(offer))==0);
    display_event escape{};escape.sequence=4;escape.kind=1;escape.code=1;wm.queue_input(escape);
    release.sequence=5;wm.queue_input(release);assert(!wm.take_file_drop(b,two,drop));
    press.sequence=6;wm.queue_input(press);assert(wm.begin_file_drag(a,one,offer,sizeof(offer))==0);
    assert(wm.disconnect(a));assert(!wm.take_file_drop(b,two,drop));
}
