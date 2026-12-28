// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "dispatcher.hpp"

namespace xos::interactium {

namespace {
void copy_bytes(void* destination, const void* source, u32 length) {
    auto* out = static_cast<u8*>(destination);
    const auto* in = static_cast<const u8*>(source);
    for (u32 i = 0; i < length; ++i) out[i] = in[i];
}

template <typename T>
bool payload_is(const wire_header& header, u32 request_size) {
    return header.payload_length == sizeof(T) &&
           request_size == sizeof(wire_header) + sizeof(T);
}

bool empty_payload(const wire_header& header, u32 request_size) {
    return header.payload_length == 0 && request_size == sizeof(wire_header);
}

bool checked_rect(const dirty_rect& rect, u32 width, u32 height) {
    return rect.width != 0 && rect.height != 0 && rect.x < width && rect.y < height &&
           rect.width <= width - rect.x && rect.height <= height - rect.y;
}
}

bool protocol_dispatcher::session_matches(const wire_header& header) const {
    return connected() && header.session == session_.value;
}

i32 protocol_dispatcher::write_reply(const wire_header& request, message_type type,
                                     window_id object, i64 result, const void* payload,
                                     u32 payload_length, u8* response,
                                     u32 response_capacity, u32& response_size) const {
    const u64 total = sizeof(wire_header) + payload_length;
    if (payload_length > max_wire_payload || total > response_capacity) {
        response_size = 0;
        return static_cast<i32>(dispatch_result::resources);
    }
    const u64 response_session = session_.value != 0 ? session_.value : request.session;
    wire_header header{protocol_version, static_cast<u32>(total), type, 0,
                       request.sequence, response_session, object.value, payload_length, 0};
    copy_bytes(response, &header, sizeof(header));
    if (payload_length != 0) copy_bytes(response + sizeof(header), payload, payload_length);
    response_size = static_cast<u32>(total);
    (void)result;
    return static_cast<i32>(dispatch_result::ok);
}

i32 protocol_dispatcher::write_status(const wire_header& request, window_id object,
                                      i64 result, u8* response, u32 response_capacity,
                                      u32& response_size) const {
    const status_payload status{result};
    return write_reply(request, message_type::ack, object, result, &status,
                       sizeof(status), response, response_capacity, response_size);
}

i32 protocol_dispatcher::dispatch(const u8* request, u32 request_size, u8* response,
                                   u32 response_capacity, u32& response_size) {
    response_size = 0;
    if (!request || !response || request_size < sizeof(wire_header) ||
        response_capacity < sizeof(wire_header)) return static_cast<i32>(dispatch_result::malformed);

    wire_header header{};
    copy_bytes(&header, request, sizeof(header));
    if (header.version != protocol_version || header.size != request_size ||
        header.payload_length != request_size - sizeof(wire_header) ||
        header.payload_length > max_wire_payload || header.reserved != 0 || header.flags != 0 ||
        header.sequence == 0 || header.sequence <= last_sequence_) {
        return static_cast<i32>(dispatch_result::malformed);
    }
    const u8* payload = request + sizeof(wire_header);

    if (header.type == message_type::hello) {
        if (connected() || header.session != 0 || header.object != 0 ||
            !payload_is<hello_payload>(header, request_size)) {
            return static_cast<i32>(dispatch_result::denied);
        }
        hello_payload hello{};
        copy_bytes(&hello, payload, sizeof(hello));
        if (hello.client_version != protocol_version || owner_ == 0 ||
            (hello.capabilities & ~known_capabilities) != 0 ||
            hello.requested_width > 800 || hello.requested_height > 600) {
            return static_cast<i32>(dispatch_result::unsupported);
        }
        u32 granted = hello.capabilities;
        if (!(shared_ && shared_->enabled())) granted &= ~capability_shared_tiles;
        if (!service_->has_clipboard() || !admission_ || !admission_->valid(ticket_))
            granted &= ~capability_text_clipboard;
        if (!(granted & capability_input_state) || !admission_ || !admission_->valid(ticket_))
            granted &= ~capability_appearance;
        if ((granted & capability_shell_windows) && (!admission_ || !admission_->desktop(ticket_, owner_)))
            granted &= ~capability_shell_windows;
        const auto session = service_->connect(owner_, launch_activation_, granted, admission_, ticket_);
        if (session.value == 0) return static_cast<i32>(dispatch_result::resources);
        session_ = session;
        last_sequence_ = header.sequence;
        capabilities_ = granted;
        const hello_reply_payload reply{protocol_version, capabilities_, 800, 600, session.value, 0};
        return write_reply(header, message_type::hello_reply, {}, 0, &reply,
                           sizeof(reply), response, response_capacity, response_size);
    }

    if (!session_matches(header)) return static_cast<i32>(dispatch_result::denied);
    if (header.type == message_type::disconnect) {
        if (!empty_payload(header, request_size) || header.object != 0) {
            return static_cast<i32>(dispatch_result::malformed);
        }
        last_sequence_ = header.sequence;
        const bool disconnected = service_->disconnect(session_);
        session_ = {};
        frame_ = {};
        if (shared_) shared_->close();
        shared_token_ = 0;
        return write_status(header, {}, disconnected ? 0 : -1, response,
                            response_capacity, response_size);
    }

    i64 result = static_cast<i64>(dispatch_result::malformed);
    window_id object{header.object};
    switch (header.type) {
    case message_type::publish_appearance: {
        if (!(capabilities_ & capability_appearance)) { result = i64(dispatch_result::unsupported); break; }
        if (!object.valid() || !payload_is<appearance_payload>(header, request_size)) break;
        if (response_capacity < sizeof(wire_header) + sizeof(status_payload))
            return static_cast<i32>(dispatch_result::resources);
        appearance_payload value{};
        copy_bytes(&value, payload, sizeof(value));
        result = service_->publish_appearance(session_, object, value);
        break;
    }
    case message_type::clipboard_write:
    case message_type::clipboard_read: {
        if (!(capabilities_ & capability_text_clipboard)) {
            result = static_cast<i64>(dispatch_result::unsupported);
            break;
        }
        if (!object.valid() || header.payload_length < sizeof(clipboard_part)) break;
        if (response_capacity < sizeof(wire_header) + sizeof(status_payload))
            return static_cast<i32>(dispatch_result::resources);
        clipboard_part part{};
        copy_bytes(&part, payload, sizeof(part));
        if (header.type == message_type::clipboard_write) {
            result = service_->write_clipboard(session_, object, part, payload + sizeof(part),
                                               header.payload_length - u32(sizeof(part)));
            break;
        }
        if (header.payload_length != sizeof(part)) break;
        clipboard_packet packet;
        u32 length = 0;
        result = service_->read_clipboard(session_, object, part, packet,
                                          response_capacity - u32(sizeof(wire_header)), length);
        if (result) break;
        last_sequence_ = header.sequence;
        return write_reply(header, header.type, object, 0, &packet, length,
                           response, response_capacity, response_size);
    }
    case message_type::application_windows: {
        if (header.object || !payload_is<application_windows_payload>(header, request_size)) break;
        application_windows_payload query{};
        copy_bytes(&query, payload, sizeof(query));
        if (!query.pid || !query.generation) break;
        application_windows_reply windows{};
        if (!service_->application_windows(session_, query, windows)) {
            result = static_cast<i64>(dispatch_result::denied);
            break;
        }
        last_sequence_ = header.sequence;
        return write_reply(header, header.type, {}, 0, &windows, sizeof(windows),
                           response, response_capacity, response_size);
    }
    case message_type::manage_window: {
        if (!object.valid() || !payload_is<manage_window_payload>(header, request_size)) break;
        manage_window_payload command{};
        copy_bytes(&command, payload, sizeof(command));
        if (!command.pid || !command.generation || command.reserved ||
            command.action < window_action::activate || command.action > window_action::request_close) break;
        if (response_capacity < sizeof(wire_header) + sizeof(status_payload))
            return static_cast<i32>(dispatch_result::resources);
        result = service_->manage_window(session_, object, command);
        break;
    }
    case message_type::cursor_shape: {
        if (header.object != 0 || !payload_is<cursor_shape_payload>(header, request_size)) break;
        cursor_shape_payload cursor{};
        copy_bytes(&cursor, payload, sizeof(cursor));
        if (cursor.reserved != 0 || static_cast<u32>(cursor.shape) > static_cast<u32>(cursor_shape::zoom_out)) break;
        service_->set_cursor_shape(cursor.shape);
        result = 0;
        break;
    }
    case message_type::acquire_shared_buffer: {
        if (header.object || !empty_payload(header, request_size)) break;
        if (!(capabilities_ & capability_shared_tiles)) {
            result = static_cast<i64>(dispatch_result::unsupported); break;
        }
        if (shared_token_) { result = static_cast<i64>(dispatch_result::busy); break; }
        shared_buffer_payload binding{};
        if (!shared_->acquire(owner_, binding)) {
            result = static_cast<i64>(dispatch_result::resources); break;
        }
        shared_token_ = binding.grant_handle;
        last_sequence_ = header.sequence;
        return write_reply(header, message_type::acquire_shared_buffer, {}, 0,
                           &binding, sizeof(binding), response, response_capacity, response_size);
    }
    case message_type::release_shared_buffer: {
        if (header.object || !payload_is<shared_buffer_payload>(header, request_size)) break;
        shared_buffer_payload binding{};
        copy_bytes(&binding, payload, sizeof(binding));
        if (binding.bytes || binding.reserved) break;
        if (!shared_ || !shared_token_ || binding.grant_handle != shared_token_) {
            result = static_cast<i64>(dispatch_result::denied); break;
        }
        // The client relinquishes its mapping before this explicit revocation.
        // If another thread pins it, keep the one retiring object and retry.
        if (!shared_->release(shared_token_)) { result = static_cast<i64>(dispatch_result::busy); break; }
        shared_token_ = 0;
        result = 0;
        break;
    }
    case message_type::create_window: {
        if (header.object != 0 || !payload_is<create_window_payload>(header, request_size)) break;
        create_window_payload create{};
        copy_bytes(&create, payload, sizeof(create));
        object = service_->create_window(session_, create);
        result = object.valid() ? 0 : static_cast<i64>(dispatch_result::resources);
        break;
    }
    case message_type::destroy_window:
        if (!object.valid() || !empty_payload(header, request_size)) break;
        result = service_->destroy_window(session_, object) ? 0 : static_cast<i64>(dispatch_result::denied);
        if (result == 0 && frame_.window == object) frame_ = {};
        break;
    case message_type::configure: {
        if (!object.valid() || !payload_is<configure_payload>(header, request_size)) break;
        configure_payload configure{};
        copy_bytes(&configure, payload, sizeof(configure));
        result = service_->configure_window(session_, object, configure) ? 0 : static_cast<i64>(dispatch_result::denied);
        // Geometry changes retire in-flight tiles. A later commit must not
        // apply an old-size staging buffer to the newly configured window.
        if (result == 0 && frame_.window == object) frame_ = {};
        break;
    }
    case message_type::focus:
        if (!object.valid() || !empty_payload(header, request_size)) break;
        result = service_->focus_window(session_, object) ? 0 : static_cast<i64>(dispatch_result::denied);
        break;
    case message_type::input_appearance:
    case message_type::input_state:
    case message_type::input: {
        if (!object.valid() || !empty_payload(header, request_size)) break;
        const auto* window = service_->get_window(object);
        if (!window || window->owner != owner_) { result = static_cast<i64>(dispatch_result::denied); break; }
        if (header.type != message_type::input) {
            const bool appearance = header.type == message_type::input_appearance;
            if (!(capabilities_ & capability_input_state) || (appearance && !(capabilities_ & capability_appearance))) {
                result = static_cast<i64>(dispatch_result::unsupported);
                break;
            }
            const u32 bytes = appearance ? sizeof(input_appearance_reply) : sizeof(input_state_reply);
            if (response_capacity < sizeof(wire_header) + bytes)
                return static_cast<i32>(dispatch_result::resources);
            input_appearance_reply packet{};
            auto& state = packet.input;
            if (appearance) packet.appearance = service_->appearance_for(session_);
            if (window->focused) state.flags |= input_focused;
            if (service_->take_input(session_, object, state.event)) state.flags |= input_present;
            last_sequence_ = header.sequence;
            return write_reply(header, header.type, object, 0, &packet, bytes,
                               response, response_capacity, response_size);
        }
        if (response_capacity < sizeof(wire_header) + sizeof(input_payload))
            return static_cast<i32>(dispatch_result::resources);
        input_payload event{};
        if (service_->take_input(session_, object, event)) {
            last_sequence_ = header.sequence;
            return write_reply(header, message_type::input, object, 0, &event, sizeof(event),
                               response, response_capacity, response_size);
        }
        result = static_cast<i64>(dispatch_result::busy);
        break;
    }
    case message_type::file_drag_begin:
        if(!object.valid()||!header.payload_length||header.payload_length>max_file_offer)break;
        result=service_->begin_file_drag(session_,object,payload,header.payload_length);break;
    case message_type::file_drag_cancel:
        if(!empty_payload(header,request_size))break;
        result=service_->cancel_file_drag(session_,object);break;
    case message_type::file_drag_status:
        if(!empty_payload(header,request_size))break;
        result=service_->file_drag_status(session_,object);break;
    case message_type::file_drop_poll: {
        if (!empty_payload(header, request_size)) break;
        // Taking the drop consumes its one delivery. Confirm that the
        // transport can carry a successful reply before changing that state.
        if (response_capacity < sizeof(wire_header) + sizeof(file_drop_payload))
            return static_cast<i32>(dispatch_result::resources);
        file_drop_payload drop{};
        if(service_->take_file_drop(session_,object,drop)) {
            last_sequence_=header.sequence;
            return write_reply(header,message_type::file_drop_poll,object,0,&drop,sizeof(drop),response,response_capacity,response_size);
        }
        result=static_cast<i64>(dispatch_result::busy);break;
    }
    case message_type::file_drop_complete: {
        if(header.payload_length!=16)break;
        u64 serial{};i64 outcome{};copy_bytes(&serial,payload,8);copy_bytes(&outcome,payload+8,8);
        result=service_->complete_file_drop(session_,object,serial,outcome);break;
    }
    case message_type::begin_frame: {
        if (!object.valid() || !payload_is<frame_payload>(header, request_size) || frame_.active) break;
        frame_payload frame{};
        copy_bytes(&frame, payload, sizeof(frame));
        if (frame.frame_serial == 0 || frame.width == 0 || frame.height == 0 ||
            frame.width > 800 || frame.height > 600 || frame.stride < frame.width * 4u ||
            frame.stride % 4u != 0 ||
            frame.bytes > max_frame_bytes || frame.bytes < u64(frame.stride) * frame.height ||
            frame.format != pixel_format::argb8888_premultiplied) break;
        const auto* window = service_->get_window(object);
        if (!window || window->owner != owner_) { result = static_cast<i64>(dispatch_result::denied); break; }
        if (frame.width != window->width || frame.height != window->height ||
            frame.frame_serial <= window->accepted_frame) break;
        if (!service_->begin_frame(session_, object)) { result = static_cast<i64>(dispatch_result::denied); break; }
        frame_ = {true, object, frame.frame_serial, frame.width, frame.height,
                  frame.stride, frame.bytes, {}, false};
        result = 0;
        break;
    }
    case message_type::write_tile:
    case message_type::write_shared_tile: {
        const bool shared = header.type == message_type::write_shared_tile;
        if (!object.valid() || header.payload_length < sizeof(tile_payload) ||
            request_size != sizeof(wire_header) + header.payload_length ||
            !frame_.active || frame_.window != object) break;
        tile_payload tile{};
        copy_bytes(&tile, payload, sizeof(tile));
        if (tile.frame_serial != frame_.serial || tile.width == 0 || tile.height == 0 || tile.reserved != 0 ||
            !checked_rect({tile.x, tile.y, tile.width, tile.height}, frame_.width, frame_.height) ||
            u64(tile.width) * tile.height * 4 != tile.source_length ||
            (!shared && tile.source_length != header.payload_length - sizeof(tile_payload)) ||
            tile.source_offset != u64(tile.y) * frame_.stride + u64(tile.x) * 4 ||
            u64(tile.y + tile.height - 1) * frame_.stride + u64(tile.x + tile.width) * 4 > frame_.bytes ||
            u64(tile.width) * 4 > frame_.stride) break;
        const u8* pixels = payload + sizeof(tile);
        if (shared) {
            if (!payload_is<shared_tile_payload>(header, request_size)) break;
            shared_tile_payload upload{};
            copy_bytes(&upload, payload, sizeof(upload));
            if (upload.reserved || upload.buffer_offset > shared_buffer_bytes ||
                tile.source_length > shared_buffer_bytes - upload.buffer_offset) break;
            if (!(capabilities_ & capability_shared_tiles) || !shared_token_ ||
                upload.buffer_token != shared_token_ ||
                !shared_->snapshot(shared_token_, upload.buffer_offset, tile.source_length, pixels)) {
                result = static_cast<i64>(dispatch_result::denied); break;
            }
        }
        result = service_->write_tile(session_, object, tile, pixels, tile.source_length)
            ? 0 : static_cast<i64>(dispatch_result::denied);
        if (result == 0) {
            if (!frame_.has_changes) frame_.changed = {tile.x, tile.y, tile.width, tile.height};
            else {
                const u32 left = tile.x < frame_.changed.x ? tile.x : frame_.changed.x;
                const u32 top = tile.y < frame_.changed.y ? tile.y : frame_.changed.y;
                const u32 right = tile.x + tile.width > frame_.changed.x + frame_.changed.width ?
                                      tile.x + tile.width : frame_.changed.x + frame_.changed.width;
                const u32 bottom = tile.y + tile.height > frame_.changed.y + frame_.changed.height ?
                                       tile.y + tile.height : frame_.changed.y + frame_.changed.height;
                frame_.changed = {left, top, right - left, bottom - top};
            }
            frame_.has_changes = true;
        }
        break;
    }
    case message_type::commit_frame: {
        if (!object.valid() || !frame_.active || frame_.window != object ||
            header.payload_length < sizeof(commit_payload)) break;
        commit_payload commit{};
        copy_bytes(&commit, payload, sizeof(commit));
        const u64 expected = sizeof(commit_payload) + u64(commit.dirty_rect_count) * sizeof(dirty_rect);
        if (commit.frame_serial != frame_.serial || commit.dirty_rect_count > max_dirty_rects || commit.flags != 0 ||
            expected != header.payload_length) break;
        bool valid = true;
        for (u32 i = 0; i < commit.dirty_rect_count; ++i) {
            dirty_rect rect{};
            copy_bytes(&rect, payload + sizeof(commit) + i * sizeof(rect), sizeof(rect));
            valid &= checked_rect(rect, frame_.width, frame_.height);
        }
        // Damage is derived from accepted writes, never solely from a client
        // hint that could omit a modified pixel.
        if (valid && service_->accept_frame(session_, object, commit.frame_serial,
                                            &frame_.changed, frame_.has_changes ? 1u : 0u)) {
            result = 0;
            frame_ = {};
        } else {
            result = static_cast<i64>(dispatch_result::denied);
        }
        break;
    }
    case message_type::cancel_frame:
        if (!object.valid() || !empty_payload(header, request_size) ||
            !frame_.active || frame_.window != object) break;
        if (!service_->cancel_frame(session_, object)) {
            result = static_cast<i64>(dispatch_result::denied);
            break;
        }
        frame_ = {};
        result = 0;
        break;
    case message_type::close_request: {
        if (!object.valid() || !payload_is<close_payload>(header, request_size)) break;
        close_payload close{};
        copy_bytes(&close, payload, sizeof(close));
        if (close.reserved != 0) break;
        result = service_->destroy_window(session_, object) ? 0 : static_cast<i64>(dispatch_result::denied);
        if (result == 0 && frame_.window == object) frame_ = {};
        break;
    }
    default:
        result = static_cast<i64>(dispatch_result::unsupported);
        break;
    }
    last_sequence_ = header.sequence;
    return write_status(header, object, result, response, response_capacity, response_size);
}

void protocol_dispatcher::transport_closed() {
    if (session_.value != 0) (void)service_->disconnect(session_);
    session_ = {};
    frame_ = {};
    if (shared_) shared_->close();
    shared_token_ = 0;
    capabilities_ = 0;
}

} // namespace xos::interactium
