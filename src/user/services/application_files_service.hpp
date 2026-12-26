// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/application_file_abi.hpp>
#include "../storage/application_files.hpp"

namespace xos::user::application_files {
namespace wire = xos::application_file;
namespace storage = xos::user::application_volume;
struct actor { u64 pid, parent_pid; u32 session; bool bootstrap; };
struct peers {
    void* context;
    bool (*lookup)(void*, u64, actor&);
};
// Called only by the serial Files dispatcher with kernel-authenticated actors.
// The client payload never supplies UID/GID or a session identity.
class service {
public:
    static constexpr u32 handles_per_session = 64, description_capacity = 128;
    constexpr service(storage::volume& volume, peers peers) : volume_(volume), files_(volume), peers_(peers) {}
    storage::status mount();
    void dispatch(actor source, const wire::request& request, wire::response& response);
    void disconnect(u64 pid);
    void invalidate();
    bool mounted() const { return ready_; }
private:
    struct description { u64 object_id = 0, position = 0; u32 references = 0; u16 access = 0; };
    struct handle { u32 token = 0, description = 0; };
    struct session {
        u64 pid = 0;
        u16 authority = 0;
        handle handles[handles_per_session]{};
    };
    static wire::result translate(storage::status status);
    static void metadata(const storage::file_info&, wire::file_info&);
    wire::result close(handle& entry);
    void clear_session(session& entry);
    u64 next_transaction() const;
    bool peer(actor source, u64 target, actor& output) const;
    description* lookup(session& owner, u32 token, handle*& entry);
    wire::result operation(actor source, session& owner, const wire::request&, wire::response&);
    storage::volume& volume_;
    storage::file_store files_;
    peers peers_;
    bool ready_ = false;
    u32 next_handle_ = 0;
    u64 mount_generation_ = 0;
    session sessions_[file::max_sessions]{};
    description descriptions_[description_capacity]{};
    storage::file_info listing_[storage::max_files]{};
};

// Native instance selected by the sealed application-region build profile.
void native_start();
// Pure local readiness; never opens, queries, flushes or resets the device.
bool native_ready();
// Revoke every old application owner before recovering the sealed region.
// Failure leaves the consumer offline; it never formats or replays a request.
storage::status native_recover();
void native_suspend();
void native_disconnect(u64 pid);
void native_request(actor source, const file::request& request, file::response& response);
}
