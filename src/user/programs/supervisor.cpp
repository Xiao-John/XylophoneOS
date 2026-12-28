// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT base and pre-migration Apache-2.0 grants are retained.
#include <xos/sdk.hpp>
#include <xos/application_budget.hpp>
#include <xos/ipc_v1.hpp>
#include <xos/interactium_control.hpp>
#include <xos/audio_client.hpp>
#include <xos/pcm_client.hpp>
#include <xos/display_client.hpp>
#include <xos/elf.hpp>
#include <xos/execution.hpp>
#include <xos/fault_sha256.hpp>
#include <string.h>
#if !defined(XOS_FREESTANDING_NATIVE)
#include <unistd.h>
#endif
#include <xos/file_ui.hpp>
#include <xos/file_abi.hpp>
#include <xos/file_client.hpp>
#include <xos/text.hpp>
#include "../services/persistent_recovery.hpp"
#if XOS_HOST_AGENT
#include "../services/xew_console.hpp"
#endif
#include <xos/thread_abi.hpp>
#include <xos/device.hpp>
#include <xos/net_client.hpp>
#include <xos/net_service_client.hpp>
#include <xos/resource_capacity.h>
#include "fault_bundle.hpp"
#include "driver_manager.hpp"
#include "driver_inventory.hpp"
#include "application_file_shell.hpp"
#if XOS_XYPM_GHCR_CATALOG
#include "xypm_ghcr_catalog.hpp"
#endif
#include "../services/shell_terminal.hpp"
#include "../services/boot_install.hpp"
#if XOS_FILES_PRIVATE_CLIENT_PROBE
#include "../services/files_private_broker.hpp"
#endif
#if XOS_PUMPKIN_DURABLE_PROBE
#include "../../../tests/fixtures/pumpkin/durable_probe_supervisor.hpp"
#if XOS_PUMPKIN_NATIVE_LOGIN
#include "../pumpkin/native_login.hpp"
#endif
#if XOS_PUMPKIN_MOBIUS
#include "pumpkin_desktop_binding.hpp"
#endif
#endif

namespace {
using namespace xos;
using namespace xos::sdk;

bool demo_keep;
bool demo_quiet;
bool verbose_trace;
bool persistent_recovery_gate;
xos::audio::client audio_session;
xos::interactium::desktop_controller desktop_control;
u64 audio_service_pid, audio_retry_after_ns;
bool audio_autostart = true;

void show_files_resources() {
    file::client files;
    const i64 now = syscall(sys_clock_monotonic);
    file::resource_snapshot sample{};
    i64 result = static_cast<i64>(file::status::io);
    constexpr i64 deadline_ns = 2000000000;
    if (now >= 0 && now <= 0x7fffffffffffffffLL - deadline_ns &&
        files.set_deadline(static_cast<u64>(now + deadline_ns)) && files.init())
        result = files.query_resources(sample);
    if (result != 0) {
        print("[files-resources] unavailable error=");
        signed_decimal(result);
        print("\n");
        return;
    }

    char line[256];
    u32 used = 0;
    const auto append = [&](const char* label) {
        while (*label && used < sizeof(line)) line[used++] = *label++;
    };
    const auto value = [&](u64 number) {
        char digits[20];
        u32 count = 0;
        do { digits[count++] = static_cast<char>('0' + number % 10); number /= 10; } while (number);
        while (count && used < sizeof(line)) line[used++] = digits[--count];
    };
    const auto pool = [&](const char* label, file::resource_snapshot::occupancy occupancy) {
        append(label); value(occupancy.used); append("/"); value(occupancy.capacity);
    };
    const auto emit = [&]() {
        append("\n");
        if (used < sizeof(line)) (void)sdk::write(1, line, used);
        used = 0;
    };

    append("[files-resources] at_ns="); value(sample.sampled_at_ns);
    pool(" sessions=", sample.sessions);
    pool(" handles=", sample.handles);
    pool(" descriptions=", sample.descriptions);
    pool(" objects=", sample.objects);
    emit();
    append("[files-resources-detail] closing="); value(sample.closing_descriptions);
    append(" pinned="); value(sample.pinned_objects);
    append(" mounted="); value((sample.flags & file::resource_volume_mounted) != 0);
    append(" recovery_failed="); value((sample.flags & file::resource_recovery_failed) != 0);
    append(" bytes=");
    if (sample.flags & file::resource_volume_valid) {
        value(sample.volume_free_bytes); append("/"); value(sample.volume_total_bytes);
    } else {
        append("unknown");
    }
    emit();
}

void show_storage_resources() {
    file::client files;
    file::storage_snapshot sample{};
    const i64 now = syscall(sys_clock_monotonic);
    i64 result = static_cast<i64>(file::status::io);
    if (now >= 0 && now <= 0x7fffffffffffffffLL - 2000000000LL &&
        files.set_deadline(static_cast<u64>(now + 2000000000LL)) && files.init())
        result = files.query_storage(sample);
    if (result) {
        print("[storage] unavailable error="); signed_decimal(result); print("\n");
        return;
    }
    print("[storage] backend=");
    print(sample.backend == file::storage_backend_virtio ? "virtio" :
          sample.backend == file::storage_backend_nvme ? "nvme" : "ata");
    if (!(sample.flags & file::storage_counters_known)) {
        print(" counters=unobserved geometry=unobserved\n");
        return;
    }
    const auto value = [&](const char* label, u64 number) { print(label); decimal(number); };
    value(" at_ns=", sample.sampled_at_ns);
    value(" ready=", (sample.flags & file::storage_ready) != 0);
    value(" failed=", (sample.flags & file::storage_failed) != 0);
    value(" readonly=", (sample.flags & file::storage_read_only) != 0);
    value(" saturated=", (sample.flags & file::storage_counters_saturated) != 0);
    if (sample.flags & file::storage_geometry_known) {
        value(" last_sectors_512=", sample.sectors);
        value(" logical_bytes=", sample.logical_block_bytes);
    } else print(" geometry=unobserved");
    print("\n[storage-queue]");
    value(" descriptors=", sample.queue_capacity); value(" in_flight=", sample.in_flight);
    value(" avail=", sample.available_index); value(" used=", sample.used_index);
    value(" submitted=", sample.submitted); value(" completed=", sample.completed);
    value(" failures=", sample.failures);
    print("\n[storage-flush]"); value(" submitted=", sample.flush_submitted);
    value(" succeeded=", sample.flush_completed);
    print("\n[storage-reset]"); value(" attempts=", sample.reset_attempts);
    value(" confirmed=", sample.reset_completed);
    value(" last_confirmed=", (sample.flags & file::storage_last_reset_confirmed) != 0);
    print(" last_io=");
    if (sample.flags & file::storage_result_known) signed_decimal(sample.last_result);
    else print("unknown");
    print(" last_close=");
    if (sample.flags & file::storage_close_result_known) signed_decimal(sample.last_close_result);
    else print("unknown");
    print(" kernel_dma_reclamation=unobserved\n");
}

bool marker_is_absent() {
    file::client files;
    return files.init() && user::transaction_absent(files);
}

void quiet_boot_demos() {
    for (u64 demo = 1; demo <= 4; ++demo) { (void)syscall(10, demo); }
    demo_quiet = true;
}

void start_persistent_recovery_gate() {
    if (marker_is_absent()) { return; }
    persistent_recovery_gate = true;
    // The boot demos are the only ordinary tasks allowed before Xsh starts.
    quiet_boot_demos();
    const i64 guarded = syscall(sys_process_guard, static_cast<u64>(process_guard_action::begin));
    print(guarded == 0 ? "maintenance: persistent recovery required\n"
                       : "maintenance: recovery check failed; startup locked\n");
}

// Session-only command history, bounded independently of the supervisor stack.
constexpr u32 history_capacity = 16;
constexpr u32 input_capacity = 2048;
char input_history[history_capacity][input_capacity]{};
u32 history_first;
u32 history_count;

char* history_line(u32 index) {
    return input_history[(history_first + index) % history_capacity];
}

u32 input_columns(const char* line, u32 start, u32 end) {
    u32 columns = 0;
    while (start < end) {
        xos::text::decoded unit{};
        if (xos::text::decode(line + start, end - start, unit) != xos::text::decode_status::ok) {
            ++start; ++columns; continue;
        }
        columns += xos::text::width(unit.codepoint);
        start += unit.bytes;
    }
    return columns;
}

u32 previous_character(const char* line, u32 position) {
    if (position == 0) { return 0; }
    --position;
    while (position != 0 && xos::text::continuation(static_cast<u8>(line[position]))) { --position; }
    return position;
}

u32 next_character(const char* line, u32 length, u32 position) {
    if (position >= length) { return length; }
    xos::text::decoded unit{};
    if (xos::text::decode(line + position, length - position, unit) != xos::text::decode_status::ok) {
        return position + 1;
    }
    return position + unit.bytes;
}

void redraw_input(const char* line, u32 length, u32 position) {
    print("\rxsh> ");
    for (u32 at = 0; at < length;) {
        const i64 sent = xos::sdk::write(1, line + at, length - at);
        if (sent <= 0 || sent > length - at) { return; }
        at += static_cast<u32>(sent);
    }
    print("\x1b[K");
    u32 columns = input_columns(line, position, length);
    if (!columns) { return; }
    char backspaces[256];
    memset(backspaces, '\b', columns < sizeof(backspaces) ? columns : sizeof(backspaces));
    while (columns) {
        const u32 count = columns < sizeof(backspaces) ? columns : sizeof(backspaces);
        const i64 sent = xos::sdk::write(1, backspaces, count);
        if (sent <= 0 || sent > count) { return; }
        columns -= static_cast<u32>(sent);
    }
}

void remember_input(const char* line, u32 length) {
    if (length == 0) { return; }
    if (history_count != 0 && equal(history_line(history_count - 1), line)) { return; }
    if (history_count == history_capacity) {
        history_first = (history_first + 1) % history_capacity;
    } else {
        ++history_count;
    }
    char* slot = history_line(history_count - 1);
    memcpy(slot, line, length);
    slot[length] = '\0';
}

u64 number(const char* text) {
    u64 value = 0;
    if (*text == '\0') { return 0; }
    while (*text != '\0') {
        if (*text < '0' || *text > '9' || value > (~u64{0} - 9) / 10) { return 0; }
        value = value * 10 + static_cast<u64>(*text++ - '0');
    }
    return value;
}
void display_started(i64 child,i64 result) {
    char output[96]{};u32 used=0;
    const auto append=[&](const char* text){while(*text!=0 && used+1<sizeof(output)){output[used++]=*text++;}};
    const auto integer=[&](i64 value){
        if(value<0){output[used++]='-';}
        u64 number_value=value<0?u64{0}-static_cast<u64>(value):static_cast<u64>(value);
        char digits[20];u32 count=0;
        do{digits[count++]=static_cast<char>('0'+number_value%10);number_value/=10;}while(number_value!=0);
        while(count!=0){output[used++]=digits[--count];}
    };
    append("[display-start] pid=");integer(child);append(" result=");integer(result);append("\n");
    (void)xos::sdk::write(1,output,used); // one serial write: service startup cannot split this receipt
}

// A newly runnable child can print or fault between any two syscalls. Keep
// the launch prefix and PID together, and fit ordinary paths in that write.
void report_started(u64 child, const char* label = "", const char* name = "", bool trace = true) {
    char line[256];
    const char* prefix = trace ? "[loader] started pid=" : "xsh: started pid=";
    usize used = length(prefix);
    memcpy(line, prefix, used);
    char digits[20];
    u32 count = 0;
    do {
        digits[count++] = static_cast<char>('0' + child % 10);
        child /= 10;
    } while (child);
    while (count) line[used++] = digits[--count];
    const usize key = length(label), size = length(name);
    if (key + size + 2 > sizeof(line) - used) {
        line[used] = 0;
        print(line); print(label); print(name); print("\n");
        return;
    }
    memcpy(line + used, label, key);
    memcpy(line + used + key, name, size);
    used += key + size;
    line[used++] = '\n';
    line[used] = 0;
    print(line);
}

void report_result(const process_status& status, bool explicit_wait, const fault_bundle::receipt* diagnostic) {
    if (!verbose_trace) {
        if (status.outcome == process_outcome::exited) {
            if (status.code != 0 || explicit_wait) {
                print("xsh: program exited with status "); signed_decimal(status.code); print("\n");
            }
        } else if (status.outcome == process_outcome::faulted) {
            print("xsh: program faulted (vector="); decimal(status.vector); print(")\n");
        } else {
            print("xsh: program cancelled (code="); signed_decimal(status.code); print(")\n");
        }
        if (diagnostic != nullptr && !fault_bundle::save(status, *diagnostic)) { print("[fault-bundle] not saved; result unknown\n"); }
        return;
    }
    print("[wait] pid="); decimal(status.pid); print(" kind=");
    switch (status.outcome) {
    case process_outcome::exited: print("exited"); break;
    case process_outcome::faulted: print("faulted"); break;
    case process_outcome::killed: print("killed"); break;
    }
    print(" code="); signed_decimal(status.code);
    if (status.outcome == process_outcome::faulted) {
        print(" vector="); decimal(status.vector); print(" address="); decimal(status.address);
    }
    print("\n");
    if (diagnostic != nullptr && !fault_bundle::save(status, *diagnostic)) { print("[fault-bundle] not saved; result unknown\n"); }
}
void result_line(u64 child, bool explicit_wait = false, const fault_bundle::receipt* diagnostic = nullptr,
                 bool terminal_session = false) {
    process_status status{};
    const i64 result = driver::wait_child(child, status, false);
    if (terminal_session && user::shell_terminal::finish_application() != 0) {
        if (user::shell_terminal::recover(nullptr) <= 0) return;
        print("xsh: terminal session failed; service restarted\n");
    }
    if (result < 0) { print("wait: error="); signed_decimal(result); print("\n"); return; }
    report_result(status, explicit_wait, diagnostic);
}
u32 image_named(const char* name) {
    for (u32 id = 1; id < 32; ++id) {
        image_info info{};
        if (syscall(sys_image_info, id, reinterpret_cast<u64>(&info)) < 0) { break; }
        if (equal(name, info.name)) { return id; }
    }
    return 0;
}

// Use the same single-worker admission and Files writer lease as package
// maintenance. Resolve the immutable worker in the boot catalog, never on disk.
void install_startup_payload() {
    const i64 size = syscall(sys_boot_payload);
    if (size == 0) return;
    const u32 worker = image_named("boot_install");
    file::client files;
    if (size < 0 || !worker || !files.init()) {
        print("[files] boot installer unavailable\n");
        return;
    }
    if (!demo_quiet) quiet_boot_demos();
    if (syscall(sys_process_guard, static_cast<u64>(process_guard_action::begin)) != 0) {
        print("[files] boot installer could not acquire admission guard\n");
        return;
    }
    if (!ui::run_boot_installer(worker, static_cast<u64>(size)) || !marker_is_absent() ||
        files.maintenance_release() != 0 ||
        syscall(sys_process_guard, static_cast<u64>(process_guard_action::end)) != 0) {
        persistent_recovery_gate = true;
        print("maintenance: retained; boot installation requires recovery\n");
        return;
    }
    print("[files] boot installer released maintenance session\n");
}

#if XOS_FILES_PRIVATE_CLIENT_PROBE
bool private_storage_grant(u64 child, user::files_private_storage::access rights,
                           user::files_private_storage::grant_reply& offer) {
    namespace storage = user::files_private_storage;
    u32 send = 0, receive = 0;
    storage::grant_request request;
    request.child = child;
    request.rights = rights;
    const auto deadline = storage::exchange_deadline();
    if (deadline < 0 || ipc_handles(send, receive) != 0 ||
        ipc_send(send, &request, sizeof(request)) != 0) {
        return false;
    }
    u8 packet[file::message_size]{};
    do {
        const i64 bytes = ipc_recv(receive, packet, sizeof(packet));
        if (bytes == sizeof(offer)) {
            __builtin_memcpy(static_cast<void*>(&offer), packet, sizeof(offer));
            if (offer.magic == storage::grant_magic && offer.version == storage::protocol_version &&
                offer.child == child && offer.reserved == 0) {
                return offer.status == storage::result::ok;
            }
        } else if (bytes < 0 && bytes != process_error_would_block) {
            return false;
        }
    } while (storage::wait_tick(deadline));
    return false;
}

#if !XOS_PUMPKIN_DURABLE_PROBE
void private_storage_probe(const char* mode) {
    namespace storage = user::files_private_storage;
    const bool read_only = equal(mode, "check");
    if (!read_only && !equal(mode, "seed") && !equal(mode, "partial")) {
        print("pumpkin-store-test: use seed, partial or check\n");
        return;
    }
    constexpr char name[] = "p2_store_probe";
    const auto image = image_named(name);
    pipe_handles pipe{};
    if (image == 0 || syscall(sys_pipe_create, reinterpret_cast<u64>(&pipe)) != 0) {
        print("pumpkin-store-test: launch unavailable\n");
        return;
    }
    const char* arguments[] = {name, mode};
    sdk::spawn_options options{};
    options.stdio[0] = pipe.read_token;
    const i64 child = spawn_image_options(image, 2, arguments, options);
    (void)syscall(sys_pipe_close, pipe.read_token);
    storage::grant_reply reply;
    if (child <= 0 ||
        !private_storage_grant(static_cast<u64>(child),
                               read_only ? storage::access::reader : storage::access::writer, reply) ||
        syscall(sys_pipe_write, pipe.write_token, reinterpret_cast<u64>(&reply), sizeof(reply)) != sizeof(reply)) {
        print("pumpkin-store-test: grant unavailable\n");
    }
    (void)syscall(sys_pipe_close, pipe.write_token);
    if (child > 0) {
        result_line(static_cast<u64>(child));
    }
}
#endif
#endif

i64 delegate_audio_controller(u64 child, void*) {
    return xos::sdk::pio_grant(xos::pio_grant_action::delegate, child,
                               xos::pio_resource_pc_speaker);
}

// audio_service runs without supervisor rights and cannot read the image
// catalog (sys_image_info/sys_image_read are supervisor-only), so publish
// the tone worker image as a regular file the service reads back before
// spawning. No privilege is granted; the 16 KiB bound fails loudly instead
// of spawning from a stale copy (the current image is ~9.5 KiB). The file
// carries no ACL, so the digest published in argv[2] is what lets the
// service refuse a substituted image (issue G-1).
i64 publish_tone_worker(u32 tone, char digest_text[audio::worker_digest_hex_length + 1]) {
    image_info info{};
    i64 result = sdk::syscall(sys_image_info, tone, reinterpret_cast<u64>(&info));
    if (result < 0) return result;
    if (info.size == 0 || info.size > audio::worker_image_limit) return process_error_resources;
    static u8 worker_image[audio::worker_image_limit];
    image_read_request request{0, reinterpret_cast<u64>(worker_image), info.size};
    result = sdk::syscall(sys_image_read, tone, reinterpret_cast<u64>(&request));
    if (result != static_cast<i64>(info.size)) return result < 0 ? result : process_error_invalid;
    // Digest of the exact bytes handed to the service: whatever ends up at
    // worker_image_path must hash to this value or the service refuses it.
    sha256 hash;
    hash.update(worker_image, static_cast<xos::usize>(info.size));
    u8 digest[32];
    hash.finish(digest);
    hex_digest(digest, digest_text);
    file::client files;
    if (!files.init()) return static_cast<i64>(file::status::io);
    // replace() chunks past the single-request payload cap, creates the
    // target when missing, and commits atomically (the plain write() call
    // rejects anything larger than one request as invalid).
    return files.replace(audio::worker_image_path, worker_image, static_cast<u32>(info.size));
}

void start_driver(const driver::profile& spec, u64 instance, bool managed) {
    auto& drivers = driver::owned;
    const bool audio = &spec == &driver::output;
    const bool temporary = !audio && &spec != &driver::stack && &spec != &driver::raw;
    auto& item = audio ? drivers.pcm : temporary ? drivers.probe : drivers.net;
    const auto error = [&](const char* message) {
        print(spec.name); print(": "); print(message); print("\n");
    };
    if (!instance || instance > 65536) {
        if (managed) print("[driver] blocked=invalid_instance\n");
        else error("instance must be 1 + PCI BDF");
        return;
    }
#ifdef XOS_NET_STATIC_INSTANCE
    if (&spec == &driver::stack && instance != XOS_NET_STATIC_INSTANCE) {
        if (managed) print("[driver] blocked=static_instance\n");
        else error("device differs from installed static profile");
        return;
    }
#endif
    driver::refresh_exit(item);
    // Reconcile only a conflicting owner, leaving unrelated completions to wait.
    if (&item != &drivers.net && drivers.net.instance == instance) driver::refresh_exit(drivers.net);
    if (&item != &drivers.pcm && drivers.pcm.instance == instance) driver::refresh_exit(drivers.pcm);
    if (&item != &drivers.probe && drivers.probe.instance == instance) driver::refresh_exit(drivers.probe);
    if (!drivers.begin(item, instance, spec.mode)) {
        if (managed) print(item.active() ? "[driver] blocked=previous_child_unresolved\n" :
                                         "[driver] blocked=reservation\n");
        else error(item.active() ? "owned service already running" : "device reservation unavailable");
        return;
    }
    if (managed && &spec == &driver::stack && !driver::has_stack)
        item.failed("stack_unavailable", device_denied);
    else if (managed && !driver::dma_enabled)
        item.failed("policy", device_denied);
    else if (driver::boot_instance && instance == driver::boot_instance)
        item.failed("bootstrap_reserved", device_denied);
    else
        driver::spawn(item, spec, image_named(spec.image));
    if (managed) {
        if (item.state == driver::phase::starting) driver::check(item);
        driver::describe(item);
    } else if (equal(item.stage, "image")) {
        error(audio ? "service image missing" : "driver image missing");
    } else if (item.state != driver::phase::starting) {
        print(spec.name); print(equal(item.stage, "bootstrap") ? ": bootstrap error=" : ": start error=");
        signed_decimal(item.result); print("\n");
    } else if (temporary) {
        result_line(item.pid);
    } else {
        driver::line receipt{};
        receipt.append("["); receipt.append(spec.name); receipt.append("-start] pid=");
        receipt.number(item.pid); receipt.emit();
    }
}

void stop_driver(driver::slot& item, bool managed) {
    const bool audio = &item == &driver::owned.pcm;
    if (!driver::refresh_exit(item) || !item.can_check()) {
        if (managed) print(item.active() ? "[driver] blocked=unresolved\n" : "[driver] blocked=not_running\n");
        else if (!item.active()) print(audio ? "pcm: no owned service\n" : "net: no owned service\n");
        else print(audio ? "pcm: no controllable service\n" : "net: no controllable service\n");
        return;
    }
    driver::stop(item);
    if (managed) { driver::describe(item); return; }
    if (item.stop_accepted && item.status.pid) {
        if (!audio) report_result(item.status, false, nullptr);
        else if (item.state == driver::phase::exited) print("[pcm-stop] exited\n");
        else { print("pcm: abnormal exit="); signed_decimal(item.status.code); print("\n"); }
        return;
    }
    print(audio ? "pcm: control error=" : "net: stop error=");
    signed_decimal(item.result); print("\n");
}

namespace inventory_ui {
using driver::line;
#ifdef XOS_NET_STATIC_INSTANCE
constexpr u64 network_pin = XOS_NET_STATIC_INSTANCE;
#else
constexpr u64 network_pin = 0;
#endif
#ifdef XOS_DRIVER_AUTOSTART
constexpr const char* policy = XOS_DRIVER_AUTOSTART;
#else
constexpr const char* policy = "off";
#endif

// Cache the summary of a complete boot snapshot for display. Activation always checks a
// complete enumeration and current ownership before starting a service.
driver::inventory last_scan{};
bool scanned = false;

bool raw_policy() { return equal(policy, "raw") || equal(policy, "raw,pcm"); }

void hex(line& row, u32 value, u32 digits) {
    const char* alphabet = "0123456789abcdef";
    while (digits) {
        const char digit[]{alphabet[(value >> (--digits * 4)) & 15], 0};
        row.append(digit);
    }
}

void describe(const device_pci_entry& entry, driver::match kind) {
    line row{};
    row.append("[pci] instance="); row.number(entry.instance);
    row.append(" id="); hex(row, entry.vendor, 4); row.append(":"); hex(row, entry.device, 4);
    row.append(" class="); hex(row, entry.class_code, 2); hex(row, entry.subclass, 2); hex(row, entry.interface, 2);
    row.append(" match=");
    switch (kind) {
    case driver::match::net: row.append("net"); break;
    case driver::match::pcm: row.append("pcm"); break;
    case driver::match::bootstrap: row.append("bootstrap"); break;
    case driver::match::none: row.append("none"); break;
    }
    const auto bdf = static_cast<u32>(entry.instance - 1);
    row.append(" bdf="); hex(row, bdf >> 8, 2); row.append(":"); hex(row, (bdf >> 3) & 31, 2);
    row.append("."); hex(row, bdf & 7, 1);
    row.append(" revision="); hex(row, entry.revision, 2);
    row.emit();
}

void activate(const driver::profile& spec, const driver::candidates& entries, u64 pin) {
    auto& item = &spec == &driver::output ? driver::owned.pcm : driver::owned.net;
    driver::refresh_exit(item);
    const u64 selected = entries.choose(pin);
    const char* action;
    if (item.active()) {
        if (item.state == driver::phase::uncertain) action = "unresolved";
        else action = equal(item.mode, spec.mode) ? "active" : "mode_conflict";
    }
    else if (!entries.count) action = "absent";
    else if (!selected) action = pin ? "pin_missing" : "ambiguous";
    else if (!driver::dma_enabled) action = "dma_denied";
    else if (&spec == &driver::stack && !driver::has_stack) action = "stack_unavailable";
    else {
        const u64 prior = item.attempt;
        start_driver(spec, selected, true);
        action = item.attempt != prior && item.state == driver::phase::ready ? "started" : "failed";
    }
    line row{};
    row.append("[driver-auto] "); row.append(spec.name);
    row.append(" action="); row.append(action);
    row.append(" instance="); row.number(item.active() ? item.instance : selected);
    row.append(" mode="); row.append(item.active() ? item.mode : spec.mode);
    row.emit();
}

void discover(bool scan, bool net, bool pcm, bool raw_mode) {
    driver::inventory snapshot{};
    const u64 pin = raw_mode ? 0 : network_pin;
    const i64 error = driver::enumerate(snapshot, driver::boot_instance, pin, device::pci_boot_entry,
        [scan](const device_pci_entry& entry, driver::match kind) { if (scan) describe(entry, kind); });
    if (error) {
        print("[driver-scan] unavailable result="); signed_decimal(error); print("\n");
        return;
    }
    last_scan = snapshot;
    scanned = true;
    if (scan) {
        line row{};
        row.append("[driver-scan] count="); row.number(snapshot.count);
        row.append(" net="); row.number(snapshot.net.count);
        row.append(" pcm="); row.number(snapshot.pcm.count);
        row.emit();
        return;
    }
    if (net) activate(raw_mode ? driver::raw : driver::stack, snapshot.net, pin);
    if (pcm) activate(driver::output, snapshot.pcm, 0);
}

void autostart() {
    const bool raw_mode = raw_policy();
    const bool net = raw_mode || equal(policy, "net") || equal(policy, "net,pcm");
    const bool pcm = equal(policy, "pcm") || equal(policy, "net,pcm") || equal(policy, "raw,pcm");
#ifdef XOS_NET_STATIC_INSTANCE
    // Existing sealed installations already request this particular NIC.
    if (!net) start_driver(driver::stack, network_pin, false);
#endif
    if (net || pcm) discover(false, net, pcm, raw_mode);
}
} // namespace inventory_ui

void driver_command(u32 argc, char** argv) {
    auto& drivers = driver::owned;
    if (argc == 2 && equal(argv[1], "scan")) {
        inventory_ui::discover(true, false, false, false);
        return;
    }
    if (argc >= 2 && equal(argv[1], "auto")) {
        const bool all = argc == 2;
        const bool net = argc >= 3 && equal(argv[2], "net");
        const bool pcm = argc == 3 && equal(argv[2], "pcm");
        const bool raw_mode = net && argc == 4 && equal(argv[3], "raw");
        if (all || pcm || (net && argc == 3) || raw_mode) {
            inventory_ui::discover(false, all || net, all || pcm, all ? inventory_ui::raw_policy() : raw_mode);
            return;
        }
    }
    if (argc == 2 && equal(argv[1], "list")) {
        driver::describe(drivers.net);
        driver::describe(drivers.pcm);
        driver::line row{};
        row.append(driver::has_stack ? "[driver-config] net=stack,raw" : "[driver-config] net=raw");
        row.append(driver::dma_enabled ? " dma=trusted" : " dma=denied");
        if (driver::boot_instance) { row.append(" bootstrap_pci="); row.number(driver::boot_instance); }
#ifdef XOS_NET_STATIC_INSTANCE
        row.append(" stack_instance="); row.number(XOS_NET_STATIC_INSTANCE);
#endif
        row.append(" autostart="); row.append(inventory_ui::policy);
        if (inventory_ui::scanned) {
            const auto& scan = inventory_ui::last_scan;
            row.append(" presence=boot_snapshot pci_count="); row.number(scan.count);
            row.append(" net_candidates="); row.number(scan.net.count);
            row.append(" pcm_candidates="); row.number(scan.pcm.count);
        } else row.append(" presence=unknown");
        row.emit();
        return;
    }
    if (argc >= 3 && (equal(argv[2], "net") || equal(argv[2], "pcm"))) {
        const bool audio = equal(argv[2], "pcm");
        auto& item = audio ? drivers.pcm : drivers.net;
        if (argc == 3 && equal(argv[1], "show")) {
            driver::check(item);
            driver::describe(item, true);
            return;
        }
        if (argc == 3 && equal(argv[1], "stop")) { stop_driver(item, true); return; }
        if (equal(argv[1], "start") && (argc == 4 || (!audio && argc == 5 && equal(argv[4], "raw")))) {
            start_driver(audio ? driver::output : argc == 5 ? driver::raw : driver::stack,
                         number(argv[3]), true);
            return;
        }
    }
    print("driver list | scan | auto [net [raw]|pcm] | show net|pcm | start net <instance> [raw] | start pcm <instance> | stop net|pcm\n");
}

u64 usable_pid(driver::slot& item) {
    driver::refresh_exit(item);
    return item.can_check() && item.state != driver::phase::uncertain ? item.pid : 0;
}

void pcm_info() {
    const u64 pid = usable_pid(driver::owned.pcm);
    if (!pid) { print("pcm: no owned service\n"); return; }
    const i64 clock = syscall(sys_clock_monotonic);
    if (clock < 0) { print("pcm: clock unavailable\n"); return; }
    pcm::session_client client;
    pcm::snapshot state{};
    i64 result = client.connect(pid);
    if (!result) result = client.status(state, static_cast<u64>(clock) + 3000000000ull);
    client.disconnect();
    if (result) { print("pcm: control error="); signed_decimal(result); print("\n"); return; }
    print("[pcm-info] sessions="); decimal(state.sessions);
    print(" capacity="); decimal(state.session_capacity);
    print(" rate="); decimal(state.rate); print("\n");
}
void play_pcm(const char* milliseconds) {
    const u64 pcm_service_pid = usable_pid(driver::owned.pcm);
    if (!pcm_service_pid) { print("pcm: no owned service\n"); return; }
    char peer[21]{}; u64 value = pcm_service_pid; usize digits = 1;
    for (u64 rest = value; rest >= 10; rest /= 10) ++digits;
    for (usize i = digits; i; value /= 10) peer[--i] = static_cast<char>('0' + value % 10);
    const char* arguments[]{"pcm_probe", peer, milliseconds};
    const i64 child = spawn(image_named("pcm_probe"), 3, arguments);
    if (child < 0) { print("pcm: probe start error="); signed_decimal(child); print("\n"); }
    else result_line(static_cast<u64>(child));
}

void network_control(net2::operation action, u64 peer = 0) {
    const u64 network_service_pid = usable_pid(driver::owned.net);
    if (!network_service_pid) { print("net: no owned service\n"); return; }
    if (action == net2::operation::revoke_peer && !peer) { print("net: invalid peer\n"); return; }
    const i64 now = syscall(sys_clock_monotonic);
    if (now < 0) { print("net: clock unavailable\n"); return; }
    net2::session_client client;
    i64 result = client.connect(network_service_pid);
    net2::resource_snapshot usage{};
    if (!result) {
        const auto deadline = static_cast<u64>(now) + 2'000'000'000ull;
        if (action == net2::operation::information) result = client.query_resources(deadline, usage);
        else {
            net2::message request{}, reply{};
            request.action = action; request.object = peer; request.deadline = deadline;
            result = client.request(request, reply);
        }
    }
    client.close();
    if (result) { print("net: control error="); signed_decimal(result); print("\n"); return; }
    if (action == net2::operation::information) {
        print("[net-info] sessions="); decimal(usage.sessions_used);
        print(" connections="); decimal(usage.connections_used);
        print(" udp_dropped="); decimal(usage.receive_drops); print("\n");
        // Labels, newline and eight 10-digit u32 values fit the 256-byte console write.
        char line[256];
        u32 used = 0;
        const auto append_metric = [&](const char* label, u32 value) {
            while (*label) line[used++] = *label++;
            char digits[10];
            u32 count = 0;
            do { digits[count++] = static_cast<char>('0' + value % 10); value /= 10; } while (value);
            while (count) line[used++] = digits[--count];
        };
        append_metric("[net-resources] sessions_used=", usage.sessions_used);
        append_metric(" session_capacity=", usage.session_capacity);
        append_metric(" application_session_capacity=", usage.application_session_capacity);
        append_metric(" connections_used=", usage.connections_used);
        append_metric(" connection_capacity=", usage.connection_capacity);
        append_metric(" connections_per_session=", usage.per_session_connection_capacity);
        append_metric(" payload_bytes=", usage.payload_capacity_bytes);
        append_metric(" receive_drops=", usage.receive_drops);
        line[used++] = '\n';
        (void)sdk::write(1, line, used);
    } else { print("[net-revoke] pid="); decimal(peer); print(" result=0\n"); }
}
#if defined(XOS_NET_DNS_PROBE) || defined(XOS_NET_STATIC_INSTANCE)
void configure_network_dns(const char* mode) {
    const u64 network_service_pid = usable_pid(driver::owned.net);
    if (!network_service_pid || (!equal(mode, "on") && !equal(mode, "off"))) {
        print("net-dns: use on/off with an owned service\n"); return;
    }
    const i64 now = syscall(sys_clock_monotonic);
    if (now < 0) { print("net-dns: clock unavailable\n"); return; }
    const auto deadline = static_cast<u64>(now) + 2'000'000'000ull;
    net2::session_client client;
    net2::config_snapshot configuration{};
    i64 result = client.connect(network_service_pid);
    if (!result) result = client.configuration(deadline, configuration);
    if (!result) result = client.configure(equal(mode, "on") ? net2::network_mode::static_direct :
                                           net2::network_mode::disabled, configuration.epoch, deadline, configuration);
    client.close();
    if (result) { print("[net-dns-config] error="); signed_decimal(result); print("\n"); return; }
    print("[net-dns-config] epoch="); decimal(configuration.epoch); print("\n");
}
#endif


i64 start_audio_service() {
    const u32 image = image_named("audio_service");
    if (image == 0) return process_error_resources;
    const u32 tone = image_named("audio_tone");
    if (tone == 0) return process_error_resources;
    char worker_digest[audio::worker_digest_hex_length + 1] = {};
    const i64 published = publish_tone_worker(tone, worker_digest);
    if (published != 0) return published;
    // The service runs without supervisor rights and cannot enumerate the
    // image catalog (sys_image_info is supervisor-only); hand it the tone
    // image id as argv[1] and the published worker digest as argv[2]
    // instead of granting privilege.
    char tone_arg[4] = {};
    tone_arg[0] = static_cast<char>('0' + (tone / 10) % 10);
    tone_arg[1] = static_cast<char>('0' + tone % 10);
    const char* arguments[] = {"audio_service", tone_arg, worker_digest};
    spawn_options options{};
    for (u32 i = 0; i < 3; ++i) options.stdio[i] = -2;
    options.delegate_spawn_depth = 2;
    options.prepare_child = delegate_audio_controller;
    const i64 child = xos::sdk::spawn_image_options(image, 3, arguments, options);
    if (child > 0) {
        audio_service_pid = static_cast<u64>(child);
        audio_retry_after_ns = 0;
    }
    return child;
}

i64 ensure_audio_service(bool force = false) {
    if (persistent_recovery_gate) return process_error_busy;
    if (!force && !audio_autostart) return process_error_would_block;
    if (audio_service_pid != 0) {
        process_status status{};
        const i64 waited = syscall(sys_process_wait, audio_service_pid,
                                   reinterpret_cast<u64>(&status), 1);
        if (waited == process_error_would_block) return 0;
        if (waited == 0) audio_service_pid = 0;
        else return waited;
        const i64 now = syscall(sys_clock_monotonic);
        if (now >= 0 && static_cast<u64>(now) <= thread_deadline_infinite - 1000000000ull)
            audio_retry_after_ns = static_cast<u64>(now) + 1000000000ull;
    }
    if (!force && audio_retry_after_ns != 0) {
        const i64 now = syscall(sys_clock_monotonic);
        if (now >= 0 && static_cast<u64>(now) < audio_retry_after_ns) return process_error_would_block;
    }
    const i64 started = start_audio_service();
    if (started < 0) {
        const i64 now = syscall(sys_clock_monotonic);
        if (now >= 0 && static_cast<u64>(now) <= thread_deadline_infinite - 1000000000ull)
            audio_retry_after_ns = static_cast<u64>(now) + 1000000000ull;
    }
    return started < 0 ? started : 0;
}

i64 stop_audio_service() {
    (void)audio_session.close();
    if (audio_service_pid == 0) return 0;
    const u64 child = audio_service_pid;
    process_status status{};
    i64 result = syscall(sys_process_wait, child, reinterpret_cast<u64>(&status), 1);
    if (result == process_error_would_block) {
        const i64 cancelled = syscall(sys_process_cancel, child);
        // The child can exit after the first poll and before cancellation.
        // Reap its completion without blocking if cancellation failed.
        result = syscall(sys_process_wait, child, reinterpret_cast<u64>(&status), cancelled != 0);
        if (cancelled != 0 && result != 0) return cancelled;
    }
    if (result == 0) audio_service_pid = 0;
    return result;
}

void print_audio_state(xos::audio::job_state state) {
    using xos::audio::job_state;
    switch (state) {
    case job_state::none: print("none"); break;
    case job_state::accepted: print("accepted"); break;
    case job_state::playing: print("playing"); break;
    case job_state::completed: print("completed"); break;
    case job_state::cancelled: print("cancelled"); break;
    case job_state::expired: print("expired"); break;
    case job_state::device_lost: print("device_lost"); break;
    }
}

i64 connect_audio_client() {
    if (audio_session.connected()) return 0;
    return audio_session.connect();
}

void submit_audio(const xos::audio::note* notes, u32 count) {
    i64 result = connect_audio_client();
    if (result != 0) {
        print("audio: service unavailable (error="); signed_decimal(result); print(")\n");
        return;
    }
    u64 job = 0;
    result = audio_session.submit(notes, count, job);
    if (result != 0) {
        print("audio: request rejected (error="); signed_decimal(result); print(")\n");
        return;
    }
    print("audio: accepted job="); decimal(job); print("\n");
}

bool parse_melody(const char* data, u32 length, xos::audio::note* output, u32& count) {
    count = 0;
    u32 position = 0;
    while (position < length) {
        if (count == xos::audio::max_notes) return false;
        auto parse_unsigned = [&](u32& value) {
            const u32 start = position;
            value = 0;
            while (position < length && data[position] >= '0' && data[position] <= '9') {
                const u32 digit = static_cast<u32>(data[position++] - '0');
                if (value > (0xffffffffu - digit) / 10) return false;
                value = value * 10 + digit;
            }
            return position != start;
        };
        xos::audio::note item{};
        if (!parse_unsigned(item.frequency_hz)) return false;
        if (position >= length || (data[position] != ' ' && data[position] != '\t')) return false;
        while (position < length && (data[position] == ' ' || data[position] == '\t')) ++position;
        if (!parse_unsigned(item.duration_ms)) return false;
        while (position < length && (data[position] == ' ' || data[position] == '\t')) ++position;
        if (position < length && data[position] == '\r') ++position;
        if (position < length && data[position] != '\n') return false;
        if (position < length) ++position;
        output[count++] = item;
    }
    return xos::audio::validate_sequence(output, count) == 0;
}

void audio_job_command(u32 argc, char** argv) {
    using namespace xos::audio;
    if (argc == 2 && equal(argv[1], "close")) {
        const i64 result = audio_session.close();
        print(result == 0 ? "audio: session closed\n" : "audio: close error=");
        if (result != 0) { signed_decimal(result); print("\n"); }
        return;
    }
    if (argc == 3 && (equal(argv[1], "status") || equal(argv[1], "cancel"))) {
        const u64 job = number(argv[2]);
        if (job == 0) { print("Usage: audio status|cancel <job>\n"); return; }
        i64 result = connect_audio_client();
        response reply{};
        if (result == 0) result = equal(argv[1], "status")
            ? audio_session.status(job, reply) : audio_session.cancel(job, reply);
        if (result != 0) {
            print("audio: result unknown or unavailable (error="); signed_decimal(result); print(")\n");
            return;
        }
        print("audio: job="); decimal(job); print(" state=");
        print_audio_state(static_cast<job_state>(reply.state));
        print(" notes="); decimal(reply.completed_notes); print("\n");
        return;
    }
    print("Usage: audio status|cancel <job> | audio close|stop|start|restart\n");
}

void melody_command(const char* path) {
    char contents[2048]{};
    u32 length = 0;
    file::client files;
    if (!files.init()) { print("melody: files service unavailable\n"); return; }
    const i64 loaded = files.read_all(path, contents, sizeof(contents), length);
    if (loaded != 0) { print("melody: cannot read file (error="); signed_decimal(loaded); print(")\n"); return; }
    xos::audio::note notes[xos::audio::max_notes]{};
    u32 count = 0;
    if (!parse_melody(contents, length, notes, count)) {
        print("melody: invalid sequence\n"); return;
    }
    submit_audio(notes, count);
}
void image_list() {
    for (u32 id = 1; id < 32; ++id) {
        image_info info{};
        if (syscall(sys_image_info, id, reinterpret_cast<u64>(&info)) < 0) { break; }
        print("image="); print(info.name); print(" bytes="); decimal(info.size); print("\n");
    }
}
const char* const kChildPath[] = {"PATH=/usr/bin:/bin:/", nullptr};
const char* const kMaintenancePath[] = {"PATH=/usr/bin:/bin:/", "XYP_RECOVERY_ABI=1", "XYP_RECOVERY_PARENS=1", nullptr};

const char* candidate_description(execution::candidate_kind kind) {
    switch (kind) {
    case execution::candidate_kind::missing: return "not found";
    case execution::candidate_kind::directory: return "is a directory";
    case execution::candidate_kind::not_executable: return "not executable";
    case execution::candidate_kind::incompatible: return "incompatible target or format";
    case execution::candidate_kind::unreadable: return "cannot read program";
    case execution::candidate_kind::executable: return "executable";
    }
    return "unavailable";
}
void candidate_error(const char* name, const execution::candidate& candidate) {
    if (verbose_trace && candidate.format_error != elf::error::none) {
        print("elf: rejected reason="); print(elf::error_name(candidate.format_error)); print("\n");
    }
    print("xsh: "); print(candidate.path[0] ? candidate.path : name); print(": ");
    print(candidate_description(candidate.kind));
    if (verbose_trace) {
        print(" (format="); print(elf::error_name(candidate.format_error));
        print(", error="); signed_decimal(candidate.error); print(")");
    }
    print("\n");
}
const char* launch_stage_name(execution::launch_stage stage) {
    switch (stage) {
    case execution::launch_stage::open: return "open file";
    case execution::launch_stage::inspect: return "validate executable";
    case execution::launch_stage::prepare: return "prepare arguments and handles";
    case execution::launch_stage::create: return "create process";
    case execution::launch_stage::map: return "load process image";
    case execution::launch_stage::start: return "start process";
    case execution::launch_stage::file_setup: return "prepare file references";
    case execution::launch_stage::none: return "launch program";
    }
    return "launch program";
}
bool builtin_named(const char* name) {
    const char* const names[] = {"help", "trace", "type", "ps", "kill", "images", "exec", "spawn",
        "wait", "stats", "ipc-info", "primtest", "elftest", "ls", "cat", "stat", "rm", "edit", "filetest",
        "sync", "app-files", "files-resources", "files-recover", "exec-file", "exec-driver", "exd", "spawn-file", "spawn-command", "mkdir", "mv", "demo",
        "maint-run", "maint-recover", "maint-recover-boot", "maint-status", "diag", "tty-run",
        "tone", "melody", "audio", "display-start", "interactium-start", "interactium-run", "interactium-session",
        "interactium-resources",
        "driver", "pcm-start", "pcm-stop", "pcm-info", "pcm-play",
        "net-start", "net-stop", "net-probe", "net-info", "net-revoke"};
    for (const auto* item : names) { if (equal(name, item)) { return true; } }
    return false;
}
// SL2 authority modes for launch_file:
//  spawn_depth: legacy grant(1)/delegate(>1) — kept for exec-driver compat.
//  inherit_create: copy caller's can_create onto the child (common contract).
//  Ordinary bare commands, spawn-command and tty-run use inherit_create; exec-file uses neither;
//  exec-driver keeps the historical grant.
namespace {
struct launch_prepare_ctx {
    bool terminal;
};
xos::i64 launch_prepare_child(xos::u64 child, void* context) {
    const i64 auth = syscall(sys_process_authority, child,
                             static_cast<u64>(process_authority_mode::copy_from_caller));
    if (auth != 0) { return auth; }
    auto* ctx = static_cast<launch_prepare_ctx*>(context);
    if (ctx != nullptr && ctx->terminal) {
        return user::shell_terminal::prepare_application(child, nullptr);
    }
    return 0;
}
}  // namespace

void launch_file(const char* name, u32 argc, char** argv, u32 spawn_depth, bool background, bool diagnosed = false,
                 bool terminal_session = false, bool inherit_create = false, u32 desktop_mode = 0) {
    if (desktop_mode && !desktop_control.live()) { print("xsh: no controlled Interactium session\n"); return; }
    const auto candidate = execution::resolve(name, "/usr/bin:/bin:/");
    if (candidate.kind != execution::candidate_kind::executable) {
        candidate_error(name, candidate); return;
    }
    if (!terminal_session && user::shell_terminal::active()) {
        print("xsh: terminal session active; use tty-run for compatible programs\n"); return;
    }
#if XOS_QUIET_DEMOS_ON_LAUNCH
    if (!demo_keep && !demo_quiet) { quiet_boot_demos(); }
#endif
    if (terminal_session && !user::shell_terminal::active()) {
        if (!demo_keep && !demo_quiet) {
            for (u64 demo = 1; demo <= 4; ++demo) (void)syscall(10, demo);
            demo_quiet = true;
        }
        print("xsh: starting terminal service\n");
        if (user::shell_terminal::start(nullptr) <= 0 &&
            user::shell_terminal::recover(nullptr) <= 0) return;
    }
    spawn_options options{};
    fault_bundle::receipt diagnostic_receipt{};
    options.grant_spawn = spawn_depth == 1;
    options.delegate_spawn_depth = spawn_depth > 1 ? spawn_depth : 0;
    const char* environment[] = {kChildPath[0], "TERM=xterm",
        "TERMINFO=/usr/share/terminfo", "TERMINFO_DIRS=/usr/share/terminfo:/usr/local/share/terminfo", "LINES=24", "COLUMNS=80", nullptr};
    options.environment = environment;
    options.environment_count = terminal_session ? 6 : 1;
#ifdef XOS_NET_STATIC_INSTANCE
    char network_binding[sizeof(net2::service_pid_variable) + 21]{};
    const u64 network_service_pid = usable_pid(driver::owned.net);
    if (network_service_pid && equal(driver::owned.net.mode, "stack")) {
        constexpr usize prefix = sizeof(net2::service_pid_variable);
        memcpy(network_binding, net2::service_pid_variable, prefix - 1);
        network_binding[prefix - 1] = '=';
        usize digits = 1;
        for (u64 remaining = network_service_pid; remaining >= 10; remaining /= 10) ++digits;
        u64 remaining = network_service_pid;
        for (usize cursor = prefix + digits; cursor > prefix; remaining /= 10)
            network_binding[--cursor] = static_cast<char>('0' + remaining % 10);
        environment[options.environment_count++] = network_binding;
    }
#endif
    launch_prepare_ctx prepare_ctx{terminal_session};
    if (terminal_session) {
        for (u32 fd = 0; fd < 3; ++fd) options.stdio[fd] = -2;
        options.terminal_send_handle = user::shell_terminal::application_send_handle();
    }
    if (inherit_create || terminal_session) {
        options.prepare_child = launch_prepare_child;
        options.prepare_context = &prepare_ctx;
    }
    application_budget::launch root_budget;
    root_budget.install(options);
    interactium::desktop_launch desktop_admission{desktop_control};
    desktop_admission.launcher = desktop_mode == 2;
    if (desktop_mode) desktop_admission.install(options);
    execution::launch_diagnostic diagnostic{};
    const i64 child = diagnosed
        ? execution::spawn_file_diagnosed_receipt(candidate.path, argc, argv, options, diagnostic, diagnostic_receipt)
        : execution::spawn_file_diagnosed(candidate.path, argc, argv, options, diagnostic);
    if (desktop_mode) desktop_admission.finish(child);
    if (child < 0) {
        if (terminal_session && *options.terminal_send_handle != 0 &&
            user::shell_terminal::finish_application() != 0)
            (void)user::shell_terminal::recover(nullptr);
        else if (terminal_session && !user::shell_terminal::active())
            (void)user::shell_terminal::recover(nullptr);
        print("xsh: cannot "); print(launch_stage_name(diagnostic.stage)); print(": "); print(candidate.path);
        print(" (error="); signed_decimal(child); print(")\n");
        return;
    }
    if (verbose_trace && !terminal_session) {
        report_started(static_cast<u64>(child), " file=", candidate.path);
    } else if (background) {
        report_started(static_cast<u64>(child), "", "", false);
    }
    if (!background) { result_line(static_cast<u64>(child), false, diagnosed ? &diagnostic_receipt : nullptr,
                                   terminal_session); }
    if (!background && desktop_mode == 2) (void)desktop_control.detach_launcher();
    else if (!background && desktop_mode == 1)
        (void)desktop_control.revoke(static_cast<u64>(child), desktop_admission.generation);
}
// Explicit supervisor entry; filenames do not confer maintenance authority.
bool maintenance_run(u32 argc, char** argv, bool recovering, bool boot_image = false) {
    process_guard_info gate{};
    if (syscall(sys_process_guard, static_cast<u64>(process_guard_action::query),
                reinterpret_cast<u64>(&gate)) != 0) { print("maintenance: unavailable\n"); return false; }
    file::client files;
    if (!files.init()) { print("maintenance: files unavailable\n"); return false; }
    i64 result;
    if (recovering) {
        if (gate.owner_pid == 0 && persistent_recovery_gate) {
            result = syscall(sys_process_guard, static_cast<u64>(process_guard_action::begin));
        } else {
            if (gate.owner_pid != pid()) { print("maintenance: no retained session\n"); return false; }
            // Releasing only the file lease leaves the kernel admission barrier up.
            result = files.maintenance_release();
            if (result == 0) { result = syscall(sys_process_guard, static_cast<u64>(process_guard_action::rearm)); }
        }
    } else {
        result = syscall(sys_process_guard, static_cast<u64>(process_guard_action::begin));
    }
    if (result != 0) {
        print("maintenance: busy or denied error="); signed_decimal(result); print("\n"); return false;
    }
    i64 child = -1;
    if (boot_image) {
        const u32 image = image_named("xypm_recover");
        const char* arguments[] = {"xypm_recover"};
        if (image != 0) { child = spawn(image, 1, arguments); }
    } else {
        const auto candidate = execution::resolve(argv[0], "/usr/bin:/bin:/");
        execution::launch_diagnostic diagnostic{};
        spawn_options options{};
        const bool has_recovery_image = image_named("xypm_recover") != 0;
        options.environment = has_recovery_image ? kMaintenancePath : kChildPath;
        options.environment_count = has_recovery_image ? 3 : 1;
        if (candidate.kind == execution::candidate_kind::executable) {
            child = execution::spawn_file_diagnosed(candidate.path, argc, argv, options, diagnostic);
        }
    }
    process_status outcome{};
    const bool completed = child > 0 && wait(static_cast<u64>(child), outcome) == 0;
    const bool success = completed && outcome.outcome == process_outcome::exited && outcome.code == 0;
    if (!success && (child > 0 || recovering)) {
        print("maintenance: retained; run maint-recover with a recovery tool\n"); return false;
    }
    if (!marker_is_absent()) {
        persistent_recovery_gate = true;
        // A committed transaction is finalized by the immutable recovery image,
        // not by reopening the possibly replaced on-disk xypm executable.
        if (!recovering && success) {
            result = files.maintenance_release();
            if (result == 0) { result = syscall(sys_process_guard, static_cast<u64>(process_guard_action::rearm)); }
            const u32 image = image_named("xypm_recover");
            const char* arguments[] = {"xypm_recover"};
            const i64 recovery_child = result == 0 && image != 0 ? spawn(image, 1, arguments) : -1;
            process_status recovery_outcome{};
            const bool cleaned = recovery_child > 0 && wait(static_cast<u64>(recovery_child), recovery_outcome) == 0 &&
                recovery_outcome.outcome == process_outcome::exited && recovery_outcome.code == 0;
            if (!cleaned) { print("maintenance: retained; automatic recovery failed\n"); return false; }
        }
        if (!marker_is_absent()) { print("maintenance: retained; persistent recovery is required\n"); return false; }
    }
    result = files.maintenance_release();
    if (result == 0) { result = syscall(sys_process_guard, static_cast<u64>(process_guard_action::end)); }
    if (result != 0) {
        print("maintenance: retained; cleanup error="); signed_decimal(result); print("\n");
        return false;
    }
    persistent_recovery_gate = false;
    if (child > 0) { print("maintenance: completed\n"); }
    else { print("maintenance: program unavailable; session closed\n"); }
    return success;
}
#if XOS_XYPM_GHCR_CATALOG
void decimal_argument(u64 value, char (&output)[21]) {
    usize length = 1;
    for (u64 remaining = value; remaining >= 10; remaining /= 10) ++length;
    output[length] = '\0';
    do { output[--length] = static_cast<char>('0' + value % 10); value /= 10; } while (length);
}

void install_public_package(const char* name) {
    using namespace xypm_ghcr_catalog;
    const entry* package = nullptr;
    for (const auto& candidate : packages) {
        if (equal(candidate.name, name)) { package = &candidate; break; }
    }
    if (!package) { print("xypm: package name is absent from the configured catalog\n"); return; }
    if (!package->xpk[0]) { print("xypm: catalog entry is not immutable\n"); return; }
    quiet_boot_demos();
    start_driver(driver::stack, XOS_NET_STATIC_INSTANCE, false);
    driver::check(driver::owned.net);
    const u64 network_service_pid = driver::owned.net.state == driver::phase::ready &&
        equal(driver::owned.net.mode, "stack") ? driver::owned.net.pid : 0;
    if (!network_service_pid) { print("xypm: network unavailable\n"); return; }
    const i64 stamp = syscall(sys_clock_monotonic);
    if (stamp < 0) { print("xypm: monotonic clock unavailable\n"); return; }
    char service[21], nonce[21], directory[48] = "/.xypm-", payload[64];
    decimal_argument(network_service_pid, service);
    decimal_argument(static_cast<u64>(stamp), nonce);
    usize offset = sizeof("/.xypm-") - 1;
    for (usize i = 0; nonce[i]; ++i) directory[offset++] = nonce[i];
    directory[offset] = '\0';
    for (usize i = 0; i < offset; ++i) payload[i] = directory[i];
    constexpr char suffix[] = "/package.xpk";
    for (usize i = 0; i < sizeof suffix; ++i) payload[offset + i] = suffix[i];
    constexpr char installer[] = "/usr/bin/xypm";
    const char* fetch[] = {installer, "ghcr-fetch", service, registry_ip, blob_ip,
                           "/etc/xypm-ca.bin", ca_generation, ca_sha256,
                           package->repository, package->manifest, directory};
    execution::launch_diagnostic diagnostic{};
    spawn_options options{};
    options.environment = kChildPath;
    options.environment_count = 1;
    const auto child = execution::spawn_file_diagnosed(installer, 11, fetch, options, diagnostic);
    process_status outcome{};
    const bool fetched = child > 0 && wait(static_cast<u64>(child), outcome) == 0 &&
                         outcome.outcome == process_outcome::exited && outcome.code == 0;
    if (!fetched) {
        print("xypm: verified download failed\n");
        return;
    }
    stop_driver(driver::owned.net, false);
    const bool audio_was_running = audio_service_pid != 0;
    const auto audio_stopped = stop_audio_service();
    bool installed = false;
    if (driver::owned.net.state == driver::phase::exited && driver::owned.net.stop_accepted && audio_stopped == 0) {
        char action[] = "ensure", sha_option[] = "--sha256";
        char* install[] = {const_cast<char*>(installer), action, payload, sha_option,
                           const_cast<char*>(package->xpk)};
        installed = maintenance_run(5, install, false);
    }
    process_guard_info gate{};
    if (syscall(sys_process_guard, static_cast<u64>(process_guard_action::query),
                reinterpret_cast<u64>(&gate)) == 0 && gate.owner_pid == 0) {
        file::client files;
        if (files.init()) {
            (void)files.remove(payload);
            (void)files.remove_directory(directory);
        }
        if (audio_was_running) (void)start_audio_service();
    }
    if (installed) { print("xypm: installed "); print(name); print("\n"); }
    else { print("xypm: installation failed\n"); }
}
#endif
void show_stats() {
    const auto state = stats();
    print("[resources] free="); decimal(state.free_pages);
    print(" tasks="); decimal(state.tasks); print(" completions="); decimal(state.completions); print("\n");
}
void show_ipc_resources() {
    ipc_v1_resource_snapshot snapshot{};
    const auto result = ipc_v1::query_resource_snapshot(snapshot);
    if (result != 0) {
        print("[ipc-resources] unavailable error="); signed_decimal(result); print("\n");
        return;
    }
    const auto pool = [](const char* label, ipc_v1_resource_snapshot::occupancy count) {
        print(label); decimal(count.used); print("/"); decimal(count.capacity);
    };
    print("[ipc-resources] at_ns="); decimal(snapshot.sampled_at_ns);
    pool(" endpoints=", snapshot.endpoints);
    pool(" notifications=", snapshot.notifications);
    pool(" wait_sets=", snapshot.wait_sets);
    pool(" grants=", snapshot.grants);
    pool(" mappings=", snapshot.grant_mappings);
    pool(" calls=", snapshot.pending_calls); print("\n");
    print("[ipc-resources-detail] queued="); decimal(snapshot.queued_calls);
    print(" delivered="); decimal(snapshot.delivered_calls);
    print(" backing_pages="); decimal(snapshot.grant_backing_pages);
    print(" mapped_pages="); decimal(snapshot.mapped_pages); print("\n");
}
void primitive_check() {
    const auto before = stats();
    bool ok = true;
    // Always run cleanup checks, including after an earlier assertion failed.
    const auto check = [&ok](bool passed) { if (!passed) ok = false; };
    u64 previous = 0;
    for (u32 i = 0; i < 12; ++i) {
        const i64 child = syscall(sys_process_create, 7);
        if (child <= 0 || static_cast<u64>(child) <= previous) { ok = false; break; }
        previous = static_cast<u64>(child);
        process_page invalid{0x100000, 0, 0, map_read | map_write};
        check(syscall(sys_process_map, previous, reinterpret_cast<u64>(&invalid)) < 0);
        invalid = {process_user_begin, 0, 0, map_read | map_write | map_execute};
        check(syscall(sys_process_map, previous, reinterpret_cast<u64>(&invalid)) < 0);
        invalid = {process_user_begin, 0x100000, 8, map_read};
        check(syscall(sys_process_map, previous, reinterpret_cast<u64>(&invalid)) < 0);
        process_page valid{process_user_begin, 0, 0, map_read | map_execute};
        check(syscall(sys_process_map, previous, reinterpret_cast<u64>(&valid)) == 0);
        check(syscall(sys_process_map, previous, reinterpret_cast<u64>(&valid)) < 0);
        process_entry bad_entry{process_user_begin, process_user_end - 16, process_user_end - 4096};
        check(syscall(sys_process_start, previous, reinterpret_cast<u64>(&bad_entry)) < 0);
        check(syscall(sys_process_abort, previous) == 0);
        check(syscall(sys_process_abort, previous) < 0);
    }
    u64 handles[XOS_PROCESS_CAPACITY]{};
    u32 count = 0;
    for (; count < XOS_PROCESS_CAPACITY; ++count) {
        const i64 created = syscall(sys_process_create, 7);
        if (created < 0) { check(created == process_error_resources); break; }
        handles[count] = static_cast<u64>(created);
    }
    check(count != 0 && count < XOS_PROCESS_CAPACITY);
    for (u32 i = 0; i < count; ++i) {
        check(syscall(sys_process_abort, handles[i]) == 0);
    }
    const i64 capped = syscall(sys_process_create, 7);
    const u64 pressure_started = ticks();
    u32 pressure_pages = 0;
    if (capped <= 0) { ok = false; }
    else {
        for (u32 i = 0; i < process_max_pages; ++i) {
            process_page page{process_user_begin + u64{i} * 4096, 0, 0, map_read | map_write};
            const i64 mapped = syscall(sys_process_map, static_cast<u64>(capped), reinterpret_cast<u64>(&page));
            if (mapped != 0) { ok = false; break; }
            ++pressure_pages;
        }
        process_page overflow{process_user_begin + process_max_pages * 4096, 0, 0, map_read | map_write};
        check(syscall(sys_process_map, static_cast<u64>(capped), reinterpret_cast<u64>(&overflow)) == process_error_resources);
        check(syscall(sys_process_abort, static_cast<u64>(capped)) == 0);
    }
    print("[primitive] page_pressure="); decimal(pressure_pages);
    print(" ticks="); decimal(ticks() - pressure_started); print("\n");
    const auto after = stats();
    check(before.free_pages == after.free_pages && before.tasks == after.tasks &&
         before.completions == after.completions);
    print(ok ? "[primitive] bounds=w_x=source=duplicate=entry=stale=capacity checked rollback=stable\n"
             : "[primitive] FAILED\n");
}

void execute(u32 argc, char** argv) {
    if (argc == 0) { return; }
    if (persistent_recovery_gate && !equal(argv[0], "help") && !equal(argv[0], "trace") &&
        !equal(argv[0], "ps") && !equal(argv[0], "kill") && !equal(argv[0], "stats") &&
        !equal(argv[0], "ls") && !equal(argv[0], "cat") && !equal(argv[0], "stat") &&
        !equal(argv[0], "files-resources") && !equal(argv[0], "files-recover") &&
        !equal(argv[0], "app-files") &&
        !equal(argv[0], "maint-status") && !equal(argv[0], "maint-recover") &&
        !equal(argv[0], "maint-recover-boot")) {
        print("maintenance: persistent recovery required; command blocked\n"); return;
    }
#if XOS_XYPM_GHCR_CATALOG
    if (argc == 3 && equal(argv[0], "xypm") && equal(argv[1], "--install")) {
        install_public_package(argv[2]);
        return;
    }
#endif
#if XOS_FILES_PRIVATE_CLIENT_PROBE
#if XOS_PUMPKIN_DURABLE_PROBE
    if (argc == 2 && equal(argv[0], "pumpkin-durable-test")) {
        user::pumpkin::durable_probe::run(image_named("pumpkin_durable"), private_storage_grant, argv[1]);
        return;
    }
#else
    if (argc == 2 && equal(argv[0], "pumpkin-store-test")) {
        private_storage_probe(argv[1]);
        return;
    }
#endif
#endif
    if (equal(argv[0], "help")) {
        print("Files     ls [path] | cat/stat/rm/edit <file> | mkdir <path> | mv <old> <new> | sync\n"
              "Programs  <command> [args] | exd <command> [args] | type <command>\n"
              "          exec-file | exec-driver (exd) | spawn-file | exec | spawn | wait\n"
              "          spawn-command <command> [args] starts an ordinary command in background\n"
              "          tty-run <terminal-compatible program> [args]\n"
              "Observe   files-resources\n"
              "Maintain  maint-run <program> [args] | maint-recover <program> [args] | maint-recover-boot | maint-status\n"
              "Shell     dash -i starts dash; exit inside dash returns here\n"
              "Audio     tone <Hz> <ms> | melody <file> | audio status|cancel <job> | audio close\n"
              "          audio start|restart manages the user-mode audio service\n"
              "Drivers   driver list | scan | auto [net [raw]|pcm] | show net|pcm | start net <instance> [raw] | start pcm <instance> | stop net|pcm\n"
              "PCM       pcm-start <instance> | pcm-stop | pcm-info | pcm-play [ms]\n"
              "Network   net-start <instance> [raw] | net-stop | net-probe <instance>\n"
              "          net-info | net-revoke <pid>\n"
#if XOS_DESKTOP_BOOT
              "Desktop   desktop starts the installed graphical session\n"
#endif
              "Display   display-start | interactium-start [existing-display]\n"
              "GUI       interactium-run [--background] APP | interactium-session APP | interactium-resources\n"
              "          exec gfxdemo [check|fault|hold|stop]\n"
              "Debug     diag <program> [args] | trace on/off | ps | kill <pid> | stats | ipc-info | images | primtest | elftest | filetest\n"
              "Search    /usr/bin:/bin:/; paths containing '/' are used directly\n");
    } else if (equal(argv[0], "trace")) {
        if (argc == 1) { print(verbose_trace ? "xsh: trace on\n" : "xsh: trace off\n"); }
        else if (argc == 2 && (equal(argv[1], "on") || equal(argv[1], "off"))) {
            const bool enabled = equal(argv[1], "on");
            const auto result = syscall(sys_debug_trace, enabled ? 1 : 0);
            if (result < 0) { print("xsh: cannot change trace (error="); signed_decimal(result); print(")\n"); }
            else { verbose_trace = enabled; print(enabled ? "xsh: trace on\n" : "xsh: trace off\n"); }
        } else { print("Usage: trace [on|off]\n"); }
    } else if (equal(argv[0], "type")) {
        if (argc != 2) { print("Usage: type <command>\n"); }
        else if (equal(argv[1], "exd")) { print("exd: alias for exec-driver\n"); }
        else if (builtin_named(argv[1])) { print(argv[1]); print(": Xsh builtin\n"); }
        else {
            const auto candidate = execution::resolve(argv[1], "/usr/bin:/bin:/");
            if (candidate.kind == execution::candidate_kind::executable) {
                print(argv[1]); print(" -> "); print(candidate.path); print("\n");
            } else { candidate_error(argv[1], candidate); }
        }
    } else if (equal(argv[0], "ps") && argc == 1) {
        static char buffer[128 * XOS_PROCESS_CAPACITY];
        const i64 count = syscall(9, reinterpret_cast<u64>(buffer), sizeof(buffer));
        if (count < 0) { print("ps: error="); signed_decimal(count); print("\n"); return; }
        for (i64 offset = 0; count > 0 && offset < count;) {
            const i64 chunk = count - offset > 256 ? 256 : count - offset;
            (void)xos::sdk::write(1, buffer + offset, static_cast<u64>(chunk)); offset += chunk;
        }
    } else if (equal(argv[0], "kill") && argc == 2) {
        print(syscall(10, number(argv[1])) == 0 ? "kill: accepted\n" : "kill: invalid pid\n");
    } else if (equal(argv[0], "images") && argc == 1) {
        image_list();
    } else if (equal(argv[0], "driver")) {
        driver_command(argc, argv);
    } else if (equal(argv[0], "pcm-start") && argc == 2) {
        start_driver(driver::output, number(argv[1]), false);
    } else if (equal(argv[0], "pcm-stop") && argc == 1) {
        stop_driver(driver::owned.pcm, false);
    } else if (equal(argv[0], "pcm-info") && argc == 1) {
        pcm_info();
    } else if (equal(argv[0], "pcm-play") && (argc == 1 || argc == 2)) {
        play_pcm(argc == 2 ? argv[1] : "400");
    } else if ((equal(argv[0], "net-start") || equal(argv[0], "net-probe")) &&
               (argc == 2 || (argc == 3 && equal(argv[0], "net-start") && equal(argv[2], "raw")))) {
        start_driver(equal(argv[0], "net-probe") ? driver::probe : argc == 3 ? driver::raw : driver::stack,
                     number(argv[1]), false);
#ifdef XOS_NET_DNS_PROBE
    } else if (equal(argv[0], "net-dns-probe") && argc == 2) {
        start_driver(driver::dns_probe, number(argv[1]), false);
#endif
#if defined(XOS_NET_DNS_PROBE) || defined(XOS_NET_STATIC_INSTANCE)
    } else if (equal(argv[0], "net-dns-configure") && argc == 2) {
        configure_network_dns(argv[1]);
#endif
    } else if (equal(argv[0], "net-stop") && argc == 1) {
        stop_driver(driver::owned.net, false);
    } else if (equal(argv[0], "net-info") && argc == 1) {
        network_control(net2::operation::information);
    } else if (equal(argv[0], "net-revoke") && argc == 2) {
        network_control(net2::operation::revoke_peer, number(argv[1]));
    } else if (equal(argv[0], "display-start") && (argc==1 || (argc==2 &&
               (equal(argv[1],"fault") || equal(argv[1],"fault-present"))))) {
        const char* args[]={"display",argc==2?argv[1]:"normal"};
        const i64 child=spawn(image_named("display"),2,args);
        const i64 granted=child>0?display_control(display_action::grant_service,static_cast<u64>(child)):child;
        display_started(child,granted);
        if(child>0 && granted!=0){(void)syscall(10,static_cast<u64>(child));result_line(static_cast<u64>(child));}
#if XOS_DESKTOP_BOOT
    } else if (equal(argv[0], "desktop") && argc == 1) {
        if (!desktop_control.live()) {
            char service[] = "interactium-start";
            char* start[] = {service};
            execute(1, start);
        }
        if (desktop_control.live()) {
            char program[] = "/usr/bin/mobius-session.elf";
            char mode[] = "--mu1";
            char* session[] = {program, mode};
            launch_file(program, 2, session, 1, false, false, false, false, 2);
        }
        print("Xsh: type desktop to open a new session.\n");
#endif
    } else if (equal(argv[0], "interactium-start") && (argc == 1 ||
               (argc == 2 && equal(argv[1], "existing-display")))) {
        if (desktop_control.live()) { print("interactium: session already active\n"); return; }
        desktop_control.close();
        i64 display_pid = 0;
        if (argc == 1) {
            const char* display_args[]={"display","normal"};
            display_pid=spawn(image_named("display"),2,display_args);
            const i64 granted=display_pid>0?display_control(display_action::grant_service,
                                                              static_cast<u64>(display_pid)):display_pid;
            display_started(display_pid,granted);
            if (display_pid <= 0 || granted != 0) {
                if (display_pid > 0) { (void)syscall(10,static_cast<u64>(display_pid)); result_line(static_cast<u64>(display_pid)); }
                return;
            }
        }
        const char* args[]={"interactiumd"};
        spawn_options options{};
        options.prepare_child = interactium::desktop_controller::prepare_service;
        options.prepare_context = &desktop_control;
        const i64 child=spawn_image_options(image_named("interactiumd"),1,args,options);
        print("[interactium-start] pid=");signed_decimal(child);print(" display=");
        signed_decimal(display_pid);print("\n");
        const auto ready = desktop_control.await_service(child);
        if (ready != 0) {
            print("interactium: control startup failed error="); signed_decimal(ready); print("\n");
            if (child > 0) { (void)syscall(10, static_cast<u64>(child)); result_line(static_cast<u64>(child)); }
            if (display_pid > 0) { (void)syscall(10, static_cast<u64>(display_pid)); result_line(static_cast<u64>(display_pid)); }
        }
    } else if (equal(argv[0], "interactium-resources") && argc == 1) {
        interactium::control_wire::resource_response snapshot{};
        const auto status = desktop_control.query_resources(snapshot);
        if (status != 0) {
            print("[mobius-resources] unavailable error="); signed_decimal(status); print("\n");
            return;
        }
        const auto pool = [](const char* label, interactium::control_wire::resource_count count) {
            print(label); decimal(count.used); print("/"); decimal(count.capacity);
        };
        print("[mobius-resources] sampled_at_ns="); decimal(snapshot.sampled_at_ns);
        pool(" grants=", snapshot.grants);
        pool(" attached=", snapshot.attached_grants);
        pool(" sessions=", snapshot.sessions);
        pool(" windows=", snapshot.windows);
        pool(" drawables=", snapshot.drawables);
        pool(" pending_inputs=", snapshot.pending_inputs);
        print("\n");
    } else if ((equal(argv[0], "interactium-run") || equal(argv[0], "interactium-session")) && argc >= 2) {
        const bool launcher = equal(argv[0], "interactium-session");
        const bool background = !launcher && argc >= 3 && equal(argv[1], "--background");
        const u32 first = background ? 2 : 1;
        if (!desktop_control.live()) { print("xsh: no controlled Interactium session\n"); return; }
        const u32 image = image_named(argv[first]);
        if (image != 0 && !launcher && user::shell_terminal::active()) {
            print("xsh: legacy image unavailable in terminal session\n"); return;
        }
        if (image == 0 || launcher) {
            launch_file(argv[first], argc - first, argv + first, launcher ? 1 : 0,
                        background, false, false, false, launcher ? 2 : 1);
        } else {
            spawn_options options{};
            application_budget::launch root_budget;
            root_budget.install(options);
            interactium::desktop_launch admission{desktop_control};
            admission.install(options);
            const i64 child = spawn_image_options(image, argc - first, argv + first, options);
            admission.finish(child);
            if (child < 0) { print("interactium: launch error="); signed_decimal(child); print("\n"); return; }
            if (background || verbose_trace) report_started(static_cast<u64>(child));
            if (!background) {
                result_line(static_cast<u64>(child));
                (void)desktop_control.revoke(static_cast<u64>(child), admission.generation);
            }
        }
    } else if ((equal(argv[0], "exec") || equal(argv[0], "spawn")) && argc >= 2) {
        if (user::shell_terminal::active()) {
            print("xsh: legacy image unavailable in terminal session\n"); return;
        }
        const u32 image = image_named(argv[1]);
        if (image == 0) { print("exec: unknown image\n"); return; }
        spawn_options options{};
        application_budget::launch root_budget;
        root_budget.install(options);
        const i64 child = spawn_image_options(image, argc - 1, argv + 1, options);
        if (child < 0) { print("exec: error="); signed_decimal(child); print("\n"); return; }
        if (verbose_trace || equal(argv[0], "spawn")) {
            report_started(static_cast<u64>(child), " image=", argv[1]);
        }
        if (equal(argv[0], "exec")) { result_line(static_cast<u64>(child)); }
    } else if (equal(argv[0], "wait") && argc == 2) {
        result_line(number(argv[1]), true);
    } else if (equal(argv[0], "ls") && (argc == 1 || argc == 2)) {
        ui::list(argc == 2 ? argv[1] : "/");
    } else if (equal(argv[0], "cat") && argc == 2) {
        ui::cat(argv[1]);
    } else if (equal(argv[0], "stat") && argc == 2) {
        ui::stat(argv[1]);
    } else if (equal(argv[0], "mkdir") && argc == 2) {
        ui::make_directory(argv[1]);
    } else if (equal(argv[0], "mv") && argc == 3) {
        ui::rename_file(argv[1], argv[2]);
    } else if (equal(argv[0], "rm") && argc == 2) {
        ui::remove_file(argv[1]);
    } else if (equal(argv[0], "edit") && argc == 2) {
        ui::edit(argv[1]);
    } else if (equal(argv[0], "filetest") && argc == 1) {
        ui::filetest();
    } else if (equal(argv[0], "files-resources") && argc == 1) {
        show_files_resources();
        show_storage_resources();
    } else if (equal(argv[0], "files-recover") && argc == 1) {
        file::client files;
        const i64 now = syscall(sys_clock_monotonic);
        i64 result = static_cast<i64>(file::status::io);
        if (now >= 0 && now <= 0x7fffffffffffffffLL - 5000000000LL &&
            files.set_deadline(static_cast<u64>(now + 5000000000LL)) && files.init())
            result = files.recover_storage();
        print("[files-recover] result="); signed_decimal(result);
        print("; prior handles must be reopened\n");
    } else if (equal(argv[0], "app-files") && argc >= 1) {
        user::application_shell::run(argc - 1, argv + 1);
    } else if (equal(argv[0], "sync") && argc == 1) {
        const i64 synced = ui::sync();
        if (synced == 0) { print("[files] sync=ok\n"); }
        else { print("[files] sync error="); signed_decimal(synced); print("\n"); }
    } else if (equal(argv[0], "maint-recover-boot") && argc == 1) {
        maintenance_run(0, nullptr, true, true);
    } else if ((equal(argv[0], "maint-run") || equal(argv[0], "maint-recover")) && argc >= 2) {
        maintenance_run(argc - 1, argv + 1, equal(argv[0], "maint-recover"));
    } else if (equal(argv[0], "maint-status") && argc == 1) {
        process_guard_info gate{};
        const i64 result = syscall(sys_process_guard, static_cast<u64>(process_guard_action::query),
                                   reinterpret_cast<u64>(&gate));
        print("maintenance: owner="); decimal(gate.owner_pid); print(" worker="); decimal(gate.worker_pid);
        print(" error="); signed_decimal(result); print("\n");
    } else if (equal(argv[0], "tone") && argc == 3) {
        const u64 frequency = number(argv[1]), duration = number(argv[2]);
        if (frequency < audio::min_frequency_hz || frequency > audio::max_frequency_hz ||
            duration < audio::min_note_ms || duration > audio::max_note_ms) {
            print("Usage: tone <40..5000 Hz> <10..2000 ms>\n"); return;
        }
        const audio::note item{static_cast<u32>(frequency), static_cast<u32>(duration)};
        submit_audio(&item, 1);
    } else if (equal(argv[0], "melody") && argc == 2) {
        melody_command(argv[1]);
    } else if (equal(argv[0], "audio") && argc == 2 && equal(argv[1], "stop")) {
        audio_autostart = false;
        const i64 result = stop_audio_service();
        if (result == 0) { print("audio: service stopped\n"); }
        else { print("audio: service stop failed (error="); signed_decimal(result); print(")\n"); }
    } else if (equal(argv[0], "audio") && argc == 2 && equal(argv[1], "start")) {
        audio_autostart = true;
        const i64 result = ensure_audio_service(true);
        if (result == 0) { print("audio: service running\n"); }
        else { print("audio: service start failed (error="); signed_decimal(result); print(")\n"); }
    } else if (equal(argv[0], "audio") && argc == 2 && equal(argv[1], "restart")) {
        const i64 stopped = stop_audio_service();
        if (stopped != 0) {
            print("audio: service stop failed (error="); signed_decimal(stopped); print(")\n");
            return;
        }
        audio_autostart = true;
        audio_retry_after_ns = 0;
        const i64 result = ensure_audio_service(true);
        if (result == 0) { print("audio: service restarted; reconnect for a new session\n"); }
        else { print("audio: restart failed (error="); signed_decimal(result); print(")\n"); }
    } else if (equal(argv[0], "audio") && argc >= 2) {
        audio_job_command(argc, argv);
    } else if (equal(argv[0], "tty-run") && argc >= 2) {
        launch_file(argv[1], argc - 1, argv + 1, 0, false, false, true, true);
    } else if (equal(argv[0], "diag")) {
        if (argc < 2) { print("Usage: diag <program> [args]\n"); return; }
        // Diagnosed target uses the common inherit-create contract (SL3).
        launch_file(argv[1], argc - 1, argv + 1, 0, false, true, false, true);
    } else if (equal(argv[0], "spawn-command")) {
        if (argc < 2) { print("Usage: spawn-command <command> [args]\n"); return; }
        launch_file(argv[1], argc - 1, argv + 1, 0, true, false, false, true);
    } else if ((equal(argv[0], "exec-file") || equal(argv[0], "spawn-file") ||
                equal(argv[0], "exec-driver") || equal(argv[0], "exd")) && argc >= 2) {
        const bool driver = equal(argv[0], "exec-driver") || equal(argv[0], "exd");
        launch_file(argv[1], argc - 1, argv + 1, driver ? 1u : 0u,
                    equal(argv[0], "spawn-file"));
    } else if (equal(argv[0], "demo") && argc == 2) {
        if (equal(argv[1], "keep")) {
            demo_keep = true;
            print("demo: keep\n");
        } else if (equal(argv[1], "quiet")) {
            bool killed = false;
            killed = syscall(10, 1) == 0 || killed;
            killed = syscall(10, 2) == 0 || killed;
            killed = syscall(10, 3) == 0 || killed;
            killed = syscall(10, 4) == 0 || killed;
            demo_quiet = true;
            print(killed ? "[sup] demo tasks stopped\n" : "[sup] demo tasks already stopped\n");
        } else {
            print("demo: keep|quiet\n");
        }
    } else if (equal(argv[0], "stats") && argc == 1) {
        show_stats();
    } else if (equal(argv[0], "ipc-info") && argc == 1) {
        show_ipc_resources();
    } else if (equal(argv[0], "primtest") && argc == 1) {
        primitive_check();
    } else if (equal(argv[0], "elftest") && argc == 1) {
        const auto before = stats();
        const auto checked = elf::self_check(target_elf_machine());
        const auto after = stats();
        print("[elf] cases="); decimal(checked);
        print(checked == 24 && before.free_pages == after.free_pages ? " result=pass resources=stable\n"
                                                                    : " result=FAILED\n");
    } else {
        // SL2: every bare command uses the common inherit-create contract;
        // no name-based depth grants (shell_launch contract §4).
        launch_file(argv[0], argc, argv, 0, false, false, false, true);
    }
}
}

extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    using namespace xos::sdk;
#if XOS_HOST_AGENT
    if (!xew::host_console.begin()) return 22;
    if (xew::host_console.incoming) demo_quiet = true;
#endif
    const auto trace_result = syscall(sys_debug_trace, 0);
    if (trace_result < 0) { print("xsh: lifecycle trace control unavailable\n"); }
    start_persistent_recovery_gate();
#if XOS_PUMPKIN_ANCHORED_PROBE
    // The dedicated serial owner must start before UI, bundle or shell paths
    // can launch anything from the disposable work disk.
    if (persistent_recovery_gate) return 21;
    u32 holder = 0;
    u32 broker = 0;
#if XOS_PUMPKIN_NATIVE_LOGIN || XOS_PUMPKIN_LAUNCH_PROBE
    // Login holders and catalog descendants need the existing process budget.
    // Release boot demos before creating any protected endpoints.
    quiet_boot_demos();
#endif
#if XOS_PUMPKIN_NATIVE_LOGIN
    holder = image_named(user::pumpkin::native_login::holder_image);
#endif
#if XOS_PUMPKIN_USER_RESOURCE
    broker = image_named(user::pumpkin::native_login::broker_image_name);
#endif
#if XOS_PUMPKIN_MOBIUS
    const user::pumpkin::native_login::desktop_session desktop{
        image_named("display"), image_named("interactiumd"), pumpkin_mobius_executable, pumpkin_mu1_session};
    return user::pumpkin::durable_probe::run_anchored(image_named("pumpkin_durable"),
        image_named("p2_anchor_proxy"), private_storage_grant, holder, broker, &desktop);
#else
    return user::pumpkin::durable_probe::run_anchored(image_named("pumpkin_durable"),
        image_named("p2_anchor_proxy"), private_storage_grant, holder, broker);
#endif
#endif
    // A pre-existing recovery gate takes priority over the installation medium.
    // Keep Files available to the diagnostic commands while writes are barred.
    if (!persistent_recovery_gate) install_startup_payload();
    ui::init(!persistent_recovery_gate);
    print("\nWelcome to Xshell | XylophoneOS\n"
#if defined(XOS_FREESTANDING_NATIVE)
          "AArch64 native   help: commands   trace on: diagnostics\n\n");
#else
          "help: commands   dash -i: POSIX shell   trace on: diagnostics\n\n");
#endif
    // The P2 guard needs exclusive admission before ordinary services start.
    if (!persistent_recovery_gate && ui::bundle_install_ok() && ui::staged_count() > 0 &&
        !ui::bundle_marker_present()) {
        if (!demo_keep && !demo_quiet) {
            for (u64 demo = 1; demo <= 4; ++demo) { (void)syscall(10, demo); }
            demo_quiet = true;
        }
        bool all_ok = true;
        for (u32 i = 0; i < ui::staged_count(); ++i) {
            const char* path = ui::staged_path(i);
            if (path == nullptr) { all_ok = false; continue; }
            char program[] = "xypm";
            // ensure is idempotent: an already-installed identical package is
            // a success, so a partial first boot can finish on retry.
            char action[] = "ensure";
            char* args[] = {program, action, const_cast<char*>(path)};
            if (!maintenance_run(3, args, false)) { all_ok = false; }
        }
        if (all_ok && ui::bundle_marker_write()) {
            print("[files] bundle packages installed\n");
        } else if (all_ok) {
            print("[files] bundle marker write failed; will retry next boot\n");
        } else {
            print("[files] bundle package install incomplete; will retry next boot\n");
        }
    }
    if (!persistent_recovery_gate) inventory_ui::autostart();
    (void)ensure_audio_service();
#if XOS_DESKTOP_BOOT
    if (!persistent_recovery_gate) {
        if (!demo_quiet) quiet_boot_demos();
        char desktop[] = "desktop";
        char* session[] = {desktop};
        execute(1, session);
    }
#endif
    bool last_cr = false;
    for (;;) {
        print("xsh> ");
        char line[input_capacity]{};
        char draft[input_capacity]{};
        char pending[4]{};
        u32 used = 0, cursor = 0, pending_size = 0;
        u32 history_index = history_count;
        bool overflow = false, invalid = false;
        // 0 normal, 1 ESC, 2 CSI, 3 discard malformed sequence, 4 SS3.
        u32 escape_state = 0, sequence_size = 0;
        char sequence[8]{};
        u64 escape_tick = 0;
        const u64 prompt_tick = ticks();
        const auto restore_history = [&](u32 index) {
            const char* source = index == history_count ? draft : history_line(index);
            used = static_cast<u32>(strlen(source));
            memcpy(line, source, used + 1);
            cursor = used;
            redraw_input(line, used, cursor);
        };
        const auto apply_sequence = [&](char key) {
            if (key == 'D') { cursor = previous_character(line, cursor); }
            else if (key == 'C') { cursor = next_character(line, used, cursor); }
            else if (key == 'H') { cursor = 0; }
            else if (key == 'F') { cursor = used; }
            else if (key == 'A' && history_index > 0) {
                if (history_index == history_count) { memcpy(draft, line, used); draft[used] = 0; }
                restore_history(--history_index);
                return;
            } else if (key == 'B' && history_index < history_count) {
                restore_history(++history_index);
                return;
            } else if (key == 'X' && cursor < used) {
                u32 next = next_character(line, used, cursor);
                memmove(line + cursor, line + next, used - next);
                used -= next - cursor; line[used] = 0;
            }
            redraw_input(line, used, cursor);
        };
        for (;;) {
#if XOS_HOST_AGENT
            const int action = xew::host_console.poll(xew::input_phase::prompt);
            if (action < 0) return 23;
            if (action > 0) redraw_input(line, used, cursor);
#endif
            char byte;
            const auto got = xos::sdk::read(0, &byte, 1);
            if (got <= 0) {
                if (got < 0 && user::shell_terminal::needs_recovery()) {
                    if (user::shell_terminal::recover(nullptr) > 0) {
                        used = cursor = pending_size = escape_state = sequence_size = 0;
                        overflow = invalid = false; line[0] = 0;
                        print("\nxsh: terminal service restarted; input discarded\nxsh> ");
                    } else {
                        const i64 now = syscall(sys_clock_monotonic);
                        if (now >= 0) (void)syscall(sys_sleep_until, static_cast<u64>(now) + 100000000ull);
                        else yield();
                    }
                    continue;
                }
                if (escape_state != 0 && ticks() - escape_tick >= 20) {
                    if (escape_state == 1) { escape_state = 0; }
                    else { escape_state = 3; invalid = true; }
                }
                if (!demo_keep && !demo_quiet && ticks() - prompt_tick >= 100) {
                    bool killed = false;
                    killed = syscall(10, 1) == 0 || killed;
                    killed = syscall(10, 2) == 0 || killed;
                    killed = syscall(10, 3) == 0 || killed;
                    killed = syscall(10, 4) == 0 || killed;
                    demo_quiet = true;
                    if (killed) { print(verbose_trace ? "\n[xsh] demo tasks stopped\nxsh> " : "\nxsh> "); }
                }
                (void)ensure_audio_service();
                yield();
                continue;
            }
            if (byte == '\n' && last_cr) { last_cr = false; continue; }
            last_cr = byte == '\r';
            if (byte == '\r' || byte == '\n') {
                if (escape_state > 1 || pending_size != 0) { invalid = true; }
                print("\n"); break;
            }
            const u8 value = static_cast<u8>(byte);
            if (overflow) { continue; }
            if (escape_state != 0) {
                escape_tick = ticks();
                if (escape_state == 1) {
                    if (value == '[') { escape_state = 2; sequence_size = 0; }
                    else if (value == 'O') { escape_state = 4; }
                    else { escape_state = 0; invalid = true; }
                } else if (escape_state == 3) {
                    if (value >= 0x40 && value <= 0x7e) { escape_state = 0; }
                } else if (escape_state == 4) {
                    escape_state = 0;
                    if (value == 'H' || value == 'F') { apply_sequence(static_cast<char>(value)); }
                    else { invalid = true; }
                } else if (value >= 0x40 && value <= 0x7e) {
                    escape_state = 0;
                    char action = 0;
                    if (sequence_size == 0 && (value == 'A' || value == 'B' || value == 'C' || value == 'D' || value == 'H' || value == 'F')) {
                        action = static_cast<char>(value);
                    } else if (value == '~' && sequence_size == 1) {
                        if (sequence[0] == '1' || sequence[0] == '7') { action = 'H'; }
                        else if (sequence[0] == '4' || sequence[0] == '8') { action = 'F'; }
                        else if (sequence[0] == '3') { action = 'X'; }
                    }
                    if (action) { apply_sequence(action); } else { invalid = true; }
                } else if (sequence_size < sizeof(sequence) && value >= 0x20 && value <= 0x3f) {
                    sequence[sequence_size++] = byte;
                } else { escape_state = 3; invalid = true; }
                continue;
            }
            if (value == 0x1b) {
                if (pending_size != 0) { invalid = true; pending_size = 0; }
                escape_state = 1; escape_tick = ticks(); continue;
            }
            if (value == '\b' || value == 127) {
                if (pending_size != 0) { pending_size = 0; }
                else if (cursor != 0) {
                    u32 previous = previous_character(line, cursor);
                    const bool at_end = cursor == used;
                    const u32 erased_columns = input_columns(line, previous, cursor);
                    memmove(line + previous, line + cursor, used - cursor);
                    used -= cursor - previous; cursor = previous; line[used] = 0;
                    if (at_end) {
                        for (u32 i = 0; i < erased_columns; ++i) { print("\b \b"); }
                    } else { redraw_input(line, used, cursor); }
                }
                continue;
            }
            if ((value >= 32 && value <= 126) || value >= 0x80) {
                if (pending_size >= sizeof(pending)) { invalid = true; pending_size = 0; continue; }
                pending[pending_size++] = byte;
                xos::text::decoded unit{};
                const auto status = xos::text::decode(pending, pending_size, unit);
                if (status == xos::text::decode_status::incomplete) { continue; }
                if (status == xos::text::decode_status::invalid) { invalid = true; pending_size = 0; continue; }
                if (pending_size > sizeof(line) - 1 - used) { overflow = true; pending_size = 0; continue; }
                const bool at_end = cursor == used;
                memmove(line + cursor + pending_size, line + cursor, used - cursor);
                memcpy(line + cursor, pending, pending_size);
                cursor += pending_size; used += pending_size; line[used] = 0;
                if (at_end) { (void)xos::sdk::write(1, pending, pending_size); }
                else { redraw_input(line, used, cursor); }
                pending_size = 0;
            } else { invalid = true; }
        }
        if (overflow) { print("xsh: input line too long\n"); continue; }
        if (invalid || !xos::text::valid(line, used)) { print("xsh: invalid UTF-8 input or key sequence\n"); continue; }
        line[used] = '\0';
        memcpy(draft, line, used + 1);
        char* arguments[process_max_args + 1]{};
        u32 count = 0;
        bool in_word = false;
        for (u32 i = 0; i < used; ++i) {
            if (line[i] == ' ') { line[i] = '\0'; in_word = false; }
            else if (!in_word) {
                if (count == process_max_args + 1) { count = 99; break; }
                arguments[count++] = line + i; in_word = true;
            }
        }
        if (count == 99) { print("xsh: too many arguments\n"); continue; }
        remember_input(draft, used);
        execute(count, arguments);
    }
}
