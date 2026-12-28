// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "xew_execution.hpp"
#include "xew_command.hpp"
#include "xew_console.hpp"
#include "persistent_recovery.hpp"
#include "../drivers/virtio_socket.hpp"
#include "../drivers/virtio_balloon.hpp"
#include <xos/sdk.hpp>
#include <xos/file_client.hpp>

namespace xos::xew {
namespace {
u8 input[max_payload];
response output;
file::client files;
agent_gate shell;

template<usize length>
result text(const char (&data)[length]) {
    static_assert(length <= sizeof(output.bytes));
    __builtin_memcpy(output.bytes, data, length - 1);
    output.info.output_bytes = length - 1;
    return result::ok;
}

result transfer(operation op, u32 length) {
    u32 name = 0;
    while (name < length && input[name]) ++name;
    char path[102];
    if (name == length || !guest_path(input, name, path)) return result::invalid;
    const u32 count = length - name - 1;
    if (op == operation::export_file) {
        if (count) return result::invalid;
        u32 bytes = 0;
        if (files.read_all(path, output.bytes, max_file, bytes)) return result::io;
        output.info.output_bytes = bytes;
        return result::ok;
    }
    if (count > max_file) return result::invalid;
    u32 size, attributes;
    const auto directory = files.stat_info("/xew", size, attributes);
    if (directory == static_cast<i64>(file::status::not_found)) {
        if (files.mkdir("/xew")) return result::io;
    } else if (directory || !(attributes & file::stat_is_directory)) return result::io;
    if (files.replace(path, input + name + 1, count)) return result::io;
    return files.sync() ? result::io : result::ok;
}

result dispatch(operation op, u32 length, u64 id) {
    if ((op == operation::ping || op == operation::query || op == operation::shutdown ||
         op == operation::open_console) && length)
        return result::invalid;
    if (op == operation::memory) {
        if (length != 4 || shell.active) return result::invalid;
        u32 target, stats[3]{};
        __builtin_memcpy(&target, input, 4);
        if (!virtio_balloon::adjust(target, stats)) return result::io;
        __builtin_memcpy(output.bytes, stats, sizeof(stats));
        output.info.output_bytes = sizeof(stats);
        return result::ok;
    }
    if (op == operation::ping) return text("pong\n");
    if (op == operation::query)
        return text("profile=apple_vz_aarch64_v1 isa=aarch64 protocol=XEW1 build=" XEW_BUILD_ID
                    " capabilities=ping,query,exec,import,export,shutdown,console,stdin max_file=61440 max_stdin=61440\n");
    if (op == operation::open_console) {
        if (!shell.active && !user::transaction_absent(files)) return result::recovery;
        return shell.open(id) ? result::ok : result::unavailable;
    }
    if (!shell.park(id)) return result::busy;
    if (op == operation::shutdown) return files.sync() == 0 ? result::ok : result::io;
    if (!user::transaction_absent(files)) return result::recovery;
    if (runs_program(op)) {
        const auto status = execute(op, input, length, output);
        // A resident session may keep running after this reply. Commit a
        // completed child's writes before releasing the client.
        if ((status == result::ok || status == result::overflow) && files.sync()) {
            output.info = {};
            return result::io;
        }
        return status;
    }
    return transfer(op, length);
}

int serve() {
    if (!shell.begin() || !files.init()) return 1;
    // Device reset clears the host target. Finish optional setup before
    // advertising the command channel, including on the first resize.
    virtio_balloon::failed = !virtio_balloon::transport.initialize();
    if (!virtio_socket::connect(agent_port)) return 2;
    for (u64 expected = 1;; ++expected) {
        header request{};
        if (!virtio_socket::read(&request, sizeof(request), true) || !request.valid(expected) ||
            !virtio_socket::read(input, static_cast<u32>(request.length))) return 3;
        output.info = {};
        const auto op = static_cast<operation>(request.type);
        output.info.status = dispatch(op, static_cast<u32>(request.length), request.id);
        const u32 size = sizeof(reply) + output.info.output_bytes + output.info.error_bytes;
        const header answer{signature, version, request.type | response_bit, 0, request.id, size};
        if (!virtio_socket::write(&answer, sizeof(answer)) || !virtio_socket::write(&output, size)) return 4;
        // A lost wait or deadline may leave a child active. Never send a
        // synchronized shutdown acknowledgment in this case.
        if (runs_program(op) &&
            (output.info.status == result::timeout || output.info.status == result::io)) return 6;
        if (op == operation::shutdown && output.info.status != result::busy)
            return output.info.status == result::ok ? 0 : 5;
    }
}
}
}
extern "C" int xos_user_main(const xos::startup_info*) {
    const int result = xos::xew::serve();
    if (result) {
        xos::sdk::print("[xew] session failed phase=");
        xos::sdk::decimal(result);
        xos::sdk::print("\n");
    }
    xos::virtio_socket::close();
    return result;
}
