// SPDX-License-Identifier: Apache-2.0
#include "service_loop.hpp"

namespace xos::interactium {

loop_result service_loop::step(u8* bulk_buffer, u32 bulk_capacity, u32* bulk_size) {
    if (transport_ == nullptr) return loop_result::transport_error;
    if (closed_) return loop_result::session_closed;
    if (transport_->closed()) {
        dispatcher_.transport_closed();
        transport_->close();
        closed_ = true;
        return loop_result::session_closed;
    }

    u8 request[max_wire_message]{};
    u8 response[max_wire_message]{};
    u32 request_size = 0;
    u32 received_bulk = 0;
    if (bulk_size) *bulk_size = 0;
    const i32 received = bulk_buffer
        ? transport_->receive_buffer(request, sizeof(request), request_size,
                                     bulk_buffer, bulk_capacity, received_bulk)
        : transport_->receive(request, sizeof(request), request_size);
    if (received == transport_again) return loop_result::again;
    if (received < 0 || static_cast<u32>(received) != request_size ||
        request_size > sizeof(request) || request_size == 0) {
        dispatcher_.transport_closed();
        transport_->close();
        closed_ = true;
        return loop_result::transport_error;
    }

    u32 response_size = 0;
    const i32 dispatched = dispatcher_.dispatch(request, request_size, response,
                                                sizeof(response), response_size,
                                                bulk_buffer, received_bulk);
    if (bulk_size) *bulk_size = received_bulk;
    if (response_size != 0 && transport_->send(response, response_size) !=
                                   static_cast<i32>(response_size)) {
        dispatcher_.transport_closed();
        transport_->close();
        closed_ = true;
        return loop_result::transport_error;
    }
    if (!dispatcher_.connected()) {
        closed_ = true;
        return loop_result::session_closed;
    }
    return dispatched == 0 ? loop_result::progressed : loop_result::protocol_error;
}

} // namespace xos::interactium
