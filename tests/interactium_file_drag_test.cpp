// SPDX-License-Identifier: Apache-2.0 AND LicenseRef-MITNC-1.0
#include <cassert>
#include <cstring>
#include "../src/user/interactium/dispatcher.hpp"
using namespace xos;using namespace xos::interactium;
namespace {
struct wire_client {
    protocol_dispatcher dispatcher;
    u64 sequence = 0;
    u8 response[4096]{};
    u32 response_size = 0;
    wire_header reply{};

    wire_client(service& server, u64 owner) : dispatcher(server, owner) {
        const hello_payload hello{protocol_version, 0, 800, 600};
        assert(exchange(message_type::hello, 0, &hello, sizeof(hello)) == 0);
        assert(reply.type == message_type::hello_reply && reply.session == dispatcher.session().value);
    }

    i32 exchange(message_type type, u64 object, const void* data = nullptr, u32 size = 0,
                 u32 capacity = 4096) {
        u8 request[4096]{};
        wire_header header{protocol_version, u32(sizeof(wire_header)) + size, type, 0,
                           ++sequence, dispatcher.session().value, object, size, 0};
        assert(header.size <= sizeof(request));
        std::memcpy(request, &header, sizeof(header));
        if (size) std::memcpy(request + sizeof(header), data, size);
        reply = {};
        const auto rc = dispatcher.dispatch(request, header.size, response, capacity, response_size);
        if (!rc) {
            std::memcpy(&reply, response, sizeof(reply));
            assert(reply.sequence == sequence && reply.size == response_size &&
                   reply.session == dispatcher.session().value && !reply.flags && !reply.reserved);
        }
        return rc;
    }

    i64 status(message_type type, u64 object, const void* data = nullptr, u32 size = 0) {
        assert(exchange(type, object, data, size) == 0);
        assert(reply.type == message_type::ack && reply.payload_length == sizeof(status_payload));
        status_payload result{};
        std::memcpy(&result, response + sizeof(reply), sizeof(result));
        return result.result;
    }
};

void wire_roundtrip() {
    static_assert(sizeof(cursor_shape_payload) == 8 && sizeof(file_drop_payload) == 3096);
    static_assert(u32(message_type::file_drag_begin) == 18 && u32(message_type::file_drag_cancel) == 19 &&
                  u32(message_type::file_drop_poll) == 20 && u32(message_type::file_drag_status) == 21 &&
                  u32(message_type::file_drop_complete) == 22 && u32(message_type::cursor_shape) == 24);
    service server;
    wire_client source(server, 101), target(server, 202);
    const auto from = server.create_window(source.dispatcher.session(), {0, 0, 200, 200, window_role::normal, 0, 0});
    const auto to = server.create_window(target.dispatcher.session(), {250, 0, 200, 200, window_role::normal, 0, 0});
    assert(from.valid() && to.valid());
    assert(server.configure_window(source.dispatcher.session(), from, {0, 0, 0, 200, 200, flag_visible, 0}));
    assert(server.configure_window(target.dispatcher.session(), to, {0, 250, 0, 200, 200, flag_visible, 0}));
    const cursor_shape_payload zoom{cursor_shape::zoom_out, 0}, invalid{static_cast<cursor_shape>(13), 0};
    const cursor_shape_payload reserved{cursor_shape::arrow, 1};
    assert(source.status(message_type::cursor_shape, 0, &zoom, sizeof(zoom)) == 0);
    assert(source.status(message_type::cursor_shape, from.value, &zoom, sizeof(zoom)) == -1);
    assert(source.status(message_type::cursor_shape, 0, &invalid, sizeof(invalid)) == -1);
    assert(source.status(message_type::cursor_shape, 0, &reserved, sizeof(reserved)) == -1);
    assert(source.status(static_cast<message_type>(23), 0) == -4);
    assert(server.current_cursor_shape() == cursor_shape::zoom_out);
    display_event pointer{};
    pointer.kind = 3; pointer.sequence = 1; pointer.x = 10; pointer.y = 10; pointer.buttons = 1;
    assert(server.queue_input(pointer));
    u8 offer[max_file_offer + 1]{};
    offer[0] = 'a'; offer[max_file_offer - 1] = 'z';
    assert(source.status(message_type::file_drag_begin, from.value) == -1);
    assert(source.status(message_type::file_drag_begin, from.value, offer, sizeof(offer)) == -1);
    assert(source.status(message_type::file_drag_begin, from.value, offer, 1) == 0);
    assert(source.status(message_type::file_drag_cancel, from.value) == 0);
    assert(source.status(message_type::file_drag_begin, from.value, offer, max_file_offer) == 0);
    ++pointer.sequence; pointer.x = 300; pointer.buttons = 0; pointer.modifiers = 2;
    assert(server.queue_input(pointer));
    assert(source.status(message_type::file_drag_status, from.value) == 1);
    assert(source.status(message_type::file_drop_poll, to.value) == -3);
    // An undersized transport buffer must leave the single delivery pending.
    assert(target.exchange(message_type::file_drop_poll, to.value, nullptr, 0,
                           sizeof(wire_header) + sizeof(file_drop_payload) - 1) ==
           static_cast<i32>(dispatch_result::resources));
    assert(!target.response_size);
    assert(target.exchange(message_type::file_drop_poll, to.value) == 0);
    assert(target.reply.type == message_type::file_drop_poll && target.reply.object == to.value);
    file_drop_payload drop{};
    assert(target.reply.payload_length == sizeof(drop));
    std::memcpy(&drop, target.response + sizeof(wire_header), sizeof(drop));
    assert(drop.serial && drop.x == 300 && drop.y == 10 && drop.modifiers == 2 &&
           drop.length == max_file_offer && !std::memcmp(drop.offer, offer, max_file_offer));
    assert(target.status(message_type::file_drop_poll, to.value) == -3);
    struct { u64 serial; i64 result; } completion{drop.serial, -1};
    static_assert(sizeof(completion) == 16);
    assert(target.status(message_type::file_drop_complete, to.value, &completion, 15) == -1);
    assert(target.status(message_type::file_drop_complete, to.value, &completion, 16) == 0);
    assert(source.status(message_type::file_drag_status, from.value) == -1);
    assert(target.status(message_type::file_drop_complete, to.value, &completion, 16) == -2);
}
}

int main(){
    wire_roundtrip();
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
