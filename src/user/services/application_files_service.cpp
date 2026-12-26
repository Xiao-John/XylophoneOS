// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "application_files_service.hpp"

namespace xos::user::application_files {
namespace {
constexpr storage::principal user{wire::compatibility_uid, wire::compatibility_gid};
constexpr storage::principal service_owner{0, 0};
bool zero(const void* data, u32 size) {
    const auto* bytes = static_cast<const u8*>(data);
    for (u32 i = 0; i < size; ++i) if (bytes[i]) return false;
    return true;
}
bool name(const char* text) {
    u32 count = 0;
    while (count < wire::name_bytes && text[count]) ++count;
    return count && count < wire::name_bytes && zero(text + count, wire::name_bytes - count);
}
}
wire::result service::translate(storage::status status) {
    using s = storage::status;
    using r = wire::result;
    switch (status) {
    case s::ok: return r::ok;
    case s::invalid: return r::invalid;
    case s::unformatted: return r::unformatted;
    case s::corrupt: return r::corrupt;
    case s::io_error: return r::io;
    case s::conflict: return r::conflict;
    case s::no_space: return r::no_space;
    case s::exhausted: return r::exhausted;
    case s::not_committed: return r::not_committed;
    case s::outcome_unknown: return r::outcome_unknown;
    case s::recovery_required: return r::recovery_required;
    case s::not_found: return r::not_found;
    case s::exists: return r::exists;
    case s::denied: return r::denied;
    }
    return r::invalid;
}
void service::metadata(const storage::file_info& from, wire::file_info& to) {
    to = {};
    to.object_id = from.object_id; to.size = from.size; to.content_generation = from.content_generation;
    to.uid = from.uid; to.gid = from.gid; to.mode = from.mode;
    to.flags = from.name[0] ? 0 : wire::info_unlinked;
    __builtin_memcpy(to.name, from.name, wire::name_bytes);
}
u64 service::next_transaction() const {
    const auto* root = volume_.current();
    return root && root->transaction_id != ~u64{0} ? root->transaction_id + 1 : 0;
}
void service::invalidate() {
    ready_ = false;
    for (auto& entry : sessions_) entry = {};
    for (auto& entry : descriptions_) entry = {};
}
storage::status service::mount() {
    if (mount_generation_ == ~u64{0}) return storage::status::exhausted;
    // A new recovery epoch revokes every old open and grant before reading disk.
    ++mount_generation_;
    invalidate();
    const auto result = files_.recover();
    ready_ = result == storage::status::ok;
    return result;
}
wire::result service::close(handle& entry) {
    if (!entry.token || !entry.description || entry.description > description_capacity) return wire::result::bad_handle;
    auto& opened = descriptions_[entry.description - 1];
    if (!opened.references) return wire::result::bad_handle;
    if (opened.references == 1) {
        const auto result = files_.release(opened.object_id, next_transaction());
        if (result != storage::status::ok) {
            ready_ = false;
            return translate(result);
        }
        opened = {};
    } else --opened.references;
    entry = {};
    return wire::result::ok;
}
void service::clear_session(session& entry) {
    for (auto& opened : entry.handles) if (opened.token) {
        if (ready_) (void)close(opened);
        opened = {};
    }
    entry = {};
}
void service::disconnect(u64 pid) {
    for (auto& entry : sessions_) if (entry.pid == pid) clear_session(entry);
}
bool service::peer(actor source, u64 target, actor& output) const {
    return target && target != source.pid && peers_.lookup &&
        peers_.lookup(peers_.context, target, output) && output.pid == target &&
        output.parent_pid == source.pid && output.session < file::max_sessions && output.session != source.session;
}
service::description* service::lookup(session& owner, u32 token, handle*& entry) {
    entry = nullptr;
    if (!token) return nullptr;
    for (auto& candidate : owner.handles) if (candidate.token == token) {
        if (!candidate.description || candidate.description > description_capacity) return nullptr;
        auto& opened = descriptions_[candidate.description - 1];
        if (!opened.references) return nullptr;
        entry = &candidate;
        return &opened;
    }
    return nullptr;
}
void service::dispatch(actor source, const wire::request& in, wire::response& out) {
    out = {};
    out.version = wire::version; out.size = sizeof(out);
    auto result = wire::result::invalid;
    if (source.pid && source.session < file::max_sessions && in.version == wire::version &&
        in.size == sizeof(in) && in.length <= wire::data_bytes) {
        auto& owner = sessions_[source.session];
        if (owner.pid != source.pid) { clear_session(owner); owner.pid = source.pid; }
        if (source.bootstrap) owner.authority = wire::authority_all;
        result = operation(source, owner, in, out);
    }
    // The file store may reject a corrupt data page while the volume root is
    // still valid. Consumer health must include the operation's actual result,
    // so old retained descriptions cannot keep a failed mount permanently busy.
    if (ready_ && (!volume_.current() || result == wire::result::corrupt ||
        result == wire::result::io || result == wire::result::not_committed ||
        result == wire::result::outcome_unknown || result == wire::result::recovery_required)) ready_ = false;
    if (result == wire::result::ok && ready_) {
        __builtin_memcpy(out.identity.uuid, volume_.current()->volume_uuid, sizeof(out.identity.uuid));
        out.identity.mount_generation = mount_generation_;
    } else {
        out = {}; out.version = wire::version; out.size = sizeof(out);
    }
    out.result_code = static_cast<u32>(result);
}
wire::result service::operation(actor source, session& owner, const wire::request& in, wire::response& out) {
    using a = wire::action;
    using r = wire::result;
    const auto action = static_cast<a>(in.operation);
    const bool named = action == a::create || action == a::stat || action == a::open ||
        action == a::rename || action == a::unlink;
    const bool handled = action == a::close || action == a::read || action == a::write ||
        action == a::truncate || action == a::chmod || action == a::fstat;
    if ((named ? !name(in.name) : !zero(in.name, sizeof(in.name))) ||
        (action == a::rename ? !name(in.target) : !zero(in.target, sizeof(in.target))) ||
        (!handled && in.handle) || (handled && !in.handle) ||
        (action != a::write && !zero(in.data, sizeof(in.data))) ||
        (action == a::write && !zero(in.data + in.length, sizeof(in.data) - in.length)) ||
        (action != a::read && action != a::write && in.length) ||
        (action != a::create && action != a::chmod && in.mode) ||
        (action != a::read && action != a::write && action != a::truncate &&
         action != a::grant && action != a::clone && in.offset) ||
        (action != a::open && action != a::rename && action != a::grant && action != a::clone && in.flags)) return r::invalid;
    if (action == a::mount) {
        if (!source.bootstrap) return r::denied;
        if (ready_ && files_.retained()) return r::busy;
        return translate(mount());
    }
    if (!ready_) return r::recovery_required;
    if (!owner.authority) return r::denied;
    if (action == a::state) { out.position = volume_.current()->sequence; return r::ok; }
    if (action == a::grant || action == a::clone) {
        if (!(owner.authority & wire::authority_delegate) || (in.flags & ~wire::authority_all) ||
            (in.flags & owner.authority) != in.flags) return r::denied;
        actor target{};
        if (!peer(source, in.offset, target)) return r::denied;
        auto& child = sessions_[target.session];
        if (child.pid && child.pid != target.pid) clear_session(child);
        if (!ready_) return r::recovery_required;
        if (action == a::clone) {
            if (!in.flags) return r::invalid;
            for (const auto& opened : child.handles) if (opened.token) return r::busy;
            for (const auto& opened : owner.handles) if (opened.token) {
                const auto& held = descriptions_[opened.description - 1];
                if (held.references == ~u32{0}) return r::exhausted;
                if (((held.access & wire::access_read) && !(in.flags & wire::authority_read)) ||
                    ((held.access & wire::access_write) && !(in.flags & wire::authority_write))) return r::denied;
            }
            child.pid = target.pid; child.authority = in.flags;
            for (u32 i = 0; i < handles_per_session; ++i) {
                child.handles[i] = owner.handles[i];
                if (child.handles[i].token) ++descriptions_[child.handles[i].description - 1].references;
            }
        } else {
            clear_session(child);
            if (!ready_) return r::recovery_required;
            child.pid = target.pid; child.authority = in.flags;
        }
        return r::ok;
    }
    const bool changes = action == a::create || action == a::write || action == a::truncate ||
        action == a::chmod || action == a::rename || action == a::unlink;
    if (changes && !(owner.authority & wire::authority_write)) return r::denied;
    if ((action == a::read || action == a::list || action == a::stat) &&
        !(owner.authority & wire::authority_read)) return r::denied;
    if (action == a::chmod && !(owner.authority & wire::authority_manage)) return r::denied;
    if (changes && !next_transaction()) return r::exhausted;
    storage::file_info info{};
    handle* entry = nullptr;
    description* opened = handled ? lookup(owner, in.handle, entry) : nullptr;
    if (handled && !opened) return r::bad_handle;
    if (action == a::open) {
        const u16 access = in.flags & (wire::access_read | wire::access_write);
        if (!access || (in.flags & ~(wire::access_read | wire::access_write | wire::access_append)) ||
            ((in.flags & wire::access_append) && !(access & wire::access_write))) return r::invalid;
        if ((access & owner.authority) != access) return r::denied;
        u32 handle_slot = 0, description_slot = 0;
        while (handle_slot < handles_per_session && owner.handles[handle_slot].token) ++handle_slot;
        while (description_slot < description_capacity && descriptions_[description_slot].references) ++description_slot;
        if (handle_slot == handles_per_session || description_slot == description_capacity) return r::no_space;
        if (next_handle_ == ~u32{0}) return r::exhausted;
        auto found = files_.stat(in.name, user, info);
        if (found != storage::status::ok) return translate(found);
        found = files_.retain(info.object_id, user,
            ((access & wire::access_read) ? 4u : 0u) | ((access & wire::access_write) ? 2u : 0u));
        if (found != storage::status::ok) return translate(found);
        descriptions_[description_slot] = {info.object_id, 0, 1, in.flags};
        out.handle = ++next_handle_;
        owner.handles[handle_slot] = {out.handle, description_slot + 1};
        metadata(info, out.info);
        return r::ok;
    }
    if (action == a::close) return close(*entry);
    if (action == a::read || action == a::write || action == a::truncate) {
        const u16 needed = action == a::read ? wire::access_read : wire::access_write;
        if (!(opened->access & needed)) return r::denied;
    }
    storage::status result = storage::status::invalid;
    switch (action) {
    case a::create: {
        u64 id = 0;
        result = files_.create(in.name, user, in.mode, next_transaction(), id);
        if (result == storage::status::ok) result = files_.stat_id(id, info);
        break;
    }
    case a::stat: result = files_.stat(in.name, user, info); break;
    case a::fstat: result = files_.stat_id(opened->object_id, info); break;
    case a::list: {
        u32 count = 0;
        result = files_.list(user, listing_, storage::max_files, count);
        if (result != storage::status::ok) break;
        for (u32 i = 0; i < count; ++i) {
            wire::file_info item{}; metadata(listing_[i], item);
            __builtin_memcpy(out.data + i * sizeof(item), &item, sizeof(item));
        }
        out.length = count * sizeof(wire::file_info);
        break;
    }
    case a::read: {
        u32 length = 0;
        result = files_.read(opened->object_id, service_owner, in.offset, out.data, in.length, length);
        if (result == storage::status::ok) { out.length = length; out.position = in.offset + length; }
        break;
    }
    case a::write: {
        u64 offset = in.offset;
        if (opened->access & wire::access_append) {
            result = files_.stat_id(opened->object_id, info);
            if (result != storage::status::ok) break;
            offset = info.size;
        }
        result = files_.write(opened->object_id, service_owner, offset, in.data, in.length, next_transaction());
        if (result == storage::status::ok) { out.length = in.length; out.position = offset + in.length; }
        break;
    }
    case a::truncate: result = files_.truncate(opened->object_id, service_owner, in.offset, next_transaction()); break;
    case a::chmod: result = files_.chmod(opened->object_id, user, in.mode, next_transaction()); break;
    case a::rename:
        if (in.flags > 1) return r::invalid;
        result = files_.rename(in.name, in.target, user, in.flags != 0, next_transaction()); break;
    case a::unlink: result = files_.unlink(in.name, user, next_transaction()); break;
    case a::sync: result = volume_.synchronize(); break;
    default: return r::invalid;
    }
    if (result == storage::status::ok &&
        (action == a::create || action == a::stat || action == a::fstat)) metadata(info, out.info);
    return translate(result);
}
}
