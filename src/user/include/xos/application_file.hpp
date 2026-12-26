// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/application_file_abi.hpp>
#include <xos/file_client.hpp>

namespace xos::application_file {
// Keep this request/response owner off small stacks. Each operation is one
// authenticated Files exchange; uncertain mutations are never retried here.
class client {
public:
    bool init() { return transport_.init(); }
    bool set_deadline(u64 deadline) { return transport_.set_deadline(deadline); }
    i64 transport_result() const { return transport_result_; }
    volume_identity identity() const { return response_.identity; }
    result mount() { begin(action::mount); return call(); }
    result sync() { begin(action::sync); return call(); }
    result state(u64& sequence) {
        begin(action::state); const auto r = call();
        if (r == result::ok) sequence = response_.position;
        return r;
    }
    result grant(u64 child, u16 rights) {
        begin(action::grant); request_.offset = child; request_.flags = rights; return call();
    }
    result clone(u64 child, u16 rights) {
        begin(action::clone); request_.offset = child; request_.flags = rights; return call();
    }
    result create(const char* name, u32 mode, file_info& info) {
        begin(action::create); request_.mode = mode;
        if (!path(name, request_.name)) return result::invalid;
        const auto r = call(); if (r == result::ok) info = response_.info; return r;
    }
    result stat(const char* name, file_info& info) {
        begin(action::stat); if (!path(name, request_.name)) return result::invalid;
        const auto r = call(); if (r == result::ok) info = response_.info; return r;
    }
    result fstat(u32 handle, file_info& info) {
        begin(action::fstat); request_.handle = handle;
        const auto r = call(); if (r == result::ok) info = response_.info; return r;
    }
    result list(file_info* entries, u32 capacity, u32& count) {
        count = 0; begin(action::list); const auto r = call();
        if (r != result::ok) return r;
        if (response_.length % sizeof(file_info)) return result::transport_error;
        const u32 needed = response_.length / sizeof(file_info);
        if (capacity < needed || (!entries && needed)) return result::no_space;
        if (needed) __builtin_memcpy(entries, response_.data, response_.length);
        count = needed; return result::ok;
    }
    result open(const char* name, u16 access, u32& handle, file_info& info) {
        begin(action::open); request_.flags = access;
        if (!path(name, request_.name)) return result::invalid;
        const auto r = call();
        if (r == result::ok) { if (!response_.handle) return result::transport_error;
            handle = response_.handle; info = response_.info; }
        return r;
    }
    result close(u32 handle) { begin(action::close); request_.handle = handle; return call(); }
    result read(u32 handle, u64 offset, void* data, u32 length, u32& actual) {
        actual = 0;
        if (length > data_bytes || (!data && length)) return result::invalid;
        begin(action::read); request_.handle = handle; request_.offset = offset; request_.length = length;
        const auto r = call(); if (r != result::ok) return r;
        if (response_.length > length) return result::transport_error;
        if (response_.length) __builtin_memcpy(data, response_.data, response_.length);
        actual = response_.length; return result::ok;
    }
    result write(u32 handle, u64 offset, const void* data, u32 length, u64& end) {
        if (length > data_bytes || (!data && length)) return result::invalid;
        begin(action::write); request_.handle = handle; request_.offset = offset; request_.length = length;
        if (length) __builtin_memcpy(request_.data, data, length);
        const auto r = call();
        if (r == result::ok) {
            if (response_.length != length) return result::transport_error;
            end = response_.position;
        }
        return r;
    }
    result truncate(u32 handle, u64 length) {
        begin(action::truncate); request_.handle = handle; request_.offset = length; return call();
    }
    result chmod(u32 handle, u32 mode) {
        begin(action::chmod); request_.handle = handle; request_.mode = mode; return call();
    }
    result rename(const char* before, const char* after, bool replace = false) {
        begin(action::rename); request_.flags = replace ? 1 : 0;
        if (!path(before, request_.name) || !path(after, request_.target)) return result::invalid;
        return call();
    }
    result unlink(const char* name) {
        begin(action::unlink); if (!path(name, request_.name)) return result::invalid; return call();
    }
private:
    static bool path(const char* text, char* output) {
        if (!text) return false;
        u32 length = 0;
        while (length < name_bytes && text[length]) ++length;
        if (!length || length == name_bytes) return false;
        __builtin_memcpy(output, text, length); return true;
    }
    void begin(action operation) {
        request_ = {}; request_.version = version; request_.size = sizeof(request_);
        request_.operation = static_cast<u16>(operation);
    }
    result call() {
        transport_result_ = transport_.application_exchange(request_, response_);
        return transport_result_ ? result::transport_error : static_cast<result>(response_.result_code);
    }
    file::client transport_;
    request request_{};
    response response_{};
    i64 transport_result_ = 0;
};
}
