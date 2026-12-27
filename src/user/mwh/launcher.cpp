// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "linux_elf.hpp"
#include "linux_identity.hpp"
#include "runtime.hpp"
#include <string.h>
#include <xos/interactium_control.hpp>
#include <xos/thread_abi.hpp>
namespace xos::mwh {
namespace ed = execution_domain;
static file::client files;
static u8 page[4096], stack[process_stack_pages * 4096];
bool read_exact(file::client &client, u32 handle, u64 offset, void *output, u32 length) {
    auto *bytes = static_cast<u8 *>(output);
    while (length) {
        u32 n = length > file::response_data_size ? file::response_data_size : length;
        i64 got = client.read_at(handle, bytes, n, offset);
        if (got <= 0)
            return false;
        bytes += got;
        offset += got;
        length -= static_cast<u32>(got);
    }
    return true;
}
void diagnostic(const char *message, i64 value) {
    // The broker and the launcher can both log immediately after target
    // exit. Emit the prefix, signed value and newline in one console write.
    char line[256];
    u32 offset = sizeof(line);
    line[--offset] = '\n';
    u64 v = value < 0 ? u64{0} - static_cast<u64>(value) : value;
    do {
        line[--offset] = static_cast<char>('0' + v % 10);
        v /= 10;
    } while (v);
    if (value < 0)
        line[--offset] = '-';
    const auto length = strlen(message);
    if (length > offset)
        return;
    offset -= static_cast<u32>(length);
    memcpy(line + offset, message, length);
    sdk::write(2, line + offset, sizeof(line) - offset);
}
struct source {
    u32 handle;
};
static bool source_read(void *context, u64 offset, void *output, u32 length) {
    return read_exact(files, static_cast<source *>(context)->handle, offset, output, length);
}
static bool map_page(u64 pid, u64 address, const void *bytes, u32 length, u32 rights) {
    process_page p{address, reinterpret_cast<u64>(bytes), length, rights};
    return sdk::syscall(sys_process_map, pid, reinterpret_cast<u64>(&p)) == 0;
}
static bool load_image(u64 pid, const char *path, u64 base, image_plan &plan) {
    char native[256];
    if (!root_name(path, native, sizeof(native)))
        return false;
    u32 handle = 0, size = 0, version = 0;
    if (files.open(native, file::read_only | file::open_pin, handle, size, version))
        return false;
    source input{handle};
    bool ok = inspect_image(source_read, &input, size, base, plan);
    for (u32 i = 0; ok && i < plan.count; ++i) {
        const auto &p = plan.loads[i];
        u64 first = (base + p.address) & ~u64{4095};
        u64 end = (base + p.address + p.memory_bytes + 4095) & ~u64{4095};
        for (u64 address = first; ok && address < end; address += 4096) {
            memset(page, 0, sizeof(page));
            u64 relative = address - first, total = (p.offset & 4095) + p.file_bytes;
            if (relative < total) {
                u32 n = static_cast<u32>(total - relative > 4096 ? 4096 : total - relative);
                ok = source_read(&input, (p.offset & ~u64{4095}) + relative, page, n);
            }
            if (ok)
                ok = map_page(pid, address, page, 4096, p.flags);
        }
    }
    if (files.close(handle))
        ok = false;
    return ok;
}
static bool make_stack(u64 pid, int argc, const char *const *argv, const image_plan &main,
                       const image_plan &interp, u64 &sp, bool enable_x11) {
    memset(stack, 0, sizeof(stack));
    u64 top = sizeof(stack), pointers[32]{};
    if (argc < 1 || argc > 24)
        return false;
    auto put = [&](const char *s) -> u64 {
        u64 n = strlen(s) + 1;
        if (n > 4096 || n > top)
            return 0;
        top -= n;
        memcpy(stack + top, s, n);
        return process_stack_bottom + top;
    };
    for (int i = argc - 1; i >= 0; --i)
        if (!(pointers[i] = put(argv[i])))
            return false;
    u64 env = put("LC_ALL=C"), exec_name = pointers[0];
    const u64 display = enable_x11 ? put("DISPLAY=:0") : 0;
    if (!env || (enable_x11 && !display))
        return false;
    top = (top - 16) & ~u64{15};
    u64 random = process_stack_bottom + top;
    if (sdk::syscall(sys_random_bytes, reinterpret_cast<u64>(stack + top), 16))
        return false;
    u64 words[128]{};
    u32 n = 0;
    words[n++] = argc;
    for (int i = 0; i < argc; ++i)
        words[n++] = pointers[i];
    words[n++] = 0;
    words[n++] = env;
    if (enable_x11) words[n++] = display;
    words[n++] = 0;
    auto aux = [&](u64 key, u64 value) {
        words[n++] = key;
        words[n++] = value;
    };
    aux(3, main.phdr);
    aux(4, 56);
    aux(5, main.phnum);
    aux(6, 4096);
    aux(7, interp.base);
    aux(8, 0);
    aux(9, main.entry);
    aux(11, instance_credentials.uid);
    aux(12, instance_credentials.uid);
    aux(13, instance_credentials.gid);
    aux(14, instance_credentials.gid);
    aux(16, 0);
    aux(17, 100);
    aux(23, 0);
    aux(25, random);
    aux(26, 0);
    aux(31, exec_name);
    aux(0, 0);
    top = (top - u64{n} * 8) & ~u64{15};
    memcpy(stack + top, words, n * 8);
    sp = process_stack_bottom + top;
    for (u32 i = 0; i < process_stack_pages; ++i)
        if (!map_page(pid, process_stack_bottom + u64{i} * 4096, stack + u64{i} * 4096, 4096,
                      map_read | map_write))
            return false;
    memset(page, 0, sizeof(page));
    return map_page(pid, process_startup_begin, page, 4096, map_read | map_write);
}
struct broker_setup {
    u32 source, target;
};
static i64 prepare_broker(u64 child, void *context) {
    auto &setup = *static_cast<broker_setup *>(context);
    process_pipe_transfer request{1, sizeof(request), 1, 0, {}};
    request.entries[0].source = setup.source;
    i64 result =
        sdk::syscall(sys_process_stdio, child, process_pipe_transfer_mode, reinterpret_cast<u64>(&request));
    if (!result)
        setup.target = request.entries[0].target;
    return result;
}
static bool serve_process_requests(u64 broker, u32 input, u32 output) {
    for (;;) {
        // Closing the launcher's duplicate write end makes broker exit an
        // EOF here. There is no polling while Linux is idle or computing.
        if (sdk::syscall(sys_pipe_wait, output)) return false;
        u64 action = 0;
        const auto got = sdk::syscall(sys_pipe_read, output, reinterpret_cast<u64>(&action), sizeof(action));
        if (!got) return true;
        if (got != sizeof(action) || action != reserve_process) return false;
        process_reservation child{};
        const auto target = sdk::syscall(sys_process_create, 0, 0, 0);
        if (target > 0) {
            auto bind = ed::make_request(ed::operation::bind);
            bind.target_pid = static_cast<u64>(target);
            bind.broker_pid = broker;
            bind.flags = ed::bind_process_child;
            bind.timeout_ns = ed::timeout_limit_ns;
            const auto binding = ed::invoke(bind);
            if (binding > 0)
                child = {static_cast<u64>(binding), static_cast<u64>(target)};
            else if (sdk::syscall(sys_process_abort, target))
                return false;
        }
        if (sdk::syscall(sys_pipe_write, input, reinterpret_cast<u64>(&child), sizeof(child)) != sizeof(child)) {
            if (child.binding) ed::invoke(ed::make_request(ed::operation::revoke, child.binding));
            return false;
        }
    }
}
int launch(int argc, const char *const *argv, bool enable_x11) {
    ed::information_waits info{};
    if (!ed::available_waits(info) || !files.init())
        return 125;
    pipe_handles input{}, output{};
    i64 broker = -1, target = -1;
    int result = 125;
    u64 binding = 0;
    broker_setup setup{};
    interactium::desktop_controller controller{};
    interactium::desktop_launch admission{controller};
    if (enable_x11) {
        const auto error = controller.adopt_launcher();
        if (error) {
            diagnostic("MWH_X11_LAUNCHER_DENIED ", error);
            return 125;
        }
    }
    if (sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&input)) ||
        sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&output)))
        goto done;
    {
        sdk::spawn_options options{};
        options.stdio[0] = input.read_token;
        setup.source = output.write_token;
        options.prepare_child = prepare_broker;
        options.prepare_context = &setup;
        // Chain desktop admission after transferring the acknowledgement
        // pipe. Only the native broker becomes a window client.
        if (enable_x11) admission.install(options);
        const char *args[] = {"mwh", "--broker"};
        broker = sdk::spawn_file_options("/bin/mwh", 2, args, options);
        if (enable_x11) admission.finish(broker);
    }
    if (broker < 0)
        goto done;
    if (sdk::syscall(sys_pipe_close, output.write_token)) goto done;
    output.write_token = 0;
    if (sdk::syscall(sys_pipe_close, input.read_token)) goto done;
    input.read_token = 0;
    target = sdk::syscall(sys_process_create, 0, 0, 0);
    if (target < 0)
        goto done;
    {
        image_plan main{}, interp{};
        u64 sp = 0;
        if (!load_image(target, argv[0], 0x40000000, main) || !main.interpreter[0] ||
            !load_image(target, main.interpreter, 0x50000000, interp) || interp.interpreter[0] ||
            !make_stack(target, argc, argv, main, interp, sp, enable_x11)) {
            diagnostic("MWH_LOAD_FAILED target=", target);
            goto done;
        }
        auto bind = ed::make_request(ed::operation::bind);
        bind.target_pid = target;
        bind.broker_pid = broker;
        bind.flags = ed::bind_contexts;
        bind.length = ed::context_limit;
        bind.timeout_ns = 30000000000ull;
        i64 r = ed::invoke(bind);
        if (r <= 0)
            goto done;
        binding = r;
        launch_message message{};
        message.binding = binding;
        message.target = static_cast<u64>(target);
        message.ack_token = setup.target;
        message.display_service = enable_x11 ? controller.service_pid() : 0;
        const image_plan *images[] = {&main, &interp};
        for (const auto *image : images)
            for (u32 i = 0; i < image->count; ++i) {
                const auto &p = image->loads[i];
                auto &area = message.areas[message.area_count++];
                area.begin = (image->base + p.address) & ~u64{4095};
                area.end = (image->base + p.address + p.memory_bytes + 4095) & ~u64{4095};
                area.protection = 1 | ((p.flags & 2) ? 2 : 0) | ((p.flags & 1) ? 4 : 0);
            }
        if (sdk::syscall(sys_pipe_write, input.write_token, reinterpret_cast<u64>(&message),
                         sizeof(message)) != sizeof(message))
            goto done;
        u64 ack = 0, deadline = static_cast<u64>(sdk::syscall(sys_clock_monotonic)) + 5000000000ull;
        while (sdk::syscall(sys_pipe_read, output.read_token, reinterpret_cast<u64>(&ack), 8) != 8) {
            if (static_cast<u64>(sdk::syscall(sys_clock_monotonic)) >= deadline)
                goto done;
            sdk::syscall(3);
        }
        if (ack != binding)
            goto done;
        process_entry entry{interp.entry, sp, process_startup_begin};
        if (sdk::syscall(sys_process_start, target, reinterpret_cast<u64>(&entry)))
            goto done;
        if (!serve_process_requests(static_cast<u64>(broker), input.write_token, output.read_token))
            goto done;
        process_status status{};
        if (sdk::wait(target, status))
            goto done;
        diagnostic("MWH_TARGET_OUTCOME ", static_cast<i64>(status.outcome));
        diagnostic("MWH_TARGET_CODE ", status.code);
        result = status.outcome == process_outcome::exited ? static_cast<int>(status.code) : 126;
        target = -1;
        process_status bs{};
        if (sdk::wait(broker, bs) || bs.code)
            result = 125;
        broker = -1;
    }
done:
    if (binding)
        ed::invoke(ed::make_request(ed::operation::revoke, binding));
    if (target > 0) {
        if (sdk::syscall(sys_process_abort, target)) {
            sdk::syscall(sys_process_cancel, target);
            process_status s{};
            sdk::wait(target, s);
        }
    }
    if (broker > 0) {
        sdk::syscall(sys_process_cancel, broker);
        process_status s{};
        sdk::wait(broker, s);
    }
    if (admission.pid) (void)controller.revoke(admission.pid, admission.generation);
    const u32 tokens[] = {input.read_token, input.write_token, output.read_token, output.write_token};
    for (u32 token : tokens)
        if (token)
            sdk::syscall(sys_pipe_close, token);
    return result;
}
} // namespace xos::mwh
extern "C" int xos_user_main(const xos::startup_info *startup) {
    auto argv = reinterpret_cast<const char *const *>(startup->argv);
    int argc = static_cast<int>(startup->argc);
    if (argc == 2 && !strcmp(argv[1], "--broker"))
        return xos::mwh::broker_main();
    const bool enable_x11 = argc >= 2 && !strcmp(argv[1], "--x11");
    const int first = enable_x11 ? 2 : 1;
    if (argc <= first) {
        constexpr char usage[] = "usage: mwh [--x11] /bin/program [args]\n";
        xos::sdk::write(2, usage, sizeof(usage) - 1);
        return 2;
    }
    return xos::mwh::launch(argc - first, argv + first, enable_x11);
}
