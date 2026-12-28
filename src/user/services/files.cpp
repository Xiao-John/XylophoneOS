// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT base and pre-migration Apache-2.0 grants are retained.
#include <xos/sdk.hpp>
#include <xos/file_abi.hpp>
#include <xos/ipc_v1.hpp>
#include <xos/elf.hpp>
#include <xos/text.hpp>
#include <stddef.h>
#include "ff.h"
#include "diskio.h"
#include "block_backend.hpp"
#if XOS_APPLICATION_VOLUME_BLOCKS
#include "application_files_service.hpp"
#endif
#include "files_resource_observation.hpp"
#include "files_read_sweep.hpp"
#include <xos/thread_abi.hpp>
#if XOS_FILES_UNCERTAIN_PROBE
#include "files_uncertain_probe.hpp"
#endif
#if XOS_FILES_PRIVATE_STORAGE_PROBE
#include "files_private_storage.hpp"
#endif
#if XOS_FILES_PRIVATE_CLIENT_PROBE
#include "files_private_broker.hpp"
#endif

namespace {
using namespace xos;
using namespace xos::file;
namespace resources = xos::user::files_resources;

constexpr char temp_name[] = "XOSTMP.TMP";
constexpr char backup_name[] = "XOSBAK.TMP";
constexpr char journal_name[] = "XOSJRNL.TMP";
constexpr char journal_temp_name[] = "XOSJRNT.TMP";
constexpr u32 disk_slack_clusters = 2;
// Eight-character FAT names avoid a second, unreserved short-name alias.
constexpr u32 anonymous_serial_limit = 100000;
[[maybe_unused]] constexpr u32 anonymous_collision_limit = 128;
u32 next_anonymous_serial;

struct open_record {
    u32 handle; // Zero denotes a free slot. next_handle never wraps.
    u32 description;

    bool occupied() const { return handle != 0; }
};

// A FIL is the shared inode's cache and FatFs lock. File offsets and access
// rights belong to descriptions; dup/fork references retain the description.
constexpr u32 max_file_objects = XOS_FILE_OBJECT_CAPACITY;
struct file_object {
    bool used;
    bool directory;
    bool anonymous;
    bool unlinked;
    bool null_device;
    bool closed;
    u32 references;
    u32 parent; // 0 is the permanent volume root.
    u16 inode;
    u32 directory_sector;
    u16 directory_offset;
    FIL file;
    char name[max_name];
    char backing[13]; // Reserved root name for an unlinked, referenced object.
    u32 metadata_attrib; // FAT attribute snapshot (AM_RDO drives mode projection).
    u64 mtime_sec;       // FAT mtime in Unix seconds; 0 means unknown.
};

struct open_description {
    bool used;
    u32 references;
    u32 object;
    u32 flags;
    u32 position;
};

struct client_session {
    u64 pid;
    u64 parent_pid;
    u32 request_handle;
    u32 response_handle;
    u32 cwd;
    bool cwd_initialized;
    open_record opens[max_open];
};

FATFS fs;
bool mounted;
bool recovery_failed;
ipc_channel resource_bootstrap_channel;
u64 maintenance_writer;
client_session sessions[max_sessions];
u32 generations[max_sessions];
open_description descriptions[max_open_descriptions];
file_object file_objects[max_file_objects];
file_object root_object{true, true, false, false, false, true, 0, 0, 1, 0, 0, {}, {}, {}, 0, 0};
request request_buffer;
response response_buffer;
u8 block_bench_buffer[4096];
FIL staging_file;
bool staging_active;
bool staging_open;
char staging_path[max_name];
u32 staging_parent;
char staging_leaf[max_name];
u64 staging_owner;
u32 staging_written;
u32 staging_total;

struct file_identity_key {
    u32 sector;
    u16 offset;
    u16 inode;
};

constexpr u16 dev_directory_inode = 0xfffe;
constexpr u16 null_device_inode = 0xffff;

// Inode 1 is the volume root; the top two identities are virtual objects.
// FAT identities are issued monotonically and
// never reused during this service lifetime, so removed entries cannot alias a
// later file. Once the 16-bit namespace is exhausted, identity queries fail.
constexpr u32 max_file_identities = 65532;
file_identity_key file_identities[max_file_identities];
u32 file_identity_count;
u32 next_file_inode = 2;

u64 resource_rejections[static_cast<u32>(resources::exhaustion::count)];
u64 resource_no_space_responses;

void count_resource_event(u64& counter) {
    if (counter != ~u64{0}) { ++counter; }
}

status resource_full(resources::exhaustion reason) {
    count_resource_event(resource_rejections[static_cast<u32>(reason)]);
    return status::full;
}

resources::snapshot observe_file_resources(resources::usage& sampled_peak) {
    resources::snapshot sample{};
    sample.session_limit = max_sessions;
    sample.handles_per_session = max_open;
    sample.description_limit = max_open_descriptions;
    sample.object_limit = max_file_objects;
    for (const auto& session : sessions) {
        if (session.pid == 0) { continue; }
        ++sample.used.sessions;
        u32 handles = 0;
        for (const auto& entry : session.opens) {
            if (entry.occupied()) { ++handles; }
        }
        sample.used.handles += handles;
        if (handles > sample.used.busiest_session) { sample.used.busiest_session = handles; }
    }
    bool pinned[max_file_objects]{};
    for (const auto& entry : descriptions) {
        if (!entry.used) continue;
        ++sample.used.descriptions;
        if (entry.references == 0) ++sample.closing_descriptions;
        if ((entry.flags & open_pin) && entry.object != 0) pinned[entry.object - 1] = true;
    }
    for (const bool has_pin : pinned)
        if (has_pin) ++sample.pinned_objects;
    for (const auto& entry : file_objects) {
        if (!entry.used) { continue; }
        ++sample.used.objects;
        if (entry.references == 0) { ++sample.cleanup_pending; }
    }
    const auto& used = sample.used;
    if (used.sessions > sampled_peak.sessions) { sampled_peak.sessions = used.sessions; }
    if (used.handles > sampled_peak.handles) { sampled_peak.handles = used.handles; }
    if (used.busiest_session > sampled_peak.busiest_session) { sampled_peak.busiest_session = used.busiest_session; }
    if (used.descriptions > sampled_peak.descriptions) { sampled_peak.descriptions = used.descriptions; }
    if (used.objects > sampled_peak.objects) { sampled_peak.objects = used.objects; }
    sample.sampled_peak = sampled_peak;
    sample.staging_active = staging_active;
    sample.identity_entries = file_identity_count;
    sample.identities_issued = next_file_inode - 2;
    sample.identity_limit = max_file_identities;
    if (mounted && !recovery_failed && fs.fs_type != 0 && fs.n_fatent > 2 && fs.csize != 0) {
        const u32 clusters = fs.n_fatent - 2;
        const u64 cluster_bytes = static_cast<u64>(fs.csize) * user::block_backend::sector_bytes;
        sample.volume.mounted = true;
        sample.volume.total_bytes = clusters * cluster_bytes;
        if (fs.free_clst <= clusters) {
            sample.volume.free_known = true;
            sample.volume.free_bytes = fs.free_clst * cluster_bytes;
        }
    }
    for (u32 index = 0; index < static_cast<u32>(resources::exhaustion::count); ++index) {
        sample.rejections[index] = resource_rejections[index];
    }
    sample.responses_no_space = resource_no_space_responses;
    return sample;
}


bool same_identity_key(const file_identity_key& left, const file_identity_key& right) {
    return left.sector == right.sector && left.offset == right.offset;
}

file_identity_key identity_key(const FILINFO& info) {
    return file_identity_key{info.xos_dir_sector, info.xos_dir_offset, 0};
}

file_identity_key identity_key(const FIL& file) {
    if (file.dir_ptr == nullptr || file.obj.fs == nullptr) { return file_identity_key{}; }
    const ptrdiff_t offset = file.dir_ptr - file.obj.fs->win;
    if (offset < 0 || offset >= FF_MAX_SS) { return file_identity_key{}; }
    return file_identity_key{static_cast<u32>(file.dir_sect), static_cast<u16>(offset), 0};
}

bool can_allocate_identity() {
    return file_identity_count < max_file_identities && next_file_inode < dev_directory_inode;
}

bool identity_for_key(file_identity_key key, u16& inode) {
    if (key.sector == 0) { return false; }
    for (u32 i = 0; i < file_identity_count; ++i) {
        if (same_identity_key(file_identities[i], key)) {
            inode = file_identities[i].inode;
            return true;
        }
    }
    if (!can_allocate_identity()) {
        (void)resource_full(resources::exhaustion::identities);
        return false;
    }
    inode = static_cast<u16>(next_file_inode++);
    key.inode = inode;
    file_identities[file_identity_count++] = key;
    return true;
}

bool identity_for_info(const FILINFO& info, u16& inode) {
    return identity_for_key(identity_key(info), inode);
}

bool identity_for_file(const FIL& file, u16& inode) {
    return identity_for_key(identity_key(file), inode);
}

bool forget_identity(file_identity_key key) {
    for (u32 i = 0; i < file_identity_count; ++i) {
        if (same_identity_key(file_identities[i], key)) {
            file_identities[i] = file_identities[--file_identity_count];
            return true;
        }
    }
    return false;
}

bool move_identity(file_identity_key old_key, file_identity_key new_key, u16 inode) {
    if (new_key.sector == 0) { return false; }
    for (u32 i = 0; i < file_identity_count; ++i) {
        if (file_identities[i].inode == inode && same_identity_key(file_identities[i], old_key)) {
            file_identities[i].sector = new_key.sector;
            file_identities[i].offset = new_key.offset;
            return true;
        }
    }
    return false;
}

u32 text_length(const char* text, u32 limit) {
    u32 length = 0;
    while (length < limit && text[length] != '\0') { ++length; }
    return length;
}

void copy_text(char* destination, const char* source) {
    const u32 length = text_length(source, max_name - 1);
    for (u32 i = 0; i <= length; ++i) { destination[i] = source[i]; }
}

char upper(char value) {
    return value >= 'a' && value <= 'z' ? static_cast<char>(value - 'a' + 'A') : value;
}

bool names_equal(const char* left, const char* right) {
    u32 i = 0;
    while (left[i] != '\0' && right[i] != '\0') {
        if (upper(left[i]) != upper(right[i])) { return false; }
        ++i;
    }
    return left[i] == '\0' && right[i] == '\0';
}

// Byte-exact spelling comparison. names_equal() folds case, so a caller that
// must reach FatFs for a case-only rename needs the raw bytes instead.
bool names_equal_exact(const char* left, const char* right) {
    u32 i = 0;
    while (left[i] != '\0' && left[i] == right[i]) { ++i; }
    return left[i] == right[i];
}

// FAT long names and generated short aliases can identify the same entry.
bool same_path_object(const char* left, const char* right) {
    if (names_equal(left, right)) { return true; }
    FILINFO a{}, b{};
    const FRESULT ar = f_stat(left, &a), br = f_stat(right, &b);
    if ((ar != FR_OK && ar != FR_NO_FILE && ar != FR_NO_PATH) ||
        (br != FR_OK && br != FR_NO_FILE && br != FR_NO_PATH)) { return true; }
    if (ar != FR_OK || br != FR_OK) { return false; }
    const auto ak = identity_key(a), bk = identity_key(b);
    return ak.sector != 0 && same_identity_key(ak, bk);
}

// True when `target` names an entry below the directory described by
// `source`. Comparison uses the on-disk directory entry identity, so FAT long
// name / short alias spelling differences cannot hide a descendant. Returns
// -1 on an I/O error so the caller can fail closed instead of continuing.
int directory_is_ancestor(const FILINFO& source, const char* target) {
    const file_identity_key source_key = identity_key(source);
    if (source_key.sector == 0) { return -1; }
    const u32 target_length = text_length(target, max_name);
    u32 cut = target_length;
    while (cut > 0) {
        while (cut > 0 && target[cut - 1] != '/') { --cut; }
        if (cut == 0) { break; }
        const u32 ancestor_length = cut - 1;
        if (ancestor_length == 0) { break; }
        char ancestor[max_name]{};
        for (u32 i = 0; i < ancestor_length; ++i) { ancestor[i] = target[i]; }
        FILINFO info{};
        const FRESULT result = f_stat(ancestor, &info);
        if (result == FR_OK) {
            if (same_identity_key(identity_key(info), source_key)) { return 1; }
        } else if (result != FR_NO_FILE && result != FR_NO_PATH) {
            return -1;
        }
        cut = ancestor_length;
    }
    return 0;
}

bool reserved_component(const char* begin, u32 length) {
    // Match the namespace already reserved by the offline disk-transfer API.
    // It includes anonymous backing names and denies normal path operations.
    if (length >= 7 && upper(begin[0]) == 'X' && upper(begin[1]) == 'O' &&
        upper(begin[2]) == 'S' && begin[length - 4] == '.' &&
        upper(begin[length - 3]) == 'T' && upper(begin[length - 2]) == 'M' &&
        upper(begin[length - 1]) == 'P') { return true; }
    const char* reserved[] = {temp_name, backup_name, journal_name, journal_temp_name};
    for (const char* name : reserved) {
        u32 i = 0;
        while (i < length && name[i] != '\0' && upper(begin[i]) == upper(name[i])) { ++i; }
        if (i == length && name[i] == '\0') { return true; }
    }
    return false;
}

// Protocol paths are validated UTF-8; FatFs stores long names as UTF-16.
bool normalize_path(const char* source, u32 source_length, char* output,
                    bool allow_root, bool allow_trailing_slash = false) {
    if (source_length == 0 || source_length >= max_name) { return false; }
    if (!xos::text::valid(source, source_length)) { return false; }
    for (u32 i = 0; i < source_length; ++i) {
        const u8 c = static_cast<u8>(source[i]);
        if (c < 0x20 || c == 0x7f || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|') { return false; }
    }
    if (source[source_length - 1] == '/' && !allow_trailing_slash &&
        !(allow_root && source_length == 1)) { return false; }
    u32 begin = source[0] == '/' ? 1 : 0;
    u32 end = source_length;
    if (allow_trailing_slash && end > begin && source[end - 1] == '/') { --end; }
    if (begin == end) {
        if (!allow_root) { return false; }
        output[0] = '\0';
        return true;
    }
    u32 out = 0;
    while (begin < end) {
        u32 component_end = begin;
        while (component_end < end && source[component_end] != '/') { ++component_end; }
        const u32 length = component_end - begin;
        if (length == 0 || (length == 1 && source[begin] == '.') ||
            (length == 2 && source[begin] == '.' && source[begin + 1] == '.') ||
            source[component_end - 1] == '.' || source[component_end - 1] == ' ' ||
            reserved_component(source + begin, length)) { return false; }
        if (out != 0) { output[out++] = '/'; }
        for (u32 i = begin; i < component_end; ++i) { output[out++] = source[i]; }
        if (out >= max_name) { return false; }
        begin = component_end + 1;
    }
    if (out == 0 || out >= max_name) { return false; }
    output[out] = '\0';
    return true;
}

u64 fat_to_unix(u16 fdate, u16 ftime) {
    if (fdate == 0) { return 0; }
    const u32 year = 1980u + ((fdate >> 9) & 0x7fu);
    const u32 month = (fdate >> 5) & 0x0fu;
    const u32 day = fdate & 0x1fu;
    const u32 hour = (ftime >> 11) & 0x1fu;
    const u32 minute = (ftime >> 5) & 0x3fu;
    const u32 second = (ftime & 0x1fu) * 2u;
    if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59) { return 0; }
    // Civil-from-days, valid for the FAT range (1980-2107).
    u32 y = year;
    const u32 m = month;
    y -= m <= 2 ? 1 : 0;
    const u32 era = y / 400u;
    const u32 yoe = y - era * 400u;
    const u32 mp = (m + 9u) % 12u;
    const u32 doy = (153u * mp + 2u) / 5u + day - 1u;
    const u32 doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    const u64 days = static_cast<u64>(era) * 146097ull + doe - 719468ull;
    return days * 86400ull + hour * 3600ull + minute * 60ull + second;
}

bool unix_to_fat(u64 seconds, u16& fdate, u16& ftime) {
    if (seconds == 0) { return false; }
    const u64 days = seconds / 86400ull;
    const u32 rem = static_cast<u32>(seconds % 86400ull);
    const u64 z = days + 719468ull;
    const u64 era = z / 146097ull;
    const u64 doe = z - era * 146097ull;
    const u64 yoe = (doe - doe / 1460ull + doe / 36524ull - doe / 146096ull) / 365ull;
    const u64 year = yoe + era * 400ull;
    const u64 doy = doe - (365ull * yoe + yoe / 4ull - yoe / 100ull);
    const u64 mp = (5ull * doy + 2ull) / 153ull;
    const u64 day = doy - (153ull * mp + 2ull) / 5ull + 1ull;
    const u64 month = mp < 10ull ? mp + 3ull : mp - 9ull;
    const u64 calendar_year = month <= 2ull ? year + 1ull : year;
    if (calendar_year < 1980ull || calendar_year > 2107ull) { return false; }
    fdate = static_cast<u16>(((calendar_year - 1980ull) << 9)
                             | (month << 5) | day);
    ftime = static_cast<u16>(((rem / 3600u) << 11) | (((rem / 60u) % 60u) << 5)
                             | ((rem % 60u) / 2u));
    return true;
}

status from_fr(FRESULT result) {
    switch (result) {
    case FR_OK: return status::ok;
    case FR_NO_FILE:
    case FR_NO_PATH:
    case FR_INVALID_NAME: return status::not_found;
    case FR_TOO_MANY_OPEN_FILES: return resource_full(resources::exhaustion::fat_locks);
    case FR_LOCKED: return status::busy;
    case FR_EXIST: return status::exists;
    case FR_WRITE_PROTECTED: return status::read_only_volume;
    case FR_DENIED: return status::access_denied;
    case FR_INVALID_OBJECT: return status::invalid;
    case FR_NOT_ENOUGH_CORE:
    case FR_MKFS_ABORTED: return status::no_space;
    default: return status::io;
    }
}

FIL& file_for(const open_description& description);

status object_path(u32 object, char* path, bool logical);
status append_path(const char* parent, const char* leaf, char* path);

constexpr u32 mode_regular = 0100000u;
constexpr u32 mode_directory = 0040000u;
constexpr u32 metadata_record_bytes = 24;

void write_stat_metadata(response& out, bool directory, u32 attrib, u64 mtime) {
    const u32 permissions = directory ? 0755u : (((attrib & AM_RDO) != 0) ? 0444u : 0644u);
    const u32 mode = (directory ? mode_directory : mode_regular) | permissions;
    u8* record = out.data;
    record[0] = 'F'; record[1] = 'M'; record[2] = 'E'; record[3] = 'T';
    record[4] = 1; record[5] = 0;                 // u16 version = 1
    record[6] = static_cast<u8>(metadata_record_bytes);
    record[7] = 0;                                // u16 record length = 24
    for (u32 i = 0; i < 8; ++i) { record[8 + i] = static_cast<u8>(mtime >> (8 * i)); }
    for (u32 i = 0; i < 4; ++i) { record[16 + i] = 0; } // mtime_nsec = 0 (FAT)
    for (u32 i = 0; i < 4; ++i) { record[20 + i] = static_cast<u8>(mode >> (8 * i)); }
    out.length = metadata_record_bytes;
}

status file_object_path(const file_object& object, char* path) {
    char parent[max_name];
    const status code = object_path(object.parent, parent, false);
    if (code != status::ok) { return code; }
    return append_path(parent, object.name, path);
}

status seek_description(open_description& description, u32 position) {
    return from_fr(f_lseek(&file_for(description), static_cast<FSIZE_t>(position)));
}

// Write zeros at the current end of file. FatFs extends a file when f_lseek
// moves past EOF, but the newly allocated clusters are not cleared, so every
// extension must go through real zero bytes instead of a bare seek.
status zero_fill(open_description& description, u32 count) {
    static constexpr u8 zeros[user::block_backend::sector_bytes * user::block_backend::max_transfer_sectors] = {};
    while (count != 0) {
        const UINT chunk = count > sizeof(zeros) ? static_cast<UINT>(sizeof(zeros))
                                                 : static_cast<UINT>(count);
        UINT written = 0;
        const FRESULT result = f_write(&file_for(description), zeros, chunk, &written);
        if (result != FR_OK) { return from_fr(result); }
        if (written != chunk) { return status::no_space; }
        count -= written;
    }
    return status::ok;
}

status grow_with_zeros(open_description& description, u32 from, u32 to) {
    if (to <= from) { return status::ok; }
    const status seek = seek_description(description, from);
    if (seek != status::ok) { return seek; }
    return zero_fill(description, to - from);
}

file_object& object_for(const open_description& description) {
    return description.object == 0 ? root_object : file_objects[description.object - 1];
}

FIL& file_for(const open_description& description) {
    return object_for(description).file;
}

open_description* description_for(open_record* item) {
    if (item == nullptr || item->description == 0 ||
        item->description > max_open_descriptions) { return nullptr; }
    open_description& description = descriptions[item->description - 1];
    return description.used ? &description : nullptr;
}

bool anonymous_path(const char* path) {
    if (text_length(path, max_name) != 12 || path[0] != 'X' || path[1] != 'O' ||
        path[2] != 'S' || !names_equal(path + 8, ".TMP")) { return false; }
    for (u32 index = 3; index < 8; ++index) {
        if (path[index] < '0' || path[index] > '9') { return false; }
    }
    return true;
}

void retain_object(u32 object) {
    if (object != 0) { ++file_objects[object - 1].references; }
}

status release_object(u32 object);

status object_path(u32 object, char* path, bool logical = false) {
    u32 chain[max_name / 2];
    u32 count = 0;
    while (object != 0) {
        const file_object& item = file_objects[object - 1];
        if (count == max_name / 2) { return status::name_too_long; }
        chain[count++] = object;
        if (item.unlinked) {
            if (logical) { return status::not_found; }
            break;
        }
        object = item.parent;
    }
    u32 used = 0;
    while (count != 0) {
        const file_object& item = file_objects[chain[--count] - 1];
        const char* name = item.unlinked ? item.backing : item.name;
        const u32 length = text_length(name, max_name);
        if (used + (used != 0) + length >= max_name) { return status::name_too_long; }
        if (used != 0) { path[used++] = '/'; }
        for (u32 i = 0; i < length; ++i) { path[used++] = name[i]; }
    }
    path[used] = '\0';
    return status::ok;
}

file_identity_key key_for_object(const file_object& object) {
    return file_identity_key{object.directory_sector, object.directory_offset, object.inode};
}

u32 find_object(file_identity_key key) {
    for (u32 i = 0; i < max_file_objects; ++i) {
        if (file_objects[i].used && same_identity_key(key_for_object(file_objects[i]), key)) {
            return i + 1;
        }
    }
    return 0;
}

bool read_image_bytes(void* context, u64 offset, u8* data, u32 length) {
    auto& file = *static_cast<FIL*>(context);
    UINT count = 0;
    return offset <= fat32_max_file_bytes &&
        f_lseek(&file, static_cast<FSIZE_t>(offset)) == FR_OK &&
        f_read(&file, data, length, &count) == FR_OK && count == length;
}

status inspect_image(FIL& file) {
    elf::load_plan plan{};
    const auto result = elf::inspect_reader(read_image_bytes, &file, f_size(&file),
                                            sdk::target_elf_machine(), plan);
    if (result == elf::error::none) { return status::ok; }
    return result == elf::error::io ? status::io : status::access_denied;
}

status inspect_path_image(const char* path, u32 object) {
    // Reuse the physical FIL if someone already has the file open. All
    // service operations have exclusive use of it for one request, and
    // logical offsets live in open_description, never in the FIL cursor.
    if (object != 0 && !file_objects[object - 1].closed) {
        return inspect_image(file_objects[object - 1].file);
    }
    FIL local{};
    const FRESULT opened = f_open(&local, path, FA_READ);
    if (opened != FR_OK) { return from_fr(opened); }
    const status result = inspect_image(local);
    const FRESULT closed = f_close(&local);
    // No session open or pin survives this request, even if its reply cannot
    // be delivered. The native loader still validates the object it opens.
    return closed == FR_OK ? result : from_fr(closed);
}

status cleanup_object(u32 index) {
    file_object& object = file_objects[index - 1];
    if (!object.used || object.references != 0) { return status::invalid; }
    if (!object.directory && !object.null_device && !object.closed) {
        const FRESULT result = f_close(&object.file);
        if (result != FR_OK) { return from_fr(result); }
        object.closed = true;
    }
    if (object.unlinked) {
        if (!anonymous_path(object.backing)) { return status::io; }
        const FRESULT result = f_unlink(object.backing);
        if (result != FR_OK && result != FR_NO_FILE && result != FR_NO_PATH) { return from_fr(result); }
        (void)forget_identity(key_for_object(object));
    }
    const u32 parent = object.parent;
    object = file_object{};
    return release_object(parent);
}

status release_object(u32 object) {
    if (object == 0) { return status::ok; }
    file_object& item = file_objects[object - 1];
    if (--item.references != 0) { return status::ok; }
    return cleanup_object(object);
}

status cleanup_description(open_description& description) {
    if (!description.used || description.references != 0) { return status::invalid; }
    const u32 object = description.object;
    description = open_description{};
    return release_object(object);
}

status release_open(open_record& item) {
    open_description* description = description_for(&item);
    status result = status::ok;
    if (description != nullptr && --description->references == 0) {
        result = cleanup_description(*description);
    }
    item = open_record{};
    return result;
}

void retry_description_cleanup() {
    for (u32 i = 0; i < max_file_objects; ++i) {
        if (file_objects[i].used && file_objects[i].references == 0) { (void)cleanup_object(i + 1); }
    }
}

struct path_reference {
    u32 parent = 0;
    status error = status::ok;
    char leaf[max_name]{};
    char path[max_name]{};
    ~path_reference() { (void)release_object(parent); }
};

status append_path(const char* parent, const char* leaf, char* path) {
    const u32 base = text_length(parent, max_name);
    const u32 length = text_length(leaf, max_name);
    if (base + (base != 0 && length != 0) + length >= max_name) { return status::name_too_long; }
    u32 used = 0;
    for (; used < base; ++used) { path[used] = parent[used]; }
    if (base != 0 && length != 0) { path[used++] = '/'; }
    for (u32 i = 0; i < length; ++i) { path[used++] = leaf[i]; }
    path[used] = '\0';
    return status::ok;
}

// f_stat may echo the requested LFN spelling. Enumerating the parent once
// when retaining a directory gives getcwd the stored name, including SFN use.
status directory_name(u32 parent, file_identity_key key, char* name) {
    char path[max_name]{};
    status code = object_path(parent, path);
    if (code != status::ok) { return code; }
    DIR directory{};
    FRESULT result = f_opendir(&directory, path);
    if (result != FR_OK) { return from_fr(result); }
    FILINFO info{};
    bool found = false;
    while ((result = f_readdir(&directory, &info)) == FR_OK && info.fname[0] != '\0') {
        if (same_identity_key(identity_key(info), key)) {
            copy_text(name, info.fname);
            found = true;
            break;
        }
    }
    const FRESULT closed = f_closedir(&directory);
    if (result != FR_OK) { return from_fr(result); }
    if (closed != FR_OK) { return from_fr(closed); }
    return found ? status::ok : status::not_found;
}

status acquire_directory(u32 parent, const char* path, u32& index) {
    FILINFO info{};
    const FRESULT result = f_stat(path, &info);
    if (result != FR_OK) { return from_fr(result); }
    if ((info.fattrib & AM_DIR) == 0) { return status::not_directory; }
    index = find_object(identity_key(info));
    if (index != 0) { retain_object(index); return status::ok; }
    for (u32 i = 0; i < max_file_objects; ++i) {
        if (file_objects[i].used) { continue; }
        u16 inode = 0;
        if (!identity_for_info(info, inode)) { return status::full; }
        file_object& object = file_objects[i];
        const status named = directory_name(parent, identity_key(info), object.name);
        if (named != status::ok) { return named; }
        object.used = true;
        object.directory = true;
        object.references = 1;
        object.parent = parent;
        object.inode = inode;
        object.directory_sector = info.xos_dir_sector;
        object.directory_offset = info.xos_dir_offset;
        object.metadata_attrib = info.fattrib;
        object.mtime_sec = fat_to_unix(info.fdate, info.ftime);
        retain_object(parent);
        index = i + 1;
        return status::ok;
    }
    return resource_full(resources::exhaustion::objects);
}

bool equals_path(const char* path, const char* name);

status resolve_service_path(client_session& session, const char* source, u32 length,
                            path_reference& output, bool allow_root = false,
                            bool allow_trailing_slash = false) {
    if (length == 0) { return status::not_found; }
    if (length >= max_name) { return status::name_too_long; }
    if (!xos::text::valid(source, length)) { return status::invalid; }
    for (u32 i = 0; i < length; ++i) {
        const u8 c = static_cast<u8>(source[i]);
        if (c < 0x20 || c == 0x7f || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|') { return status::invalid; }
    }
    if (length > 1 && source[length - 1] == '/' && !allow_trailing_slash) { return status::invalid; }
    output.parent = source[0] == '/' ? 0 : session.cwd;
    retain_object(output.parent);
    u32 position = 0;
    while (position < length) {
        while (position < length && source[position] == '/') { ++position; }
        const u32 begin = position;
        while (position < length && source[position] != '/') { ++position; }
        const u32 size = position - begin;
        if (size == 0 || (size == 1 && source[begin] == '.')) { continue; }
        if (size == 2 && source[begin] == '.' && source[begin + 1] == '.') {
            const u32 parent = output.parent == 0 ? 0 : file_objects[output.parent - 1].parent;
            retain_object(parent);
            (void)release_object(output.parent);
            output.parent = parent;
            continue;
        }
        if (source[position - 1] == '.' || source[position - 1] == ' ' ||
            reserved_component(source + begin, size)) { return status::invalid; }
        if (output.parent != 0 && file_objects[output.parent - 1].unlinked) { return status::not_found; }
        char parent_path[max_name]{};
        status code = object_path(output.parent, parent_path);
        if (code != status::ok) { return code; }
        for (u32 i = 0; i < size; ++i) { output.leaf[i] = source[begin + i]; }
        output.leaf[size] = '\0';
        code = append_path(parent_path, output.leaf, output.path);
        if (code != status::ok) { return code; }
        u32 next = position;
        while (next < length && source[next] == '/') { ++next; }
        // Recognize dev only after walking preceding components, so missing
        // intermediate directories still fail even when followed by "..".
        if (output.parent == 0 && size == 3 && source[begin] == 'd' &&
            source[begin + 1] == 'e' && source[begin + 2] == 'v') {
            bool null_device = false;
            while (next < length) {
                const u32 part = next;
                while (next < length && source[next] != '/') { ++next; }
                const u32 count = next - part;
                if (count == 1 && source[part] == '.') {
                    // A dot still requires the preceding object to be a directory.
                    if (null_device) { return status::not_directory; }
                } else if (!null_device && count == 4 && source[part] == 'n' &&
                           source[part + 1] == 'u' && source[part + 2] == 'l' &&
                           source[part + 3] == 'l') {
                    null_device = true;
                } else {
                    return null_device ? status::not_directory : status::not_found;
                }
                while (next < length && source[next] == '/') { ++next; }
            }
            if (null_device && source[length - 1] == '/') { return status::not_directory; }
            copy_text(output.path, null_device ? "dev/null" : "dev");
            copy_text(output.leaf, null_device ? "null" : "dev");
            return status::ok;
        }
        if (next == length && source[length - 1] != '/') { return status::ok; }
        u32 directory = 0;
        code = acquire_directory(output.parent, output.path, directory);
        if (code != status::ok) { return code; }
        (void)release_object(output.parent);
        output.parent = directory;
        output.leaf[0] = '\0';
    }
    if (output.parent == 0 && !allow_root) { return status::invalid; }
    return object_path(output.parent, output.path);
}

bool request_path(const request& in, client_session& session, path_reference& output,
                  bool allow_root = false, bool allow_trailing_slash = false) {
    output.error = resolve_service_path(session, in.name, in.name_length, output,
                                        allow_root, allow_trailing_slash);
    return output.error == status::ok;
}

bool directory_mutation_path(const request& in, client_session& session, path_reference& output,
                             bool allow_root = false) {
    u32 length = in.name_length;
    if (length < max_name) {
        while (length > 1 && in.name[length - 1] == '/') { --length; }
    }
    output.error = resolve_service_path(session, in.name, length, output, allow_root);
    return output.error == status::ok;
}

status directory_from_path(path_reference& path, u32& object) {
    if (path.leaf[0] == '\0') {
        object = path.parent;
        retain_object(object);
        return status::ok;
    }
    return acquire_directory(path.parent, path.path, object);
}

bool equals_path(const char* path, const char* name) {
    if (path == nullptr) { return false; }
    if (path[0] == '/') { ++path; }
    for (u32 index = 0; ; ++index) {
        if (path[index] != name[index]) { return false; }
        if (name[index] == '\0') { return true; }
    }
}

bool is_dev_directory(const char* path) { return equals_path(path, "dev"); }
bool is_null_device(const char* path) { return equals_path(path, "dev/null"); }

// Package payloads and their recovery state are a service-enforced namespace.
// Include ancestors so an ordinary rename cannot move a protected tree under
// an unprotected spelling (or replace a missing protected ancestor). Paths
// reaching here have already been resolved against retained directory objects;
// fold ASCII because FatFs resolves these fixed roots case-insensitively.
bool path_related_to_root(const char* path, const char* root) {
    if (path[0] == '/') { ++path; }
    if (root[0] == '/') { ++root; }
    u32 index = 0;
    while (path[index] != '\0' && root[index] != '\0' &&
           upper(path[index]) == upper(root[index])) { ++index; }
    if (path[index] != '\0' && root[index] != '\0') { return false; }
    return (path[index] == '\0' && (root[index] == '\0' || root[index] == '/')) ||
           (root[index] == '\0' && path[index] == '/');
}

bool protected_namespace_path(const char* path) {
    // usr/lib also covers the narrower usr/lib/xos package runtime root.
    const char* const roots[] = {"usr/bin", "usr/lib", "usr/share", "var/lib/xypm"};
    for (const char* root : roots) {
        if (path_related_to_root(path, root)) { return true; }
    }
    return false;
}

bool protected_mutation_allowed(const client_session& session, const process_guard_info& gate) {
    return session.pid != 0 && gate.owner_pid != 0 && gate.worker_pid == session.pid &&
           maintenance_writer == session.pid;
}

status authorize_path_mutation(const client_session& session, const process_guard_info& gate,
                               const char* path) {
    return !protected_namespace_path(path) || protected_mutation_allowed(session, gate)
        ? status::ok : status::access_denied;
}

status authorize_object_mutation(const client_session& session, const process_guard_info& gate,
                                 const open_description& description) {
    char path[max_name]{};
    const status named = object_path(description.object, path);
    if (named != status::ok) { return named; }
    return authorize_path_mutation(session, gate, path);
}

status open_null_object(u32& index) {
    for (u32 i = 0; i < max_file_objects; ++i) {
        if (file_objects[i].used && file_objects[i].null_device) {
            index = i + 1;
            retain_object(index);
            return status::ok;
        }
    }
    u32 slot = 0;
    while (slot < max_file_objects && file_objects[slot].used) { ++slot; }
    if (slot == max_file_objects) { return resource_full(resources::exhaustion::objects); }
    file_object& object = file_objects[slot];
    object = file_object{};
    object.used = true;
    object.null_device = true;
    object.inode = null_device_inode;
    object.references = 1;
    index = slot + 1;
    return status::ok;
}

bool open_conflicts_with_pin(u32 object, u32 flags) {
    if ((flags & (open_pin | write_only)) == 0) { return false; }
    for (const auto& description : descriptions) {
        if (!description.used || description.object != object) { continue; }
        if (((flags & open_pin) != 0 && (description.flags & write_only) != 0) ||
            ((flags & write_only) != 0 && (description.flags & open_pin) != 0)) {
            return true;
        }
    }
    return false;
}

status open_file_object(path_reference& path, u32 flags, u32& index) {
    const u32 access = flags & open_access_mask;
    const u32 options = flags & open_option_mask;
    FILINFO info{};
    const FRESULT found = f_stat(path.path, &info);
    if (found != FR_OK && found != FR_NO_FILE) { return from_fr(found); }
    if (found == FR_OK && (info.fattrib & AM_DIR) != 0) { return status::is_directory; }
    if (found == FR_OK && (options & open_exclusive) != 0) { return status::exists; }
    if (found == FR_NO_FILE && (options & open_create) == 0) { return status::not_found; }
    index = found == FR_OK ? find_object(identity_key(info)) : 0;
    if (index != 0) {
        if (open_conflicts_with_pin(index, flags)) { return status::busy; }
        file_object& object = file_objects[index - 1];
        if ((access & write_only) != 0 &&
            ((object.file.flag & FA_WRITE) == 0 || (info.fattrib & AM_RDO) != 0)) {
            return status::access_denied;
        }
        retain_object(index);
    } else {
        u32 slot = 0;
        while (slot < max_file_objects && file_objects[slot].used) { ++slot; }
        u16 known_inode = 0;
        if (slot == max_file_objects) { return resource_full(resources::exhaustion::objects); }
        if (found == FR_OK) {
            if (!identity_for_info(info, known_inode)) { return status::full; }
        } else if (!can_allocate_identity()) {
            return resource_full(resources::exhaustion::identities);
        }
        file_object& object = file_objects[slot];
        object = file_object{};
        BYTE mode = FA_READ | FA_WRITE;
        if (found == FR_OK && (info.fattrib & AM_RDO) != 0) {
            if ((access & write_only) != 0) { return status::access_denied; }
            mode = FA_READ;
        }
        if ((options & open_exclusive) != 0) { mode |= FA_CREATE_NEW; }
        else if ((options & open_create) != 0) { mode |= FA_OPEN_ALWAYS; }
        FRESULT opened = f_open(&object.file, path.path, mode);
        if ((opened == FR_WRITE_PROTECTED || opened == FR_DENIED) && access == read_only && options == 0) {
            opened = f_open(&object.file, path.path, FA_READ);
        }
        if (opened != FR_OK) { return from_fr(opened); }
        object.used = true;
        object.references = 1;
        object.parent = path.parent;
        FILINFO opened_info{};
        if (f_stat(path.path, &opened_info) == FR_OK) {
            object.metadata_attrib = opened_info.fattrib;
            object.mtime_sec = fat_to_unix(opened_info.fdate, opened_info.ftime);
        }
        copy_text(object.name, path.leaf);
        retain_object(object.parent);
        index = slot + 1;
        const file_identity_key key = identity_key(object.file);
        object.directory_sector = key.sector;
        object.directory_offset = key.offset;
        if (!identity_for_file(object.file, object.inode)) {
            (void)release_object(index);
            return status::full;
        }
    }
    if ((options & open_truncate) != 0) {
        FIL& file = file_objects[index - 1].file;
        FRESULT result = f_lseek(&file, 0);
        if (result == FR_OK) { result = f_truncate(&file); }
        if (result == FR_OK) { result = f_sync(&file); }
        if (result != FR_OK) {
            (void)release_object(index);
            return from_fr(result);
        }
    }
    return status::ok;
}

status anonymous_name(char* path) {
    for (u32 attempt = 0; attempt < anonymous_serial_limit; ++attempt) {
        copy_text(path, "XOS00000.TMP");
        u32 serial = next_anonymous_serial;
        next_anonymous_serial = (next_anonymous_serial + 1) % anonymous_serial_limit;
        for (u32 digit = 0; digit < 5; ++digit) {
            path[7 - digit] = static_cast<char>('0' + serial % 10);
            serial /= 10;
        }
        FILINFO info{};
        const FRESULT result = f_stat(path, &info);
        if (result == FR_NO_FILE) { return status::ok; }
        if (result != FR_OK) { return from_fr(result); }
    }
    return resource_full(resources::exhaustion::anonymous_names);
}

status directory_empty(const char* path) {
    DIR directory{};
    FRESULT result = f_opendir(&directory, path);
    if (result != FR_OK) { return from_fr(result); }
    FILINFO info{};
    result = f_readdir(&directory, &info);
    const FRESULT closed = f_closedir(&directory);
    if (result != FR_OK) { return from_fr(result); }
    if (closed != FR_OK) { return from_fr(closed); }
    return info.fname[0] == '\0' ? status::ok : status::not_empty;
}

status move_disk_object(const char* from, const char* to, const FILINFO& before) {
    const file_identity_key old_key = identity_key(before);
    u16 inode = 0;
    if (!identity_for_info(before, inode)) { return status::full; }
    const u32 index = find_object(old_key);
    const FRESULT result = index != 0 && !file_objects[index - 1].directory &&
        !file_objects[index - 1].closed
        ? f_rename_open(&file_objects[index - 1].file, from, to) : f_rename(from, to);
    if (result != FR_OK) {
        if (result == FR_DISK_ERR || result == FR_INT_ERR) { recovery_failed = true; }
        return from_fr(result);
    }
    FILINFO after{};
    if (f_stat(to, &after) != FR_OK || !move_identity(old_key, identity_key(after), inode)) {
        recovery_failed = true;
        return status::io;
    }
    if (index != 0) {
        file_objects[index - 1].directory_sector = after.xos_dir_sector;
        file_objects[index - 1].directory_offset = after.xos_dir_offset;
    }
    return status::ok;
}

void relocate_object(u32 index, u32 parent, const char* leaf) {
    if (index == 0) { return; }
    file_object& object = file_objects[index - 1];
    retain_object(parent);
    const u32 previous = object.parent;
    object.parent = parent;
    copy_text(object.name, leaf);
    (void)release_object(previous);
}

status detach_object(u32 index, const char* path, const FILINFO& info, const char* reserved = nullptr) {
    file_object& object = file_objects[index - 1];
    char hidden[13]{};
    status code = status::ok;
    if (reserved) copy_text(hidden, reserved);
    else code = anonymous_name(hidden);
    if (code != status::ok) { return code; }
    code = move_disk_object(path, hidden, info);
    if (code != status::ok) { return code; }
    object.unlinked = true;
    copy_text(object.backing, hidden);
    return status::ok;
}

bool refresh_staging_path() {
    if (!staging_active) { return true; }
    char parent[max_name]{};
    return object_path(staging_parent, parent, true) == status::ok &&
           append_path(parent, staging_leaf, staging_path) == status::ok;
}

bool cleanup_pending() {
    for (const auto& object : file_objects) {
        if (object.used && object.references == 0) { return true; }
    }
    return false;
}

void close_session(client_session& session) {
#if XOS_APPLICATION_VOLUME_BLOCKS
    user::application_files::native_disconnect(session.pid);
#endif
    (void)release_object(session.cwd);
    session.cwd = 0;
    for (auto& item : session.opens) {
        if (item.occupied()) { release_open(item); }
    }
    if (staging_active && staging_owner == session.pid) {
        if (staging_open) { if (f_close(&staging_file) != FR_OK) { recovery_failed = true; } staging_open = false; }
        const FRESULT removed = f_unlink(temp_name);
        if (removed != FR_OK && removed != FR_NO_FILE && removed != FR_NO_PATH) { recovery_failed = true; }
        staging_active = false;
        staging_owner = 0;
        staging_written = 0;
        staging_total = 0;
        staging_path[0] = '\0';
        (void)release_object(staging_parent);
        staging_parent = 0;
    }
}

bool remove_if_present(const char* path) {
    FILINFO info{};
    const FRESULT result = f_stat(path, &info);
    if (result == FR_NO_FILE || result == FR_NO_PATH) { return true; }
    return result == FR_OK && f_unlink(path) == FR_OK;
}

bool write_journal(const char* path) {
    // Publish a complete journal by rename; a short write must not leave a
    // truncated marker that makes the next boot fail closed forever.
    (void)remove_if_present(journal_temp_name);
    FIL file{};
    if (f_open(&file, journal_temp_name, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) { return false; }
    const UINT length = static_cast<UINT>(text_length(path, max_name) + 1);
    UINT written = 0;
    FRESULT result = f_write(&file, path, length, &written);
    if (result == FR_OK) { result = f_sync(&file); }
    const FRESULT closed = f_close(&file);
    if (result != FR_OK || closed != FR_OK || written != length) {
        (void)remove_if_present(journal_temp_name);
        return false;
    }
    if (f_rename(journal_temp_name, journal_name) != FR_OK) {
        (void)remove_if_present(journal_temp_name);
        return false;
    }
    if (disk_ioctl(0, CTRL_SYNC, nullptr) != RES_OK) {
        (void)remove_if_present(journal_name);
        return false;
    }
    return true;
}

bool read_journal(char* path) {
    FIL file{};
    if (f_open(&file, journal_name, FA_READ) != FR_OK) { return false; }
    UINT read = 0;
    const FRESULT result = f_read(&file, path, max_name, &read);
    const FRESULT closed = f_close(&file);
    if (result != FR_OK || closed != FR_OK || read < 2 || read > max_name || path[read - 1] != '\0') { return false; }
    return normalize_path(path, read - 1, path, false);
}

bool missing(FRESULT result) { return result == FR_NO_FILE || result == FR_NO_PATH; }

// Keep the journal through cleanup and its flush. On an ambiguous final delete/
// flush error, try to restore the marker; never reopen the service after failure.
bool finish_recovery(const char* path, bool remove_staging = true) {
    if (disk_ioctl(0, CTRL_SYNC, nullptr) != RES_OK ||
        (remove_staging && !remove_if_present(temp_name)) || !remove_if_present(journal_temp_name) ||
        !remove_if_present(backup_name) ||
        disk_ioctl(0, CTRL_SYNC, nullptr) != RES_OK) { return false; }
    if (f_unlink(journal_name) != FR_OK) { return false; }
    if (disk_ioctl(0, CTRL_SYNC, nullptr) != RES_OK) {
        (void)write_journal(path); // deleted marker: best effort; caller stays failed closed
        return false;
    }
    return true;
}

void recover() {
    FILINFO journal_info{};
    const FRESULT journal_result = f_stat(journal_name, &journal_info);
    if (missing(journal_result)) {
        if (!remove_if_present(temp_name) || !remove_if_present(journal_temp_name) ||
            disk_ioctl(0, CTRL_SYNC, nullptr) != RES_OK) {
            recovery_failed = true;
        }
        return;
    }
    if (journal_result != FR_OK || (journal_info.fattrib & AM_DIR) != 0 ||
        journal_info.fsize < 2 || journal_info.fsize > max_name) {
        recovery_failed = true; return;
    }
    char path[max_name]{};
    if (!read_journal(path)) { recovery_failed = true; return; }
    FILINFO target_info{}, backup_info{}, temp_info{};
    const FRESULT target_result = f_stat(path, &target_info);
    const FRESULT backup_result = f_stat(backup_name, &backup_info);
    const FRESULT temp_result = f_stat(temp_name, &temp_info);
    // Complete all existence/type checks before removing any recovery material.
    if ((target_result != FR_OK && !missing(target_result)) ||
        (backup_result != FR_OK && !missing(backup_result)) ||
        (temp_result != FR_OK && !missing(temp_result)) ||
        (target_result == FR_OK && backup_result == FR_OK &&
         ((target_info.fattrib ^ backup_info.fattrib) & AM_DIR) != 0) ||
        (temp_result == FR_OK && (temp_info.fattrib & AM_DIR) != 0)) {
        recovery_failed = true; return;
    }
    if (backup_result == FR_OK && missing(target_result) && f_rename(backup_name, path) != FR_OK) {
        recovery_failed = true; return;
    }
    if (!finish_recovery(path)) { recovery_failed = true; }
}

void recover_orphans() {
    DIR directory{};
    if (f_opendir(&directory, "") != FR_OK) { recovery_failed = true; return; }
    FILINFO info{};
    FRESULT result = FR_OK;
    while ((result = f_readdir(&directory, &info)) == FR_OK && info.fname[0] != '\0') {
        if (anonymous_path(info.fname) && f_unlink(info.fname) != FR_OK) {
            recovery_failed = true;
            break;
        }
    }
    const FRESULT closed = f_closedir(&directory);
    if (result != FR_OK || closed != FR_OK || disk_ioctl(0, CTRL_SYNC, nullptr) != RES_OK) {
        recovery_failed = true;
    }
}

void reply(response& out, const request& in, status code) {
    if (code == status::no_space) { count_resource_event(resource_no_space_responses); }
    out = response{};
    out.magic = response_magic;
    out.version = abi_version;
    out.status_code = static_cast<i32>(code);
    out.request_id = in.request_id;
}

bool supported_name(const char* name, u32& length) {
    length = text_length(name, max_name);
    if (length == 0 || length >= max_name) { return false; }
    if (!xos::text::valid(name, length)) { return false; }
    for (u32 i = 0; i < length; ++i) {
        const u8 c = static_cast<u8>(name[i]);
        if (c < 0x20 || c == 0x7f) { return false; }
    }
    return true;
}

open_record* find_open(client_session& session, u32 handle);

void list_directory(const request& in, response& out, client_session& session) {
    const bool identities = (in.flags & list_identity) != 0;
    if ((in.flags & ~(list_directories | list_identity)) != 0 || in.reserved != 0 ||
        in.offset > 0xffffffffu || (identities && in.handle == 0)) {
        reply(out, in, status::invalid); return;
    }
    path_reference resolved;
    open_description* directory = nullptr;
    if (in.handle != 0) {
        open_description* description = description_for(find_open(session, in.handle));
        if (description == nullptr) { reply(out, in, status::bad_handle); return; }
        if (!object_for(*description).directory) { reply(out, in, status::not_directory); return; }
        if (in.name_length != 0) { reply(out, in, status::invalid); return; }
        directory = description;
        resolved.error = object_path(description->object, resolved.path);
        if (resolved.error != status::ok) { reply(out, in, resolved.error); return; }
    } else if (!request_path(in, session, resolved, true, true)) {
        reply(out, in, resolved.error); return;
    }
    const char* path = resolved.path;
    DIR dir{};
    const FRESULT opened = f_opendir(&dir, path);
    if (opened != FR_OK) { reply(out, in, from_fr(opened)); return; }
    reply(out, in, status::ok);
    out.flags = identities ? static_cast<u32>(list_identity) : 0u;
    const u32 wanted = in.length == 0 ? 64 : in.length;
    u64 raw_index = identities ? 2 : 0;
    u32 used = 0;
    u32 emitted = 0;
    bool stopped = false;
    // The versioned format alone contains dot entries. Their identities come
    // from the same retained objects used by cwd/fstat, including after rename
    // and unlink; no path lookup can accidentally bind a recreated directory.
    auto emit = [&](const char* name, u32 name_length, bool is_directory,
                    u32 size, u16 inode, u64 current) {
        const u32 header = identities ? list_identity_record_header_size : list_record_header_size;
        if (emitted >= wanted || header + name_length > sizeof(out.data) - used) {
            out.value = current;
            stopped = true;
            return false;
        }
        out.data[used++] = static_cast<u8>(name_length);
        out.data[used++] = static_cast<u8>(name_length >> 8);
        out.data[used++] = is_directory ? entry_is_directory : 0;
        for (u32 shift = 0; shift < 32; shift += 8) { out.data[used++] = static_cast<u8>(size >> shift); }
        if (identities) {
            out.data[used++] = static_cast<u8>(inode);
            out.data[used++] = static_cast<u8>(inode >> 8);
            const u32 next = static_cast<u32>(current + 1);
            for (u32 shift = 0; shift < 32; shift += 8) { out.data[used++] = static_cast<u8>(next >> shift); }
        }
        for (u32 i = 0; i < name_length; ++i) { out.data[used++] = static_cast<u8>(name[i]); }
        ++emitted;
        return true;
    };
    if (identities) {
        const file_object& object = object_for(*directory);
        const file_object& parent = object.parent == 0 ? root_object : file_objects[object.parent - 1];
        if (in.offset == 0) { (void)emit(".", 1, true, 0, object.inode, 0); }
        if (!stopped && in.offset <= 1) { (void)emit("..", 2, true, 0, parent.inode, 1); }
    }
    FILINFO info{};
    while (!stopped) {
        const FRESULT result = f_readdir(&dir, &info);
        if (result != FR_OK) { out.status_code = static_cast<i32>(from_fr(result)); break; }
        if (info.fname[0] == '\0') { break; }
        if (raw_index >= 0xffffffffu) { out.status_code = static_cast<i32>(status::full); break; }
        const u64 current = raw_index++;
        if (current < in.offset) { continue; }
        u32 name_length = 0;
        if (!supported_name(info.fname, name_length)) { continue; }
        if (path[0] == '\0' && reserved_component(info.fname, name_length)) { continue; }
        const u32 header = identities ? list_identity_record_header_size : list_record_header_size;
        if (emitted >= wanted || header + name_length > sizeof(out.data) - used) {
            out.value = current;
            stopped = true;
            break;
        }
        u16 inode = 0;
        if (identities && !identity_for_info(info, inode)) {
            out.status_code = static_cast<i32>(status::full); break;
        }
        (void)emit(info.fname, name_length, (info.fattrib & AM_DIR) != 0,
                   static_cast<u32>(info.fsize), inode, current);
    }
    out.length = used;
    const FRESULT closed = f_closedir(&dir);
    if (out.status_code == 0 && closed != FR_OK) { out.status_code = static_cast<i32>(from_fr(closed)); }
    if (out.status_code != 0) { reply(out, in, static_cast<status>(out.status_code)); }
}

bool next_handle(u32 session_index, u32& value) {
    if (generations[session_index] == 0xffffffffu) {
        (void)resource_full(resources::exhaustion::handle_generation);
        return false;
    }
    value = ++generations[session_index];
    return value != 0;
}

struct open_slots {
    u32 session_slot;
    u32 description_slot;
    u32 handle;

    open_description& publish(client_session& session, u32 object, u32 flags) const {
        auto& description = descriptions[description_slot];
        description = open_description{true, 1, object, flags, 0};
        session.opens[session_slot] = open_record{handle, description_slot + 1};
        return description;
    }
};

u32 free_handle_slot(const client_session& session) {
    for (u32 i = 0; i < max_open; ++i) {
        if (!session.opens[i].occupied()) { return i; }
    }
    return max_open;
}

status select_open_slots(const client_session& session, u32 session_index, open_slots& slots) {
    const u32 session_slot = free_handle_slot(session);
    if (session_slot == max_open) { return resource_full(resources::exhaustion::handles); }
    u32 description_slot = 0;
    while (description_slot < max_open_descriptions && descriptions[description_slot].used) {
        ++description_slot;
    }
    if (description_slot == max_open_descriptions) {
        return resource_full(resources::exhaustion::descriptions);
    }
    u32 handle = 0;
    if (!next_handle(session_index, handle)) { return status::full; }
    slots = {session_slot, description_slot, handle};
    return status::ok;
}

open_record* find_open(client_session& session, u32 handle) {
    if (handle == 0) { return nullptr; }
    for (auto& item : session.opens) {
        if (item.handle == handle) { return &item; }
    }
    return nullptr;
}

status clone_session(client_session& source, u64 child_pid) {
    // A caller-supplied PID is not transfer authority. The kernel authenticates
    // the source and its still-unstarted fork child at both transaction ends.
    const u64 source_pid = source.pid;
    if (child_pid == 0 || child_pid == source_pid ||
        sdk::syscall(sys_process_fork_files, child_pid, source_pid, 0) != 0) {
        return status::bad_handle;
    }
    client_session* target = nullptr;
    file_session_info child_info{};
    u32 target_index = max_sessions;
    for (u32 index = 0; index < max_sessions; ++index) {
        file_session_info info{};
        if (sdk::syscall(sys_file_session, index, reinterpret_cast<u64>(&info)) != 0) {
            return status::io;
        }
        if (info.pid == child_pid) {
            target = &sessions[index]; target_index = index; child_info = info; break;
        }
    }
    if (target == nullptr) { return status::would_block; }
    // A reused slot may still cache an old session. Let the ordinary session
    // sweep reclaim it (including any old staging owner); never close another
    // session as a side effect of a clone request.
    if (target->pid != 0 && target->pid != child_pid) { return status::would_block; }
    for (const auto& item : target->opens) {
        if (item.occupied()) { return status::busy; }
    }
    u32 additions[max_open_descriptions]{};
    for (auto& item : source.opens) {
        if (!item.occupied()) { continue; }
        open_description* description = description_for(&item);
        if (description == nullptr || description->references == 0) {
            return status::io;
        }
        ++additions[item.description - 1];
    }
    for (u32 index = 0; index < max_open_descriptions; ++index) {
        if (additions[index] > 0xffffffffu - descriptions[index].references) {
            return resource_full(resources::exhaustion::description_references);
        }
    }
    retain_object(source.cwd);
    (void)release_object(target->cwd);
    target->cwd = source.cwd;
    target->cwd_initialized = source.cwd_initialized;
    target->pid = child_pid;
    target->parent_pid = child_info.parent_pid;
    target->request_handle = child_info.request_handle;
    target->response_handle = child_info.response_handle;
    for (u32 index = 0; index < max_open; ++index) {
        if (!source.opens[index].occupied()) { continue; }
        target->opens[index] = source.opens[index];
        ++descriptions[source.opens[index].description - 1].references;
    }
    const u32 source_index = static_cast<u32>(&source - sessions);
    if (generations[target_index] < generations[source_index]) {
        generations[target_index] = generations[source_index];
    }
    // The service is single threaded: no other request or session sweep can
    // change either opens[] while we are preempted. A source kill or target
    // abort can still invalidate the kernel identity, so ACK revalidates it.
    // On failure, release only references installed in the empty target here.
    if (sdk::syscall(sys_process_fork_files, child_pid, source_pid, 1) != 0) {
        for (auto& item : target->opens) {
            if (item.occupied()) { release_open(item); }
        }
        (void)release_object(target->cwd);
        target->cwd = 0;
        return status::bad_handle;
    }
    // Staging transactions retain their original owner and are not inherited.
    return status::ok;
}

void abort_staging() {
    if (staging_open) { if (f_close(&staging_file) != FR_OK) { recovery_failed = true; } staging_open = false; }
    if (!remove_if_present(temp_name)) { recovery_failed = true; }
    staging_active = false;
    staging_owner = 0;
    staging_written = 0;
    staging_total = 0;
    staging_path[0] = '\0';
    (void)release_object(staging_parent);
    staging_parent = 0;
}

u64 available_bytes() {
    DWORD free_clusters = 0;
    FATFS* mounted_fs = nullptr;
    if (f_getfree("", &free_clusters, &mounted_fs) != FR_OK || mounted_fs == nullptr) { return 0; }
    return static_cast<u64>(free_clusters) * mounted_fs->csize * 512u;
}

u64 required_staging_bytes(u32 bytes) {
    const u64 cluster_bytes = static_cast<u64>(fs.csize) * 512u;
    const u64 content_clusters = bytes == 0 ? 0 : (static_cast<u64>(bytes) + cluster_bytes - 1) / cluster_bytes;
    return (content_clusters + disk_slack_clusters) * cluster_bytes;
}

status replace_namespace(const char* source, const char* target, const FILINFO& source_info,
                         const FILINFO* target_info, bool journal_new = false) {
    if (target_info == nullptr) {
        if (!journal_new) { return move_disk_object(source, target, source_info); }
        if (!write_journal(target)) { recovery_failed = true; return status::io; }
        const status code = move_disk_object(source, target, source_info);
        if (code != status::ok) { recovery_failed = true; return code; }
        if (!finish_recovery(target, false)) { recovery_failed = true; return status::io; }
        return status::ok;
    }
    const u32 replaced = find_object(identity_key(*target_info));
    char reserved_hidden[13]{};
    if (replaced != 0) {
        const status reserved = anonymous_name(reserved_hidden);
        if (reserved != status::ok) return reserved;
    }
    FILINFO backup_info{};
    if (!missing(f_stat(backup_name, &backup_info))) { return status::busy; }
    if (!write_journal(target)) {
        if (journal_new) { recovery_failed = true; }
        return status::io;
    }
    status code = move_disk_object(target, backup_name, *target_info);
    if (code != status::ok) { recovery_failed = true; return code; }
    if (f_stat(backup_name, &backup_info) != FR_OK) { recovery_failed = true; return status::io; }
    code = move_disk_object(source, target, source_info);
    if (code != status::ok) {
        if (move_disk_object(backup_name, target, backup_info) == status::ok) {
            if (f_unlink(journal_name) != FR_OK) { recovery_failed = true; }
        } else { recovery_failed = true; }
        return code;
    }
    if (replaced != 0) {
        code = detach_object(replaced, backup_name, backup_info, reserved_hidden);
        if (code != status::ok) { recovery_failed = true; return code; }
    } else {
        const FRESULT removed = f_unlink(backup_name);
        if (removed != FR_OK) { recovery_failed = true; return from_fr(removed); }
        (void)forget_identity(identity_key(backup_info));
    }
    // An unrelated replace transaction can still own XOSTMP.TMP. A rename
    // commits only its journal and backup; never abort that other transaction.
    if (!finish_recovery(target, false)) { recovery_failed = true; return status::io; }
    return status::ok;
}

void resource_snapshot_reply(const request& in, response& out, const client_session& session) {
    if (!session.pid || !resource_bootstrap_channel.send || !resource_bootstrap_channel.receive ||
        session.request_handle != resource_bootstrap_channel.receive ||
        session.response_handle != resource_bootstrap_channel.send) {
        reply(out, in, status::access_denied);
        return;
    }
    if (in.handle || in.flags || in.reserved || in.offset || in.length || in.name_length) {
        reply(out, in, status::invalid);
        return;
    }
    for (const char byte : in.name) {
        if (byte == 0) continue;
        reply(out, in, status::invalid);
        return;
    }
    for (const u8 byte : in.data) {
        if (byte == 0) continue;
        reply(out, in, status::invalid);
        return;
    }
    const i64 clock = sdk::syscall(sys_clock_monotonic);
    if (clock < 0) {
        reply(out, in, status::io);
        return;
    }
    resources::usage unused_peak{};
    const auto resources = observe_file_resources(unused_peak);
    resource_snapshot snapshot{
        resource_snapshot_version, sizeof(resource_snapshot), static_cast<u64>(clock),
        {resources.used.sessions, resources.session_limit},
        {resources.used.handles, resources.session_limit * resources.handles_per_session},
        {resources.used.descriptions, resources.description_limit},
        {resources.used.objects, resources.object_limit},
        resources.closing_descriptions, resources.pinned_objects, 0, 0, 0, 0,
    };
    if (mounted) snapshot.flags |= resource_volume_mounted;
    if (recovery_failed) snapshot.flags |= resource_recovery_failed;
    if (resources.volume.free_known) {
        snapshot.flags |= resource_volume_valid;
        snapshot.volume_total_bytes = resources.volume.total_bytes;
        snapshot.volume_free_bytes = resources.volume.free_bytes;
    }
    reply(out, in, status::ok);
    out.length = sizeof(snapshot);
    __builtin_memcpy(out.data, &snapshot, sizeof(snapshot));
}

void storage_snapshot_reply(const request& in, response& out, const client_session& session) {
    if (!session.pid || !resource_bootstrap_channel.send || !resource_bootstrap_channel.receive ||
        session.request_handle != resource_bootstrap_channel.receive ||
        session.response_handle != resource_bootstrap_channel.send) {
        reply(out, in, status::access_denied);
        return;
    }
    if (in.handle || in.flags || in.reserved || in.offset || in.length || in.name_length) {
        reply(out, in, status::invalid);
        return;
    }
    for (const char byte : in.name) if (byte) { reply(out, in, status::invalid); return; }
    for (const u8 byte : in.data) if (byte) { reply(out, in, status::invalid); return; }
    const i64 clock = sdk::syscall(sys_clock_monotonic);
    if (clock < 0) { reply(out, in, status::io); return; }
    const auto source = user::block_backend::observe();
    // These are mapped explicitly; the internal driver type is not a wire ABI.
    u32 flags = 0;
    const auto flag = [&](u32 internal, u32 wire) { if (source.flags & internal) flags |= wire; };
    flag(block_observation::counters_known, storage_counters_known);
    flag(block_observation::geometry_known, storage_geometry_known);
    flag(block_observation::ready, storage_ready);
    flag(block_observation::failed, storage_failed);
    flag(block_observation::read_only, storage_read_only);
    flag(block_observation::counters_saturated, storage_counters_saturated);
    flag(block_observation::result_known, storage_result_known);
    flag(block_observation::close_result_known, storage_close_result_known);
    flag(block_observation::last_reset_confirmed, storage_last_reset_confirmed);
    const storage_snapshot snapshot{
        storage_snapshot_version, sizeof(storage_snapshot), static_cast<u64>(clock),
        source.backend == block_observation::backend_virtio ? storage_backend_virtio :
        source.backend == block_observation::backend_nvme ? storage_backend_nvme : storage_backend_ata, flags,
        source.sectors, source.logical_block_bytes, source.queue_capacity, source.in_flight,
        source.available_index, source.used_index, 0, source.submitted, source.completed, source.failures,
        source.flush_submitted, source.flush_completed, source.reset_attempts, source.reset_completed,
        source.last_result, source.last_close_result,
    };
    reply(out, in, status::ok);
    out.length = sizeof(snapshot);
    __builtin_memcpy(out.data, &snapshot, sizeof(snapshot));
}

void storage_recover_reply(const request& in, response& out, const client_session& session) {
    if (!session.pid || !resource_bootstrap_channel.send || !resource_bootstrap_channel.receive ||
        session.request_handle != resource_bootstrap_channel.receive ||
        session.response_handle != resource_bootstrap_channel.send) {
        reply(out, in, status::access_denied); return;
    }
    if (in.handle || in.flags != storage_recovery_invalidate_handles || in.reserved ||
        in.offset || in.length || in.name_length) { reply(out, in, status::invalid); return; }
    for (const char byte : in.name) if (byte) { reply(out, in, status::invalid); return; }
    for (const u8 byte : in.data) if (byte) { reply(out, in, status::invalid); return; }
#if !(XOS_BLOCK_VIRTIO_BACKEND || XOS_BLOCK_NVME_INSTANCE) || XOS_FILES_PRIVATE_STORAGE_PROBE || XOS_FILES_PRIVATE_CLIENT_PROBE
    // ATA has no reset proof. A private-slot broker must revoke its independent
    // leases before participating in this administrative operation.
    reply(out, in, status::not_supported);
#else
    const bool healthy_consumer = (mounted && !recovery_failed)
#if XOS_APPLICATION_VOLUME_BLOCKS
        || user::application_files::native_ready()
#endif
        ;
    if (healthy_consumer &&
        !(user::block_backend::observe().flags & block_observation::failed)) {
        reply(out, in, status::busy); return;
    }
#if XOS_APPLICATION_VOLUME_BLOCKS
    user::application_files::native_suspend();
#endif
    mounted = false;
    recovery_failed = true;
    // Never f_close/f_sync old FIL caches after an uncertain write. Unregister
    // the old FatFs mount and invalidate all owners before admitting new I/O.
    (void)f_mount(nullptr, "", 0);
    fs = {};
    for (auto& owner : sessions) {
        owner.cwd = 0; owner.cwd_initialized = false;
        for (auto& opened : owner.opens) opened = {};
    }
    for (auto& description : descriptions) description = {};
    for (auto& object : file_objects) object = {};
    root_object.references = 0;
    file_identity_count = 0; // Preserve next_file_inode and per-session generations.
    staging_file = {}; staging_active = staging_open = false;
    staging_owner = 0; staging_parent = staging_written = staging_total = 0;
    staging_path[0] = staging_leaf[0] = 0;
    maintenance_writer = 0;
    const i64 stopped = user::block_backend::quiesce();
    if (stopped) { reply(out, in, status::io); return; }
    user::block_backend::geometry fresh{};
    if (user::block_backend::reopen(fresh)) { reply(out, in, status::io); return; }
    const auto failed_recovery = [&](status result) {
#if XOS_APPLICATION_VOLUME_BLOCKS
        user::application_files::native_suspend();
#endif
        mounted = false;
        recovery_failed = true;
        (void)f_mount(nullptr, "", 0);
        fs = {};
        // Close the fresh admission without flushing uncertain consumer state.
        // An unproved close remains quarantined by the backend; no auto-reopen.
        (void)user::block_backend::quiesce();
        reply(out, in, result);
    };
#if !XOS_APPLICATION_VOLUME_BLOCKS || XOS_APPLICATION_VOLUME_START
    // A FAT prefix is an explicit 512-byte consumer. Whole-device application
    // volumes skip FatFs and retain the native backend's supported geometry.
    if (fresh.logical_block_bytes != 512) { failed_recovery(status::not_supported); return; }
    if (f_mount(&fs, "", 1) != FR_OK) { failed_recovery(status::io); return; }
    mounted = true;
    recovery_failed = false;
    recover();
    if (!recovery_failed) recover_orphans();
    if (recovery_failed) { failed_recovery(status::io); return; }
#endif
#if XOS_APPLICATION_VOLUME_BLOCKS
    if (user::application_files::native_recover() != user::application_files::storage::status::ok) {
        failed_recovery(status::io); return;
    }
#endif
    recovery_failed = false;
    reply(out, in, status::ok);
#endif
}

void handle(const request& in, response& out, client_session& session, u32 session_index) {
    if (in.magic != request_magic || in.version != abi_version) {
        reply(out, in, status::invalid);
        return;
    }
    const op operation = static_cast<op>(in.operation);
#if defined(XOS_GLIBC_FILES_DEATH_PROBE) && XOS_GLIBC_FILES_DEATH_PROBE
    // Dedicated disposable guest only. Exercise real endpoint teardown without
    // changing the production supervisor's protected-service kill policy.
    constexpr char death_path[] = "/.glibc_g3_service_death";
    if (operation == op::open && in.flags == read_only && in.handle == 0 &&
        in.reserved == 0 && in.offset == 0 && in.length == 0 &&
        in.name_length == sizeof(death_path) - 1) {
        bool matches = true;
        for (u32 i = 0; i < sizeof(death_path); ++i) {
            matches = matches && in.name[i] == death_path[i];
        }
        if (matches) {
            // This service has no console route. The guest harness verifies
            // the observed service PID's kernel reclamation trace and the
            // client's EIO result; no additional authority is needed.
            sdk::exit(86);
        }
    }
#endif
    if (operation == op::application_volume) {
#if XOS_APPLICATION_VOLUME_BLOCKS
        const bool bootstrap = session.pid && resource_bootstrap_channel.send && resource_bootstrap_channel.receive &&
            session.request_handle == resource_bootstrap_channel.receive &&
            session.response_handle == resource_bootstrap_channel.send;
        user::application_files::native_request({session.pid, session.parent_pid, session_index, bootstrap}, in, out);
#else
        reply(out, in, status::not_supported);
#endif
        return;
    }
    if (operation == op::resource_snapshot) {
        resource_snapshot_reply(in, out, session);
        return;
    }
    if (operation == op::storage_snapshot) {
        storage_snapshot_reply(in, out, session);
        return;
    }
    if (operation == op::storage_recover) {
        storage_recover_reply(in, out, session);
        return;
    }
    if (operation == op::ping) {
        reply(out, in, mounted && !recovery_failed ? status::ok : status::io);
        return;
    }
    if (operation == op::block_bench) {
        if (!session.pid || !resource_bootstrap_channel.send || !resource_bootstrap_channel.receive ||
            session.request_handle != resource_bootstrap_channel.receive ||
            session.response_handle != resource_bootstrap_channel.send) {
            reply(out, in, status::access_denied);
            return;
        }
        if (in.length == 0 || in.length > max_block_bench_bytes) {
            reply(out, in, status::invalid);
            return;
        }
        user::block_backend::geometry geometry{};
        u64 sectors_available = 0;
#if XOS_FILES_PRIVATE_STORAGE_PROBE
        LBA_t public_sectors = 0;
        if (disk_status(0) != 0 || disk_ioctl(0, GET_SECTOR_COUNT, &public_sectors) != RES_OK) {
            reply(out, in, status::io);
            return;
        }
        sectors_available = public_sectors;
        geometry = {sectors_available, 512}; // Private slots are admitted only on fixed-512 FatFs.
#else
        if (user::block_backend::query_geometry(geometry) != 0) {
            reply(out, in, status::io);
            return;
        }
        sectors_available = geometry.sectors;
#endif
        if (geometry.logical_block_bytes != 512 && geometry.logical_block_bytes != 4096) {
            reply(out, in, status::not_supported);
            return;
        }
        // Read the complete logical block containing the last requested byte.
        // Nothing is written or returned from the disk; the result remains the
        // caller's requested byte count, including a non-aligned final byte.
        const u32 alignment = geometry.logical_block_bytes / 512;
        u32 remaining = ((in.length + geometry.logical_block_bytes - 1) /
                         geometry.logical_block_bytes) * alignment;
        if (static_cast<u64>(remaining) > sectors_available) {
            reply(out, in, status::no_space);
            return;
        }
        u64 sector = 0;
        while (remaining != 0) {
            const u32 count = remaining > 8 ? 8 : remaining;
            const i64 read = user::block_backend::read(sector, block_bench_buffer, count);
            if (read != 0) { reply(out, in, status::io); return; }
            sector += count;
            remaining -= count;
            sdk::yield();
        }
        reply(out, in, status::ok);
        out.value = in.length;
        return;
    }
    if (!mounted || recovery_failed) { reply(out, in, status::io); return; }
    process_guard_info gate{};
    if (sdk::syscall(sys_process_guard, static_cast<u64>(process_guard_action::query),
                     reinterpret_cast<u64>(&gate)) != 0) { reply(out, in, status::io); return; }
    if (operation == op::maintenance_acquire) {
        if (gate.owner_pid == 0 || gate.worker_pid != session.pid || maintenance_writer != 0 || staging_active) {
            reply(out, in, status::busy); return;
        }
        for (const auto& description : descriptions) {
            if (description.used) { reply(out, in, status::busy); return; }
        }
        if (cleanup_pending()) { reply(out, in, status::busy); return; }
        maintenance_writer = session.pid;
        reply(out, in, status::ok); return;
    }
    if (operation == op::maintenance_release) {
        if (gate.owner_pid != session.pid) { reply(out, in, status::invalid); return; }
        // Dead sessions are swept by the service loop. Do not release while
        // their handles or an unfinished single-file replacement remain open.
        if (staging_active) { reply(out, in, status::busy); return; }
        for (const auto& description : descriptions) {
            if (description.used) { reply(out, in, status::busy); return; }
        }
        if (cleanup_pending()) { reply(out, in, status::busy); return; }
        if (user::block_backend::sync() != 0) { reply(out, in, status::io); return; }
        maintenance_writer = 0;
        reply(out, in, status::ok); return;
    }
    const bool mutating = operation == op::anonymous || operation == op::anonymous_seal ||
        operation == op::clone_session || operation == op::write || operation == op::write_at || operation == op::replace_begin ||
        operation == op::replace_chunk || operation == op::replace_commit || operation == op::replace_abort ||
        operation == op::remove || operation == op::remove_directory || operation == op::mkdir ||
        operation == op::rename || operation == op::rename_noreplace || operation == op::sync ||
        operation == op::truncate || operation == op::set_metadata ||
        (operation == op::open && ((in.flags & open_access_mask) != read_only ||
                                  (in.flags & open_option_mask) != 0));
    if (mutating && (gate.owner_pid != 0 || maintenance_writer != 0) &&
        (gate.owner_pid == 0 || gate.worker_pid != session.pid || maintenance_writer != session.pid)) {
        reply(out, in, status::busy); return;
    }
    switch (operation) {
    case op::list:
        list_directory(in, out, session);
        break;
    case op::stat: {
        path_reference resolved;
        if (!request_path(in, session, resolved, true, true)) { reply(out, in, resolved.error); break; }
        const u32 checked = (in.flags & stat_check_exec) != 0 ? stat_exec_checked : 0;
        const char* path = resolved.path;
        if (path[0] == '\0') {
            reply(out, in, status::ok);
            out.flags = stat_is_directory | checked;
            out.reserved = 1;
            break;
        }
        if (is_dev_directory(path)) {
            reply(out, in, status::ok);
            out.value = 0;
            out.reserved = dev_directory_inode;
            out.flags = stat_is_directory | checked;
            break;
        }
        if (is_null_device(path)) {
            if (checked != 0) { reply(out, in, status::access_denied); break; }
            reply(out, in, status::ok);
            out.value = 0;
            out.reserved = null_device_inode;
            break;
        }
        FILINFO info{};
        const FRESULT result = f_stat(path, &info);
        if (result != FR_OK) { reply(out, in, from_fr(result)); break; }
        const bool directory = (info.fattrib & AM_DIR) != 0;
        const u32 object = find_object(identity_key(info));
        if (checked != 0 && !directory) {
            const status inspected = inspect_path_image(path, object);
            if (inspected != status::ok) { reply(out, in, inspected); break; }
        }
        u16 inode = 0;
        if (!identity_for_info(info, inode)) { reply(out, in, status::full); break; }
        reply(out, in, status::ok);
        out.value = info.fsize;
        out.reserved = inode;
        out.flags = (directory ? stat_is_directory : 0) | checked;
        write_stat_metadata(out, directory, info.fattrib, fat_to_unix(info.fdate, info.ftime));
        if (object != 0) {
            const file_object& retained = file_objects[object - 1];
            if (!retained.directory && !retained.closed) { out.value = f_size(&retained.file); }
            if (retained.unlinked) { out.flags |= stat_unlinked; }
        }
        break;
    }
    case op::cwd_set: {
        if ((in.flags & ~1u) != 0 || in.length != 0 || in.reserved != 0) {
            reply(out, in, status::invalid); break;
        }
        client_session* target = &session;
        if (in.offset != 0 && in.offset != session.pid) {
            target = nullptr;
            for (auto& candidate : sessions) {
                if (candidate.pid == in.offset) { target = &candidate; break; }
            }
            if (target == nullptr) { reply(out, in, status::would_block); break; }
            if (target->parent_pid != session.pid) { reply(out, in, status::invalid); break; }
            if (target->cwd_initialized) { reply(out, in, status::busy); break; }
        }
        if ((in.flags & 1u) != 0 && target->cwd_initialized) { reply(out, in, status::ok); break; }
        u32 directory = 0;
        if (in.handle != 0) {
            open_description* description = description_for(find_open(session, in.handle));
            if (description == nullptr) { reply(out, in, status::bad_handle); break; }
            if (!object_for(*description).directory) { reply(out, in, status::not_directory); break; }
            if (in.name_length != 0) { reply(out, in, status::invalid); break; }
            directory = description->object;
            retain_object(directory);
        } else if (in.name_length == 0) {
            directory = session.cwd;
            retain_object(directory);
        } else {
            path_reference resolved;
            if (!request_path(in, session, resolved, true, true)) { reply(out, in, resolved.error); break; }
            const status code = directory_from_path(resolved, directory);
            if (code != status::ok) { reply(out, in, code); break; }
        }
        const u32 previous = target->cwd;
        target->cwd = directory;
        target->cwd_initialized = true;
        (void)release_object(previous);
        reply(out, in, status::ok);
        break;
    }
    case op::cwd_get:
    case op::resolve_path: {
        path_reference resolved;
        status code = status::ok;
        if (operation == op::cwd_get) {
            code = object_path(session.cwd, resolved.path, true);
        } else {
            if (!request_path(in, session, resolved, true, true)) { reply(out, in, resolved.error); break; }
            char parent[max_name]{};
            code = object_path(resolved.parent, parent, true);
        }
        if (code != status::ok) { reply(out, in, code); break; }
        const u32 length = text_length(resolved.path, max_name);
        if (length + 1 >= max_name) { reply(out, in, status::name_too_long); break; }
        reply(out, in, status::ok);
        out.name[0] = '/';
        for (u32 i = 0; i <= length; ++i) { out.name[i + 1] = resolved.path[i]; }
        out.name_length = length + 1;
        break;
    }
    case op::anonymous:
    case op::open: {
        const bool anonymous = operation == op::anonymous;
        const u32 flags = anonymous ? read_write | open_create | open_exclusive : in.flags;
        const u32 access = flags & open_access_mask;
        const u32 options = flags & open_option_mask;
        const bool directory = (flags & open_directory) != 0;
        path_reference resolved;
        if (anonymous) {
            bool empty = in.handle == 0 && in.flags == 0 && in.reserved == 0 && in.offset == 0 &&
                in.length == 0 && in.name_length == 0;
            for (char byte : in.name) { empty = empty && byte == 0; }
            for (u8 byte : in.data) { empty = empty && byte == 0; }
            if (!empty) { reply(out, in, status::invalid); break; }
            const status named = anonymous_name(resolved.path);
            if (named != status::ok) { reply(out, in, named); break; }
            copy_text(resolved.leaf, resolved.path);
        } else if (!request_path(in, session, resolved, directory, directory)) {
            reply(out, in, resolved.error); break;
        }
        if ((flags & ~open_valid_mask) != 0 ||
            (access != read_only && access != write_only && access != read_write) ||
            ((options & open_exclusive) != 0 && (options & open_create) == 0) ||
            ((options & (open_truncate | open_append)) != 0 && (access & write_only) == 0) ||
            (directory && (access != read_only || options != 0 || (flags & open_pin) != 0)) ||
            ((flags & open_pin) != 0 && (access != read_only || options != 0))) {
            reply(out, in, status::invalid); break;
        }
        if ((access != read_only || options != 0) &&
            authorize_path_mutation(session, gate, resolved.path) != status::ok) {
            reply(out, in, status::access_denied); break;
        }
        open_slots slots{};
        const status selected = select_open_slots(session, session_index, slots);
        if (selected != status::ok) { reply(out, in, selected); break; }
        u32 object = 0;
        if (!directory && is_null_device(resolved.path)) {
            // /dev/null always exists; O_CREAT|O_EXCL must report that.
            if ((options & open_exclusive) != 0) { reply(out, in, status::exists); break; }
            const status opened_null = open_null_object(object);
            if (opened_null != status::ok) { reply(out, in, opened_null); break; }
            auto& null_description = slots.publish(session, object, flags);
            reply(out, in, status::ok);
            out.handle = slots.handle;
            out.reserved = object_for(null_description).inode;
            out.value = 0;
            break;
        }
        const status opened = directory ? directory_from_path(resolved, object)
            : open_file_object(resolved, flags, object);
        if (opened != status::ok) { reply(out, in, opened); break; }
        auto& description = slots.publish(session, object, flags);
        file_object& target = object_for(description);
        if (anonymous) {
            target.anonymous = true;
            target.unlinked = true;
            copy_text(target.backing, resolved.path);
        }
        if (!directory && (options & open_append) != 0 && (options & open_truncate) == 0) {
            description.position = static_cast<u32>(f_size(&target.file));
        }
        reply(out, in, status::ok);
        out.handle = slots.handle;
        out.value = directory ? 0 : f_size(&target.file);
        out.flags = directory ? stat_is_directory : 0;
        out.reserved = target.inode;
        break;
    }
    case op::anonymous_seal: {
        bool empty = in.flags == 0 && in.reserved == 0 && in.offset == 0 &&
            in.length == 0 && in.name_length == 0;
        for (char byte : in.name) { empty = empty && byte == 0; }
        for (u8 byte : in.data) { empty = empty && byte == 0; }
        if (!empty) { reply(out, in, status::invalid); break; }
        open_description* description = description_for(find_open(session, in.handle));
        if (description == nullptr || !object_for(*description).anonymous ||
            description->references == 0) { reply(out, in, status::bad_handle); break; }
        description->flags = read_only;
        reply(out, in, status::ok);
        break;
    }
    case op::retain_pin: {
        if (in.flags != 0 || in.reserved != 0 || in.offset != 0 || in.length != 0 || in.name_length != 0) {
            reply(out, in, status::invalid); break;
        }
        const open_description* source = description_for(find_open(session, in.handle));
        if (source == nullptr || source->references == 0) { reply(out, in, status::bad_handle); break; }
        const file_object& object = object_for(*source);
        if (object.directory) { reply(out, in, status::is_directory); break; }
        if (object.null_device) { reply(out, in, status::not_supported); break; }
        if ((source->flags & read_only) == 0) { reply(out, in, status::access_denied); break; }
        constexpr u32 pin_flags = read_only | open_pin;
        if (open_conflicts_with_pin(source->object, pin_flags)) { reply(out, in, status::busy); break; }
        const u64 size = f_size(&object.file);
        if (object.closed || object.inode < 2 || object.inode >= dev_directory_inode || size > fat32_max_file_bytes) {
            reply(out, in, status::io); break;
        }
        open_slots slots{};
        const status selected = select_open_slots(session, session_index, slots);
        if (selected != status::ok) { reply(out, in, selected); break; }

        // Keep the source object and its FIL even if its public name has moved or gone away.
        retain_object(source->object);
        slots.publish(session, source->object, pin_flags);
        reply(out, in, status::ok);
        out.handle = slots.handle;
        out.value = size;
        out.reserved = object.inode;
        break;
    }
    case op::fstat: {
        open_record* item = find_open(session, in.handle);
        open_description* description = description_for(item);
        if (description == nullptr) { reply(out, in, status::bad_handle); break; }
        const file_object& object = object_for(*description);
        if (object.null_device) {
            reply(out, in, status::ok);
            out.value = 0;
            out.flags = 0;
            out.reserved = null_device_inode;
            break;
        }
        reply(out, in, status::ok);
        out.value = object.directory ? 0 : f_size(&object.file);
        out.flags = (object.directory ? stat_is_directory : 0) | (object.unlinked ? stat_unlinked : 0);
        out.reserved = object.inode;
        write_stat_metadata(out, object.directory, object.metadata_attrib, object.mtime_sec);
        break;
    }
    case op::read_pin_snapshot: {
        static_assert(pin_snapshot_bytes <= ipc_v1_max_grant_pages * 4096);
        if (in.flags || in.reserved || in.name_length || in.length > pin_snapshot_bytes ||
            (!in.length && in.offset)) { reply(out, in, status::invalid); break; }
        auto* desc = description_for(find_open(session, in.handle));
        if (!desc) { reply(out, in, status::bad_handle); break; }
        if ((desc->flags & (open_access_mask | open_pin)) != (read_only | open_pin) ||
            object_for(*desc).directory || object_for(*desc).null_device) {
            reply(out, in, status::access_denied); break;
        }
        ipc_v1_feature_query features{};
        constexpr auto required = static_cast<u64>(ipc_v1_feature::bulk_grant) |
            static_cast<u64>(ipc_v1_feature::grant_release) |
            static_cast<u64>(ipc_v1_feature::delegation_consent);
        if (ipc_v1::query_features(features, false, true, true) ||
            (features.supported_features & required) != required) {
            reply(out, in, status::not_supported); break;
        }
        if (!in.length) {
            reply(out, in, status::ok);
            const pin_snapshot_reply control{1, 0, sdk::pid()};
            __builtin_memcpy(out.data, &control, sizeof(control));
            break;
        }
        FIL& source = file_for(*desc);
        const u64 size = f_size(&source);
        if (in.offset > size || in.length > size - in.offset) { reply(out, in, status::invalid); break; }
        if (f_tell(&source) != in.offset) {
            const auto seek = seek_description(*desc, static_cast<u32>(in.offset));
            if (seek != status::ok) { reply(out, in, seek); break; }
        }
        // The service serializes reads. Only the requested extent is copied
        // into the immutable grant, never the previous request's tail.
        alignas(4096) static u8 scratch[pin_snapshot_bytes];
        UINT count = 0;
        if (f_read(&source, scratch, in.length, &count) != FR_OK || count != in.length) {
            reply(out, in, status::io); break;
        }
        constexpr auto read = static_cast<u32>(ipc_v1_grant_right::read_mapping);
        constexpr auto rights = read | static_cast<u32>(ipc_v1_grant_right::delegate);
        u64 grant = 0, actual = 0, remote = 0;
        if (ipc_v1::grant_create(reinterpret_cast<u64>(scratch), count, rights, grant, actual)) {
            reply(out, in, status::not_supported); break;
        }
        const bool sent = actual == count && !ipc_v1::grant_delegate(grant, session.pid, read, remote);
        if (ipc_v1::grant_release(grant)) { reply(out, in, status::io); break; }
        reply(out, in, sent ? status::ok : status::not_supported);
        if (sent) {
            const pin_snapshot_reply control{1, count, remote};
            __builtin_memcpy(out.data, &control, sizeof(control));
        }
        break;
    }
    case op::read:
    case op::read_at: {
        const bool positioned = operation == op::read_at;
        if (positioned && (in.flags != 0 || in.reserved != 0 || in.name_length != 0 ||
            in.offset > fat32_max_file_bytes || in.length > sizeof(out.data))) {
            reply(out, in, status::invalid); break;
        }
        open_record* item = find_open(session, in.handle);
        open_description* description = description_for(item);
        if (description == nullptr) { reply(out, in, status::bad_handle); break; }
        if (object_for(*description).directory) { reply(out, in, status::is_directory); break; }
        if ((description->flags & read_only) == 0) { reply(out, in, status::invalid); break; }
        if (object_for(*description).null_device) {
            reply(out, in, status::ok); out.length = 0; out.value = 0; break;
        }
        const u32 position = positioned ? static_cast<u32>(in.offset) : description->position;
        const u32 size = static_cast<u32>(f_size(&file_for(*description)));
        if (position >= size) {
            reply(out, in, status::ok);
            out.length = 0;
            out.value = 0;
            break;
        }
        UINT wanted = in.length > sizeof(out.data)
                          ? static_cast<UINT>(sizeof(out.data))
                          : static_cast<UINT>(in.length);
        const u32 remaining = size - position;
        if (wanted > remaining) { wanted = remaining; }
        // A sequential reader already owns the correct physical cursor.
        // Compare the shared FIL, since another description may have moved it.
        if (f_tell(&file_for(*description)) != position) {
            const status seek = seek_description(*description, position);
            if (seek != status::ok) { reply(out, in, seek); break; }
        }
        // reply() clears the buffer, so acknowledge before f_read fills data.
        reply(out, in, status::ok);
        UINT read = 0;
        const FRESULT result = f_read(&file_for(*description), out.data, wanted, &read);
        if (result != FR_OK && read == 0) { reply(out, in, from_fr(result)); break; }
        if (!positioned) { description->position += read; }
        out.length = read;
        out.value = read;
        break;
    }
    case op::write:
    case op::write_at: {
        const bool positioned = operation == op::write_at;
        if (in.length > sizeof(in.data) ||
            (positioned && (in.flags != 0 || in.reserved != 0 || in.name_length != 0 ||
                            in.offset > fat32_max_file_bytes))) {
            reply(out, in, status::invalid); break;
        }
        open_record* item = find_open(session, in.handle);
        open_description* description = description_for(item);
        if (description == nullptr) { reply(out, in, status::bad_handle); break; }
        if (object_for(*description).directory) { reply(out, in, status::is_directory); break; }
        if ((description->flags & write_only) == 0) { reply(out, in, status::invalid); break; }
        // POSIX: a zero-byte write is a pure no-op. It must not move the
        // offset, must not extend the file, and append mode gains nothing.
        if (in.length == 0) { reply(out, in, status::ok); out.value = 0; break; }
        const status authorized = authorize_object_mutation(session, gate, *description);
        if (authorized != status::ok) { reply(out, in, authorized); break; }
        u32 position = positioned ? static_cast<u32>(in.offset) : description->position;
        if (object_for(*description).null_device) {
            if (position > fat32_max_file_bytes || in.length > fat32_max_file_bytes - position) {
                reply(out, in, status::no_space); break;
            }
            reply(out, in, status::ok);
            out.value = in.length;
            if (!positioned) { description->position += in.length; }
            break;
        }
        const u32 offset_before = description->position;
        // read_at/write_at are one service request. Only the physical FIL cursor
        // moves; the retained open-description offset is untouched on every
        // success, short-I/O and failure path. O_APPEND applies only to write.
        if (!positioned && (description->flags & open_append) != 0) {
            position = static_cast<u32>(f_size(&file_for(*description)));
        }
        if (position > fat32_max_file_bytes || in.length > sizeof(in.data) ||
            in.length > fat32_max_file_bytes - position) { reply(out, in, status::no_space); break; }
        // A write past EOF leaves a hole that must read back as zeros; FatFs
        // would otherwise expose whatever the reused clusters contained.
        const u32 size = static_cast<u32>(f_size(&file_for(*description)));
        // Undo a failed write: drop any zero-fill extension first, then put
        // the offset back. The offset never lands past the restored length,
        // because f_lseek beyond EOF re-extends the file with uncleared
        // clusters. A failed restore of the length itself is a real fault;
        // the final reposition is best effort.
        auto undo_failed_write = [&]() {
            if (static_cast<u32>(f_size(&file_for(*description))) > size) {
                if (seek_description(*description, size) != status::ok ||
                    f_truncate(&file_for(*description)) != FR_OK) { recovery_failed = true; }
            }
            const u32 restore = offset_before <= size ? offset_before : size;
            (void)seek_description(*description, restore);
            description->position = offset_before;
        };
        const status grown = grow_with_zeros(*description, size, position);
        if (grown != status::ok) {
            // The caller sees the write fail; undo any zero-fill that already
            // extended the file so the failed write is not observable.
            undo_failed_write();
            reply(out, in, grown); break;
        }
        const status seek = seek_description(*description, position);
        if (seek != status::ok) {
            // The hole may already be on disk; a failed positioning must leave
            // the file exactly as it was before the write attempt.
            undo_failed_write();
            reply(out, in, seek); break;
        }
        UINT written = 0;
        const FRESULT result = f_write(&file_for(*description), in.data, in.length, &written);
        if (!positioned) { description->position = position + written; }
        if (written == 0) {
            // in.length > 0 here, so zero bytes means the media is full
            // (FR_OK reports the short write) or the write errored outright.
            const status code = result == FR_OK ? status::no_space : from_fr(result);
            undo_failed_write();
            reply(out, in, code);
            break;
        }
        reply(out, in, status::ok);
        out.value = written;
        break;
    }
    case op::seek: {
        open_record* item = find_open(session, in.handle);
        open_description* description = description_for(item);
        if (description == nullptr) { reply(out, in, status::bad_handle); break; }
        if (object_for(*description).directory) { reply(out, in, status::is_directory); break; }
        const i64 displacement = static_cast<i64>(in.offset);
        i64 base = 0;
        if (in.flags == seek_current) { base = static_cast<i64>(description->position); }
        else if (in.flags == seek_end) {
            base = object_for(*description).null_device
                ? 0 : static_cast<i64>(f_size(&file_for(*description)));
        }
        else if (in.flags != seek_set) { reply(out, in, status::invalid); break; }
        if ((displacement < 0 && displacement < -base) ||
            (displacement > 0 && base > static_cast<i64>(fat32_max_file_bytes) - displacement)) {
            reply(out, in, status::invalid); break;
        }
        const i64 target = base + displacement;
        if (target < 0 || target > fat32_max_file_bytes) { reply(out, in, status::invalid); break; }
        // Positioning is logical only: it must not change the file length.
        description->position = static_cast<u32>(target);
        reply(out, in, status::ok);
        out.value = description->position;
        break;
    }
    case op::truncate: {
        open_record* item = find_open(session, in.handle);
        open_description* description = description_for(item);
        if (description == nullptr) { reply(out, in, status::bad_handle); break; }
        if (object_for(*description).directory) { reply(out, in, status::is_directory); break; }
        if ((description->flags & write_only) == 0 || in.offset > fat32_max_file_bytes ||
            in.flags != 0 || in.length != 0 || in.name_length != 0) {
            reply(out, in, status::invalid); break;
        }
        if (object_for(*description).null_device) { reply(out, in, status::ok); break; }
        const status authorized = authorize_object_mutation(session, gate, *description);
        if (authorized != status::ok) { reply(out, in, authorized); break; }
        const u32 target = static_cast<u32>(in.offset);
        const u32 current = static_cast<u32>(f_size(&file_for(*description)));
        if (target > current) {
            const status grown = grow_with_zeros(*description, current, target);
            if (grown != status::ok) {
                // Do not report success for a partial extension: restore the
                // original length before returning the real failure.
                if (seek_description(*description, current) == status::ok) {
                    if (f_truncate(&file_for(*description)) != FR_OK) { recovery_failed = true; }
                } else { recovery_failed = true; }
                reply(out, in, grown); break;
            }
        } else if (target < current) {
            const status seek = seek_description(*description, target);
            if (seek != status::ok) { reply(out, in, seek); break; }
            const FRESULT truncate_result = f_truncate(&file_for(*description));
            if (truncate_result != FR_OK) { reply(out, in, from_fr(truncate_result)); break; }
        }
        const FRESULT synced = f_sync(&file_for(*description));
        if (synced != FR_OK) { reply(out, in, from_fr(synced)); break; }
        // ftruncate never changes the file offset.
        reply(out, in, status::ok);
        break;
    }
    case op::close: {
        open_record* item = find_open(session, in.handle);
        if (item == nullptr) { reply(out, in, status::bad_handle); break; }
        reply(out, in, release_open(*item));
        break;
    }
    case op::transfer: {
        open_record* source = find_open(session, in.handle);
        open_description* description = description_for(source);
        if (description == nullptr || in.offset == 0 || in.offset == session.pid) {
            reply(out, in, status::bad_handle); break;
        }
        client_session* target = nullptr;
        u32 target_index = 0;
        for (u32 i = 0; i < max_sessions; ++i) {
            if (sessions[i].pid == in.offset) { target = &sessions[i]; target_index = i; break; }
        }
        if (target == nullptr) { reply(out, in, status::would_block); break; }
        // A caller-supplied PID is not transfer authority: only the process
        // that created the target may inject handles. The kernel supplies the
        // authenticated parent, so an unrelated session cannot fill the quota.
        if (target->parent_pid == 0 || target->parent_pid != session.pid) {
            reply(out, in, status::invalid); break;
        }
        const u32 slot = free_handle_slot(*target);
        u32 target_handle = 0;
        if (slot == max_open) {
            reply(out, in, resource_full(resources::exhaustion::handles)); break;
        }
        if (!next_handle(target_index, target_handle)) { reply(out, in, status::full); break; }
        if (description->references == 0xffffffffu) {
            reply(out, in, resource_full(resources::exhaustion::description_references)); break;
        }
        target->opens[slot] = open_record{target_handle, source->description};
        ++description->references;
        reply(out, in, status::ok);
        out.handle = target_handle;
        break;
    }
    case op::clone_session: {
        if (in.handle != 0 || in.flags != 0 || in.reserved != 0 ||
            in.length != 0 || in.name_length != 0) {
            reply(out, in, status::invalid); break;
        }
        reply(out, in, clone_session(session, in.offset));
        break;
    }
    case op::replace_begin: {
        path_reference resolved;
        if (!request_path(in, session, resolved)) { reply(out, in, resolved.error); break; }
        const char* path = resolved.path;
        if (is_dev_directory(path) || is_null_device(path)) {
            reply(out, in, status::invalid); break;
        }
        if (in.length > fat32_max_file_bytes) { reply(out, in, status::invalid); break; }
        const status authorized = authorize_path_mutation(session, gate, path);
        if (authorized != status::ok) { reply(out, in, authorized); break; }
        if (staging_active) {
            reply(out, in, status::busy);
            break;
        }
        FILINFO info{};
        const FRESULT target_result = f_stat(path, &info);
        const bool target_exists = target_result == FR_OK;
        if (target_exists && (info.fattrib & AM_DIR) != 0) { reply(out, in, status::invalid); break; }
        if (target_result != FR_OK && target_result != FR_NO_FILE) {
            reply(out, in, from_fr(target_result)); break;
        }
        const u64 required = required_staging_bytes(in.length);
        if (required > available_bytes()) { reply(out, in, status::no_space); break; }
        const FRESULT opened = f_open(&staging_file, temp_name, FA_CREATE_ALWAYS | FA_WRITE);
        if (opened != FR_OK) { reply(out, in, from_fr(opened)); break; }
        staging_open = true;
        staging_active = true;
        staging_owner = session.pid;
        staging_written = 0;
        staging_total = in.length;
        copy_text(staging_path, path);
        staging_parent = resolved.parent;
        retain_object(staging_parent);
        copy_text(staging_leaf, resolved.leaf);
        reply(out, in, status::ok);
        out.value = staging_total;
        break;
    }
    case op::replace_chunk: {
        if (!staging_active || staging_owner != session.pid) { reply(out, in, status::bad_handle); break; }
        if (!staging_open || in.offset != staging_written || in.length > sizeof(in.data) ||
            in.length > staging_total - staging_written) { reply(out, in, status::invalid); break; }
        UINT written = 0;
        const FRESULT result = f_write(&staging_file, in.data, in.length, &written);
        staging_written += written;
        reply(out, in, result != FR_OK ? from_fr(result) :
                       written == in.length ? status::ok : status::no_space);
        out.value = staging_written;
        break;
    }
    case op::replace_commit: {
        if (!staging_active || staging_owner != session.pid) { reply(out, in, status::bad_handle); break; }
        if (!staging_open || staging_written != staging_total) { reply(out, in, status::invalid); break; }
        if (!refresh_staging_path()) { abort_staging(); reply(out, in, status::not_found); break; }
        const status authorized = authorize_path_mutation(session, gate, staging_path);
        if (authorized != status::ok) { abort_staging(); reply(out, in, authorized); break; }
        FRESULT result = f_sync(&staging_file);
        const FRESULT closed = f_close(&staging_file);
        if (result == FR_OK) { result = closed; }
        if (closed == FR_OK) { staging_open = false; }
        if (result != FR_OK) { abort_staging(); reply(out, in, from_fr(result)); break; }
        FILINFO target{}, source{};
        const FRESULT target_result = f_stat(staging_path, &target);
        if (target_result != FR_OK && target_result != FR_NO_FILE) {
            abort_staging(); reply(out, in, from_fr(target_result)); break;
        }
        if (target_result == FR_OK && (target.fattrib & AM_DIR) != 0) {
            abort_staging(); reply(out, in, status::is_directory); break;
        }
        if (f_stat(temp_name, &source) != FR_OK) { abort_staging(); reply(out, in, status::io); break; }
        const status committed = replace_namespace(temp_name, staging_path, source,
            target_result == FR_OK ? &target : nullptr, true);
        if (committed == status::ok && disk_ioctl(0, CTRL_SYNC, nullptr) != RES_OK) { recovery_failed = true; }
        const u32 written = staging_written;
        if (!recovery_failed) { abort_staging(); }
        else {
            staging_active = false;
            staging_owner = 0;
            (void)release_object(staging_parent);
            staging_parent = 0;
        }
        reply(out, in, recovery_failed ? status::io : committed);
        out.value = written;
        break;
    }
    case op::replace_abort:
        if (!staging_active || staging_owner != session.pid) { reply(out, in, status::bad_handle); break; }
        abort_staging();
        reply(out, in, recovery_failed ? status::io : status::ok);
        break;
    case op::sync: {
        status code = status::ok;
        for (auto& item : file_objects) {
            if (!item.used || item.directory || item.closed) { continue; }
            char full_path[max_name]{};
            const u32 index = static_cast<u32>(&item - file_objects) + 1;
            code = object_path(index, full_path);
            if (code != status::ok) { break; }
            // A read-only open must not let an ordinary sync rewrite protected
            // FAT metadata. There can be no pending ordinary data for this
            // object because writable protected opens are rejected above.
            if (protected_namespace_path(full_path) && !protected_mutation_allowed(session, gate)) {
                continue;
            }
            const FRESULT synced = f_sync(&item.file);
            if (synced != FR_OK) { code = from_fr(synced); break; }
            // f_sync rewrites the directory entry timestamp; keep the cache in sync.
            // item.name is the leaf name; use object_path for the full path so
            // nested and unlinked objects are queried correctly.
            FILINFO refreshed_info{};
            if (f_stat(full_path, &refreshed_info) == FR_OK) {
                item.metadata_attrib = refreshed_info.fattrib;
                item.mtime_sec = fat_to_unix(refreshed_info.fdate, refreshed_info.ftime);
            }
        }
        if (code == status::ok && staging_active && staging_open && f_sync(&staging_file) != FR_OK) {
            code = status::io;
        }
        if (code == status::ok && disk_ioctl(0, CTRL_SYNC, nullptr) != RES_OK) { code = status::io; }
        reply(out, in, code);
        break;
    }
    case op::remove_directory:
    case op::remove: {
        const bool directory_only = operation == op::remove_directory;
        if (directory_only && (in.handle != 0 || in.flags != 0 || in.reserved != 0 ||
                               in.offset != 0 || in.length != 0)) {
            reply(out, in, status::invalid); break;
        }
        path_reference resolved;
        const bool resolved_path = directory_only ? directory_mutation_path(in, session, resolved)
                                                 : request_path(in, session, resolved);
        if (!resolved_path) { reply(out, in, resolved.error); break; }
        const char* path = resolved.path;
        if (resolved.leaf[0] == '\0') { reply(out, in, status::invalid); break; }
        const status authorized = authorize_path_mutation(session, gate, path);
        if (authorized != status::ok) { reply(out, in, authorized); break; }
        if (directory_only && is_dev_directory(path)) { reply(out, in, status::not_empty); break; }
        if (directory_only && is_null_device(path)) { reply(out, in, status::not_directory); break; }
        if (staging_active && refresh_staging_path() && same_path_object(staging_path, path)) {
            reply(out, in, status::busy); break;
        }
        FILINFO info{};
        const FRESULT found = f_stat(path, &info);
        if (found != FR_OK) { reply(out, in, from_fr(found)); break; }
        const bool directory = (info.fattrib & AM_DIR) != 0;
        if (directory_only && !directory) { reply(out, in, status::not_directory); break; }
        if (directory) {
            if (!directory_only && (in.flags & allow_directory) == 0) {
                reply(out, in, status::invalid); break;
            }
            const status empty = directory_empty(path);
            if (empty != status::ok) { reply(out, in, empty); break; }
        }
        const u32 object = find_object(identity_key(info));
        if (object != 0) { reply(out, in, detach_object(object, path, info)); break; }
        const FRESULT removed = f_unlink(path);
        if (removed == FR_OK) { (void)forget_identity(identity_key(info)); }
        reply(out, in, from_fr(removed));
        break;
    }
    case op::mkdir: {
        path_reference resolved;
        if (!directory_mutation_path(in, session, resolved, true)) { reply(out, in, resolved.error); break; }
        if (resolved.leaf[0] == '\0' || is_dev_directory(resolved.path) || is_null_device(resolved.path)) {
            reply(out, in, status::exists); break;
        }
        const status authorized = authorize_path_mutation(session, gate, resolved.path);
        if (authorized != status::ok) { reply(out, in, authorized); break; }
        reply(out, in, from_fr(f_mkdir(resolved.path)));
        break;
    }
    case op::rename:
    case op::rename_noreplace: {
        const bool no_replace = operation == op::rename_noreplace;
        if (no_replace && (in.handle || in.flags || in.reserved || in.offset)) {
            reply(out, in, status::invalid); break;
        }
        path_reference source, target;
        if (!request_path(in, session, source)) { reply(out, in, source.error); break; }
        target.error = resolve_service_path(session, reinterpret_cast<const char*>(in.data), in.length, target);
        if (target.error != status::ok) { reply(out, in, target.error); break; }
        if (source.leaf[0] == '\0' || target.leaf[0] == '\0') { reply(out, in, status::invalid); break; }
        const char* old_path = source.path;
        const char* new_path = target.path;
        const status source_authorized = authorize_path_mutation(session, gate, old_path);
        const status target_authorized = authorize_path_mutation(session, gate, new_path);
        if (source_authorized != status::ok || target_authorized != status::ok) {
            reply(out, in, status::access_denied); break;
        }
        if (staging_active && refresh_staging_path() &&
            (same_path_object(staging_path, old_path) || same_path_object(staging_path, new_path))) {
            reply(out, in, status::busy); break;
        }
        // The virtual device namespace has no matching FAT entry. Do not
        // install an invisible disk object behind a name that stat resolves.
        if (no_replace && (is_dev_directory(old_path) || is_null_device(old_path))) {
            reply(out, in, status::not_supported); break;
        }
        FILINFO old_info{}, new_info{};
        const FRESULT old_result = f_stat(old_path, &old_info);
        if (old_result != FR_OK) { reply(out, in, from_fr(old_result)); break; }
        if (no_replace && (is_dev_directory(new_path) || is_null_device(new_path))) {
            reply(out, in, status::exists); break;
        }
        const FRESULT new_result = f_stat(new_path, &new_info);
        if (new_result != FR_OK && !missing(new_result)) { reply(out, in, from_fr(new_result)); break; }
        const bool exists = new_result == FR_OK;
        // Reject aliases too, before the ordinary rename same-object fast path.
        if (no_replace && exists) { reply(out, in, status::exists); break; }
        const bool directory = (old_info.fattrib & AM_DIR) != 0;
        const u32 moving = find_object(identity_key(old_info));
        if (exists && same_identity_key(identity_key(old_info), identity_key(new_info))) {
            if (names_equal_exact(old_path, new_path)) { reply(out, in, status::ok); break; }
            const status code = move_disk_object(old_path, new_path, old_info);
            if (code == status::ok) { relocate_object(moving, target.parent, target.leaf); }
            reply(out, in, code); break;
        }
        if (directory) {
            const int ancestor = directory_is_ancestor(old_info, new_path);
            if (ancestor < 0) { reply(out, in, status::io); break; }
            if (ancestor > 0) { reply(out, in, status::invalid); break; }
        }
        if (exists) {
            const bool target_directory = (new_info.fattrib & AM_DIR) != 0;
            if (directory != target_directory) {
                reply(out, in, target_directory ? status::is_directory : status::not_directory); break;
            }
            if (directory) {
                const status empty = directory_empty(new_path);
                if (empty != status::ok) { reply(out, in, empty); break; }
            }
        }
        const status renamed = replace_namespace(old_path, new_path, old_info, exists ? &new_info : nullptr);
        if (renamed == status::ok) { relocate_object(moving, target.parent, target.leaf); }
        reply(out, in, renamed);
        break;
    }
    case op::set_metadata: {
        if (in.length != sizeof(metadata_request) || in.flags != 0 || in.offset != 0 ||
            in.reserved != 0 || (in.handle == 0 && in.name_length == 0) ||
            (in.handle != 0 && in.name_length != 0)) {
            reply(out, in, status::invalid);
            break;
        }
        metadata_request metadata{};
        for (u32 i = 0; i < sizeof(metadata); ++i) {
            reinterpret_cast<u8*>(&metadata)[i] = in.data[i];
        }
        if (metadata.version != 1 || metadata.reserved != 0 ||
            (metadata.mask & ~(metadata_read_only | metadata_mtime | metadata_atime)) != 0 ||
            (metadata.attr & ~static_cast<u16>(AM_RDO)) != 0) {
            reply(out, in, status::invalid);
            break;
        }
        if (((metadata.mask & metadata_atime) != 0 &&
             (metadata.atime_nsec < 0 || metadata.atime_nsec >= 1000000000)) ||
            ((metadata.mask & metadata_mtime) != 0 &&
             (metadata.mtime_nsec < 0 || metadata.mtime_nsec >= 1000000000))) {
            reply(out, in, status::invalid);
            break;
        }
        // Each metadata write is a single field; combined fields cannot be
        // committed atomically on this backend.
        u32 field_count = 0;
        for (u32 bit = 0; bit < 3; ++bit) {
            if ((metadata.mask & (1u << bit)) != 0) { ++field_count; }
        }
        if (field_count > 1) { reply(out, in, status::not_supported); break; }
        char path[max_name]{};
        file_object* object = nullptr;
        if (in.handle != 0) {
            open_description* description = description_for(find_open(session, in.handle));
            if (description == nullptr) { reply(out, in, status::bad_handle); break; }
            object = &object_for(*description);
            if (object->null_device || object->unlinked) { reply(out, in, status::not_supported); break; }
            const status named = file_object_path(*object, path);
            if (named != status::ok) { reply(out, in, named); break; }
            const status authorized = authorize_path_mutation(session, gate, path);
            if (authorized != status::ok) { reply(out, in, authorized); break; }
            // Flush pending data so a later f_sync/f_close cannot rewrite the
            // directory entry with GET_FATTIME() and undo f_utime.  Directories
            // have no open FIL and must not be synced here.
            if (!object->directory) {
                const FRESULT synced = f_sync(&file_for(*description));
                if (synced != FR_OK) { reply(out, in, from_fr(synced)); break; }
            }
        } else {
            path_reference resolved;
            if (!request_path(in, session, resolved)) { reply(out, in, resolved.error); break; }
            copy_text(path, resolved.path);
            const status authorized = authorize_path_mutation(session, gate, path);
            if (authorized != status::ok) { reply(out, in, authorized); break; }
        }
        if ((metadata.mask & metadata_atime) != 0) { reply(out, in, status::not_supported); break; }
        FILINFO info{};
        const FRESULT found = f_stat(path, &info);
        if (found != FR_OK) { reply(out, in, from_fr(found)); break; }
        if ((metadata.mask & metadata_read_only) != 0) {
            // Directory RDO has no verified write enforcement on this backend.
            if ((info.fattrib & AM_DIR) != 0) { reply(out, in, status::not_supported); break; }
            const FRESULT changed = f_chmod(path, (metadata.attr & AM_RDO) != 0 ? AM_RDO : 0, AM_RDO);
            if (changed != FR_OK) { reply(out, in, from_fr(changed)); break; }
        }
        if ((metadata.mask & metadata_mtime) != 0) {
            u16 fdate = 0, ftime = 0;
            if (!unix_to_fat(static_cast<u64>(metadata.mtime_sec), fdate, ftime)) {
                reply(out, in, status::invalid);
                break;
            }
            FILINFO stamp{};
            stamp.fdate = fdate;
            stamp.ftime = ftime;
            const FRESULT touched = f_utime(path, &stamp);
            if (touched != FR_OK) { reply(out, in, from_fr(touched)); break; }
        }
        if (f_stat(path, &info) == FR_OK) {
            file_object* refreshed = object;
            if (refreshed == nullptr) {
                const u32 index = find_object(identity_key(info));
                if (index != 0) { refreshed = &file_objects[index - 1]; }
            }
            if (refreshed != nullptr) {
                refreshed->metadata_attrib = info.fattrib;
                refreshed->mtime_sec = fat_to_unix(info.fdate, info.ftime);
            }
        }
        reply(out, in, status::ok);
        break;
    }
    default:
        reply(out, in, status::invalid);
        break;
    }
}
}

extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    const FRESULT mounted_result = f_mount(&fs, "", 1);
    mounted = mounted_result == FR_OK;
    if (mounted) { recover(); if (!recovery_failed) { recover_orphans(); } }
#if XOS_FILES_PRIVATE_CLIENT_PROBE
    namespace storage = user::files_private_storage;
#if XOS_FILES_PRIVATE_LAUNCH_LEASE && XOS_FILES_PRIVATE_DESKTOP_LEASE
#error "Select one explicit private storage lease profile"
#elif XOS_FILES_PRIVATE_LAUNCH_LEASE
    // Isolated provisioning launch acceptance; never selected by default.
    constexpr auto lease = storage::lease_profile::launch_acceptance;
#elif XOS_FILES_PRIVATE_DESKTOP_LEASE
    // The authenticated desktop supervisor owns the backing store for its full session.
    constexpr auto lease = storage::lease_profile::desktop;
#else
    constexpr auto lease = storage::lease_profile::short_operation;
#endif
    storage::broker private_broker(storage::private_slot_io(), lease);
    if (!private_broker.establish_bootstrap()) {
        recovery_failed = true;
    }
#elif XOS_FILES_PRIVATE_STORAGE_PROBE
    if (mounted && !recovery_failed && !xos::user::files_private_storage::verify_test_slots()) {
        recovery_failed = true;
    }
#endif
    if (sdk::ipc_handles(resource_bootstrap_channel.send, resource_bootstrap_channel.receive) != 0)
        resource_bootstrap_channel = {};
#if XOS_APPLICATION_VOLUME_BLOCKS
    user::application_files::native_start();
#endif
    const u64 own_pid = sdk::pid();
#if XOS_FILES_UNCERTAIN_PROBE
    resources::usage resource_peak{};
    u64 last_resource_sample = 0;
    constexpr u64 resource_interval_ns = 1000000000;
#endif
    user::files::read_sweep sweep;
    for (;;) {
        retry_description_cleanup();
        for (u32 index = 0; index < max_sessions; ++index) {
            if (!sweep.visit(sessions[index].pid != 0)) continue;
            file_session_info info{};
            if (sdk::syscall(sys_file_session, index, reinterpret_cast<u64>(&info)) != 0) { continue; }
            if (info.pid == own_pid) { continue; }
            client_session& session = sessions[index];
            if (info.pid == 0) {
                if (session.pid != 0) { sweep.served(false); close_session(session); session = client_session{}; }
                continue;
            }
            if (session.pid != info.pid) {
                sweep.served(false);
                if (session.pid != 0) { close_session(session); }
                session = client_session{};
                session.pid = info.pid;
            }
            session.parent_pid = info.parent_pid;
            session.request_handle = info.request_handle;
            session.response_handle = info.response_handle;
            request& in = request_buffer;
            const i64 received = sdk::ipc_recv(session.request_handle, &in, sizeof(in));
            if (received <= 0) { continue; }
#if XOS_FILES_PRIVATE_CLIENT_PROBE
            namespace storage = user::files_private_storage;
            if (received == sizeof(storage::grant_request) && private_broker.bootstrap_session(info)) {
                sweep.served(false);
                storage::grant_request grant;
                __builtin_memcpy(static_cast<void*>(&grant), &in, sizeof(grant));
                const auto offered = private_broker.grant(grant, info, index, mounted && !recovery_failed);
                if (sdk::ipc_send(session.response_handle, &offered, sizeof(offered)) != 0 &&
                    offered.status == storage::result::ok) {
                    private_broker.revoke();
                }
                continue;
            }
#endif
            response& out = response_buffer;
            out = response{};
            if (received != static_cast<i64>(sizeof(in))) {
                out.magic = file::response_magic;
                out.version = file::abi_version;
                out.status_code = static_cast<i32>(file::status::invalid);
            } else {
                handle(in, out, session, index);
            }
#if XOS_FILES_UNCERTAIN_PROBE
            if (files_uncertain_probe::drop(index, session.pid, in, out)) {
                sweep.served(false);
                continue;
            }
#endif
            const auto sent = sdk::ipc_send(session.response_handle, &out, sizeof(out));
            sweep.served(sent == 0 && received == sizeof(in) && out.status_code == 0 &&
                         ((in.operation == static_cast<u16>(op::read_at) && out.length != 0) ||
                          (in.operation == static_cast<u16>(op::read_pin_snapshot) && in.length != 0)));
        }
        sweep.finish();
#if XOS_FILES_PRIVATE_CLIENT_PROBE
        private_broker.poll(mounted && !recovery_failed);
#endif
#if XOS_FILES_UNCERTAIN_PROBE
        // The disposable probe already owns console fd 1. Sample only after
        // the service has published replies and completed its sweep.
        const i64 clock = sdk::syscall(sys_clock_monotonic);
        if (clock > 0) {
            const auto now = static_cast<u64>(clock);
            if (last_resource_sample == 0 || now - last_resource_sample >= resource_interval_ns) {
                last_resource_sample = now;
                resources::emit(observe_file_resources(resource_peak), now);
            }
        }
#endif
        sdk::yield();
    }
}
