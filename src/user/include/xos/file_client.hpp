// SPDX-License-Identifier: MIT AND Apache-2.0
// Historical MIT base and pre-migration Apache-2.0 grants are retained.
#pragma once
#include <xos/file_abi.hpp>
#include <xos/application_file_abi.hpp>

namespace xos::file {
// Local transport result, never a files-v2 service status. A deadline which
// expires after send poisons the process session; init cannot revive it.
inline constexpr i64 transport_timeout = -1001;
struct entry {
    char name[max_name];
    u32 size;
    u32 version;
    bool directory;
};

class pin_snapshot_source {
    friend class client;
    u64 provider_ = 0;
};

class client {
public:
    bool init();
    // Zero restores the historical unbounded API. A finite value is an
    // absolute CLOCK_MONOTONIC nanosecond deadline for every call and lock.
    bool set_deadline(u64 absolute_ns) {
        if (absolute_ns > 0x7fffffffffffffffULL) return false;
        deadline_ = absolute_ns;
        return true;
    }
    u64 deadline() const { return deadline_; }
    i64 ping();
    // Returns the aggregate only on an authenticated bootstrap Files session.
    // Service, transport, and malformed-reply failures leave output unchanged.
    i64 query_resources(resource_snapshot& output);
    i64 application_exchange(const application_file::request& input, application_file::response& output);
    // Same bootstrap authority; sampling does not operate or reopen a device.
    i64 query_storage(storage_snapshot& output);
    // Explicit administrative recovery. Every prior handle becomes invalid,
    // including when reset, reopen or filesystem recovery subsequently fails.
    i64 recover_storage();
    i64 list(entry* entries, u32 capacity, u32& count);
    i64 list(const char* path, entry* entries, u32 capacity, u32& count, u32& cursor);
    i64 list(u32 directory_handle, entry* entries, u32 capacity, u32& count, u32& cursor);
    i64 set_cwd(const char* path, u64 target_pid = 0, bool initialize_only = false);
    i64 set_cwd_handle(u32 directory_handle);
    i64 get_cwd(char* path, u32 capacity);
    i64 resolve_path(const char* path, char* absolute, u32 capacity);
    i64 stat(const char* path, u32& size, u32& version);
    i64 stat_info(const char* path, u32& size, u32& attributes);
    i64 stat_info(const char* path, u32& size, u32& attributes, u32& identity);
    i64 stat_info(const char* path, u32& size, u32& attributes, u32& identity, u64& mtime);
    i64 stat_info(const char* path, u32& size, u32& attributes, u32& identity,
                  u64& mtime, u32& mode);
    i64 anonymous(u32& handle);
    i64 seal_anonymous(u32 handle);
    i64 open(const char* path, u32 flags, u32& handle, u32& size, u32& version);
    // Retain immutable contents of the owned file with an independent offset.
    i64 retain_pin(u32 source_handle, u32& handle, u32& size, u32& inode);
    i64 fstat(u32 handle, u32& size, u32& attributes);
    i64 fstat(u32 handle, u32& size, u32& attributes, u32& identity);
    i64 fstat(u32 handle, u32& size, u32& attributes, u32& identity, u64& mtime);
    i64 fstat(u32 handle, u32& size, u32& attributes, u32& identity,
              u64& mtime, u32& mode);
    // 0 unknown, 1 legacy (length=0), 2 metadata_v1 (FMET record).
    u8 metadata_format() const { return metadata_format_; }
    i64 set_metadata(u32 handle, const char* path, u16 mask, u16 attr,
                     i64 atime_sec, i64 atime_nsec, i64 mtime_sec, i64 mtime_nsec);
    i64 read(u32 handle, void* data, u32 length);
    i64 write(u32 handle, const void* data, u32 length);
    i64 read_at(u32 handle, void* data, u32 length, u64 offset);
    i64 read_pin_snapshot(u32 handle, void* data, u32 length, u64 offset, pin_snapshot_source& source);
    i64 write_at(u32 handle, const void* data, u32 length, u64 offset);
    i64 seek(u32 handle, u32 offset);
    i64 seek(u32 handle, i64 offset, u32 origin);
    i64 truncate(u32 handle, u32 size);
    i64 transfer(u32 handle, u64 target_pid, u32& target_handle);
    i64 clone_session(u64 child_pid);
    i64 close(u32 handle);
    i64 replace(const char* path, const void* data, u32 length);
    i64 read_all(const char* path, void* data, u32 capacity, u32& length);
    i64 remove(const char* path);
    i64 remove_directory(const char* path);
    i64 mkdir(const char* path);
    i64 rename(const char* old_path, const char* new_path);
    // No fallback to rename: old Files services reject this operation.
    i64 rename_noreplace(const char* old_path, const char* new_path);
    i64 block_bench(u32 length);
    i64 sync();
    i64 maintenance_acquire();
    i64 maintenance_release();
    i64 begin_replace(const char* path, u32 length);
    i64 chunk_replace(u32 offset, const void* data, u32 length);
    i64 commit_replace();
    i64 abort_replace();

private:
    friend class retained_page_source;
    u64 deadline_ = 0;
    i64 decode_metadata(u64& mtime, u32& mode);
    u8 metadata_format_ = 0;
    i64 set_path(const char* path, char* target, u32& length);
    i64 call(op operation);
    i64 rename_impl(op operation, const char* old_path, const char* new_path);
    i64 decode_list(entry* entries, u32 capacity, u32& count, u32& cursor);
    i64 copy_response_path(char* path, u32 capacity);
    u32 send_handle_;
    u32 recv_handle_;
    u32 request_id_;
    u64 owner_pid_;
    request request_;
    response response_;
};

// A single, process-bound immutable file lease. Keep the client alive until
// destruction. Profiles without a Files session lock require caller serialization.
class retained_page_source {
public:
    static constexpr u32 page_bytes = 4096;

    explicit retained_page_source(client& source) : client_(source) {}
    ~retained_page_source();
    retained_page_source(const retained_page_source&) = delete;
    retained_page_source& operator=(const retained_page_source&) = delete;

    i64 retain(u32 source_handle);
    // Offset must be page-aligned. Positive results give the valid byte count
    // and write a full, zero-padded page. EOF and errors leave output untouched.
    i64 read_page(u64 offset, void* output);
    // A lock failure leaves the lease active. Once close starts it disables
    // reads, even if Files cannot confirm it. Retry or destruction uses the
    // same session for any pending close.
    i64 close();
    u32 size() const { return __atomic_load_n(&size_, __ATOMIC_RELAXED); }
    u32 inode() const { return __atomic_load_n(&inode_, __ATOMIC_RELAXED); }

private:
    bool owns_session() const;

    client& client_;
    u64 owner_pid_ = 0;
    u32 send_handle_ = 0;
    u32 receive_handle_ = 0;
    u32 handle_ = 0;
    u32 size_ = 0;
    u32 inode_ = 0;
    bool retired_ = false;
    u8 scratch_[page_bytes];
};
}
