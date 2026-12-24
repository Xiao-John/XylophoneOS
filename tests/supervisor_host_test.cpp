// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cstdio>
#include <cstring>
#include <string>

#include "../src/user/programs/supervisor.cpp"

namespace {
xos::i64 spawn_result = 57;
xos::i64 publish_result;
unsigned spawn_calls;
unsigned failures;
std::string terminal;
xos::u64 write_limit = input_capacity;
unsigned backspace_writes;

void check(bool condition, const char* label) {
    std::printf("%s: %s\n", label, condition ? "ok" : "FAIL");
    if (!condition) ++failures;
}

void check_input() {
    char line[input_capacity];
    std::memset(line, 'x', sizeof(line) - 1);
    line[sizeof(line) - 1] = 0;
    redraw_input(line, input_capacity - 1, 0);
    std::printf("Home columns=%u backspace_writes=%u\n", input_capacity - 1, backspace_writes);
    check(backspace_writes == 8 && terminal == std::string("\rxsh> ") + line +
          "\x1b[K" + std::string(input_capacity - 1, '\b'), "full-line Home batches backspaces");
    terminal.clear();
    write_limit = 2;
    redraw_input("a你b", 5, 1);
    check(terminal == "\rxsh> a你b\x1b[K\b\b\b", "short writes and CJK columns");
    terminal.clear();
    redraw_input("abc", 3, 3);
    check(terminal == "\rxsh> abc\x1b[K", "end of line needs no backspaces");

    terminal.clear();
    write_limit = 0;
    redraw_input("abc", 3, 0);
    check(terminal.empty(), "zero-byte writes stop redraw");
    write_limit = input_capacity;
    remember_input(line, input_capacity - 1);
    check(equal(history_line(0), line), "history retains maximum length");
    constexpr unsigned total = 3 * history_capacity + 5;
    for (unsigned i = 0; i < total; ++i) {
        const int n = std::snprintf(line, sizeof(line), "command %u", i);
        remember_input(line, static_cast<u32>(n));
        remember_input(line, static_cast<u32>(n));
        remember_input("", 0);
    }
    bool ordered = history_count == history_capacity;
    for (unsigned i = 0; i < history_count; ++i) {
        std::snprintf(line, sizeof(line), "command %u", total - history_capacity + i);
        ordered = ordered && equal(history_line(i), line);
    }
    check(ordered, "ring wraps, drops oldest and ignores empty and adjacent repeats");
}
}

namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    if (number == sys_handle_write && first == 1) {
        const auto* text = reinterpret_cast<const char*>(second);
        if (third && text[0] == '\b') ++backspace_writes;
        if (third > write_limit) third = write_limit;
        terminal.append(text, static_cast<size_t>(third));
        return static_cast<i64>(third);
    }
    if (number == sys_image_info) {
        if (first == 0 || first > 2) return process_error_invalid;
        auto& info = *reinterpret_cast<image_info*>(second);
        info = {};
        std::strcpy(info.name, first == 1 ? "audio_service" : "audio_tone");
        info.size = 1;
        return 0;
    }
    if (number == sys_image_read) {
        const auto& request = *reinterpret_cast<const image_read_request*>(second);
        *reinterpret_cast<u8*>(request.destination) = 0x42;
        return 1;
    }
    if (number == sys_process_wait) return process_error_would_block;
    if (number == sys_clock_monotonic) return 1000000000;
    if (number == sys_pio_grant) return 0;
    return process_error_invalid;
}

i64 spawn_image_options(u32 image, u32 argc, const char* const*, const spawn_options& options) {
    ++spawn_calls;
    check(image == 1 && argc == 3 && options.delegate_spawn_depth == 2,
          "audio service launch retains arguments and delegation");
    check(options.stdio[0] == -2 && options.stdio[1] == -2 && options.stdio[2] == -2,
          "audio service launch closes stdio");
    return spawn_result;
}
}

namespace xos::file {
bool client::init() { return true; }
i64 client::replace(const char*, const void*, u32) { return publish_result; }
}

int main() {
    check_input();
    check(ensure_audio_service(true) == 0 && audio_service_pid == 57 && spawn_calls == 1,
          "new audio service reports success");
    check(ensure_audio_service(true) == 0 && spawn_calls == 1,
          "running audio service reports success without respawn");
    audio_service_pid = 0;
    spawn_result = xos::process_error_resources;
    check(ensure_audio_service(true) == spawn_result && audio_service_pid == 0,
          "failed audio launch preserves error");
    check(ensure_audio_service() == xos::process_error_would_block && spawn_calls == 2,
          "failed audio launch backs off");
    spawn_result = 58;
    check(ensure_audio_service(true) == 0 && audio_service_pid == 58 && spawn_calls == 3,
          "forced audio restart reports success");
    audio_service_pid = 0;
    publish_result = static_cast<xos::i64>(xos::file::status::io);
    check(ensure_audio_service(true) == publish_result && spawn_calls == 3,
          "worker publish error prevents launch");
    check(builtin_named("display-start"), "type recognizes display-start");
    check(builtin_named("interactium-start"), "type recognizes interactium-start");
    check(!builtin_named("missing-program"), "type still resolves external names");
    if (failures != 0) return 1;
    std::printf("SUPERVISOR_CASES_PASSED=15\n");
    return 0;
}
