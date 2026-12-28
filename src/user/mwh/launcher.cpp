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
    bool failed = false;
};
static bool source_read(void *context, u64 offset, void *output, u32 length) {
    auto& input = *static_cast<source *>(context);
    if (!read_exact(files, input.handle, offset, output, length)) input.failed = true;
    return !input.failed;
}
static bool map_page(u64 pid, u64 address, const void *bytes, u32 length, u32 rights) {
    process_page p{address, reinterpret_cast<u64>(bytes), length, rights};
    return sdk::syscall(sys_process_map, pid, reinterpret_cast<u64>(&p)) == 0;
}
static i64 load_image(u64 pid, const char *path, u64 base, image_plan &plan, launch_message &message,
                      bool interpreter) {
    char native[file::max_name + 16];
    if (!root_name(path, native, sizeof(native))) return -13;
    if (strlen(native) >= file::max_name) return -36;
    u32 handle = 0, size = 0, version = 0;
    const auto opened = files.open(native, file::read_only | file::open_pin, handle, size, version);
    if (opened) {
        if (opened == static_cast<i64>(file::status::not_found)) return -2;
        if (opened == static_cast<i64>(file::status::not_directory)) return -20;
        if (opened == static_cast<i64>(file::status::full)) return -24;
        if (opened == static_cast<i64>(file::status::access_denied) ||
            opened == static_cast<i64>(file::status::is_directory)) return -13;
        return -5;
    }
    source input{handle};
    i64 error = 0;
    if (!inspect_image(source_read, &input, size, base, plan) ||
        static_cast<bool>(plan.interpreter[0]) == interpreter)
        error = interpreter ? -80 : -8;
    for (u32 i = 0; !error && i < plan.count; ++i) {
        const auto &p = plan.loads[i];
        const u64 first = (base + p.address) & ~u64{4095};
        const u64 end = (base + p.address + p.memory_bytes + 4095) & ~u64{4095};
        // inspect_image checked each ELF separately. Also exclude overlap
        // between its interpreter and the main executable before mapping.
        for (u32 j = 0; j < message.area_count; ++j) {
            const auto &area = message.areas[j];
            if (area.begin < end && first < area.end) error = -8;
        }
        if (error || message.area_count == 32) {
            error = -8;
            break;
        }
        auto &area = message.areas[message.area_count++];
        area.begin = first;
        area.end = end;
        area.protection = 1 | ((p.flags & 2) ? 2 : 0) | ((p.flags & 1) ? 4 : 0);
        for (u64 address = first; !error && address < end; address += 4096) {
            memset(page, 0, sizeof(page));
            const u64 relative = address - first, total = (p.offset & 4095) + p.file_bytes;
            if (relative < total) {
                const u32 n = static_cast<u32>(total - relative > 4096 ? 4096 : total - relative);
                if (!source_read(&input, (p.offset & ~u64{4095}) + relative, page, n)) error = -5;
            }
            if (!error && !map_page(pid, address, page, 4096, p.flags)) error = -12;
        }
    }
    if (files.close(handle) || input.failed) return -5;
    return error;
}
static bool make_stack(u64 pid, const image_parameters &args, const image_plan &main,
                       const image_plan &interp, u64 &sp) {
    memset(stack, 0, sizeof(stack));
    u64 top = sizeof(stack), argv[exec_vector_limit]{}, envp[exec_vector_limit]{};
    if (!args.argc || args.argc > exec_vector_limit || args.envc > exec_vector_limit) return false;
    auto put = [&](const char *s) -> u64 {
        u64 n = strlen(s) + 1;
        if (n > 4096 || n > top)
            return 0;
        top -= n;
        memcpy(stack + top, s, n);
        return process_stack_bottom + top;
    };
    const u64 exec_name = put(args.path);
    if (!exec_name) return false;
    for (u32 i = args.envc; i; --i)
        if (!(envp[i - 1] = put(args.envp[i - 1]))) return false;
    for (u32 i = args.argc; i; --i)
        if (!(argv[i - 1] = put(args.argv[i - 1]))) return false;
    if (top < 16) return false;
    top = (top - 16) & ~u64{15};
    u64 random = process_stack_bottom + top;
    if (sdk::syscall(sys_random_bytes, reinterpret_cast<u64>(stack + top), 16))
        return false;
    u64 words[128]{};
    u32 n = 0;
    static_assert(2 * exec_vector_limit + 3 + 2 * 18 <= 128);
    words[n++] = args.argc;
    for (u32 i = 0; i < args.argc; ++i) words[n++] = argv[i];
    words[n++] = 0;
    for (u32 i = 0; i < args.envc; ++i) words[n++] = envp[i];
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
    if (top < u64{n} * 8) return false;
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
static i64 prepare_program(u64 target, const image_parameters &args, launch_message &message,
                           process_entry &entry) {
    image_plan main{}, interp{};
    u64 sp = 0;
    if (const auto error = load_image(target, args.path, 0x40000000, main, message, false)) return error;
    if (const auto error = load_image(target, main.interpreter, 0x50000000, interp, message, true)) return error;
    if (!make_stack(target, args, main, interp, sp)) return -12;
    entry = {interp.entry, sp, process_startup_begin};
    message.target = target;
    return 0;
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
static bool receive_bytes(u32 pipe, void *value, u32 count) {
    auto *bytes = static_cast<u8 *>(value);
    while (count) {
        if (sdk::syscall(sys_pipe_wait, pipe)) return false;
        const auto limit = count > process_pipe_bytes ? process_pipe_bytes : count;
        const auto got = sdk::syscall(sys_pipe_read, pipe, reinterpret_cast<u64>(bytes), limit);
        if (got <= 0 || got > limit) return false;
        bytes += got;
        count -= static_cast<u32>(got);
    }
    return true;
}
static bool stage_image(u64 broker, u32 input, u32 output) {
    image_arguments request;
    image_parameters args{};
    if (!receive_bytes(output, &request.header, sizeof(request.header)) || !request.valid_header() ||
        !receive_bytes(output, request.data, request.header.bytes) || !request.unpack(args)) return false;
    image_reply reply{};
    const auto target = sdk::syscall(sys_process_create, 0, 0, 0);
    if (target <= 0) reply.error = -11;
    else {
        auto error = prepare_program(static_cast<u64>(target), args, reply.image, reply.entry);
        if (!error) {
            auto bind = ed::make_request(ed::operation::bind);
            bind.target_pid = static_cast<u64>(target);
            bind.broker_pid = broker;
            bind.flags = ed::bind_image;
            bind.timeout_ns = ed::timeout_limit_ns;
            const auto binding = ed::invoke(bind);
            if (binding > 0) reply.image.binding = static_cast<u64>(binding);
            else error = binding == static_cast<i64>(ed::result::resources) ? -11 : -4096;
        }
        if (error) {
            if (sdk::syscall(sys_process_abort, target) || error == -4096) return false;
            reply = {};
            reply.error = error;
        }
    }
    if (sdk::syscall(sys_pipe_write, input | pipe_write_atomic_flag, reinterpret_cast<u64>(&reply),
                     sizeof(reply)) == sizeof(reply)) return true;
    if (reply.image.binding) ed::invoke(ed::make_request(ed::operation::revoke, reply.image.binding));
    return false;
}
static bool serve_process_requests(u64 broker, u32 input, u32 output) {
    for (;;) {
        // Closing the launcher's duplicate write end makes broker exit an
        // EOF here. There is no polling while Linux is idle or computing.
        if (sdk::syscall(sys_pipe_wait, output)) return false;
        u64 action = 0;
        const auto got = sdk::syscall(sys_pipe_read, output, reinterpret_cast<u64>(&action), sizeof(action));
        if (!got) return true;
        if (got != sizeof(action)) return false;
        if (action == reserve_image) {
            if (!stage_image(broker, input, output)) return false;
            continue;
        }
        if (action != reserve_process) return false;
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
        if (argc < 1 || static_cast<u32>(argc) > exec_vector_limit) goto done;
        image_parameters args{};
        args.path = argv[0];
        args.argc = static_cast<u32>(argc);
        for (u32 i = 0; i < args.argc; ++i) args.argv[i] = argv[i];
        args.envp[args.envc++] = "LC_ALL=C";
        if (enable_x11) args.envp[args.envc++] = "DISPLAY=:0";
        launch_message message{};
        process_entry entry{};
        if (prepare_program(target, args, message, entry)) {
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
        message.binding = binding;
        message.ack_token = setup.target;
        message.display_service = enable_x11 ? controller.service_pid() : 0;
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
