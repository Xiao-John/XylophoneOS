// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cstdio>
#include <cstring>
#include <string>

#include "../src/user/services/file_ui.cpp"

namespace {
std::string input, saved, output, document = "kept\n";
size_t cursor, fail_at;
size_t writes, first_write, write_limit = 256;
unsigned reads, recoveries, saves, failed_recoveries;
bool terminal_failed, failure_injected;
struct endless_read {};

bool renders(const std::string& bytes, const std::string& expected, size_t limit = 256) {
    if (bytes.size() > sizeof(xos::ui::editor_buffer)) return false;
    std::memcpy(xos::ui::editor_buffer, bytes.data(), bytes.size());
    writes = 0;
    write_limit = limit;
    output.clear();
    xos::ui::editor_print_range(0, static_cast<xos::u32>(bytes.size()));
    return output == expected;
}

bool prints(const std::string& commands, const std::string& expected) {
    input = commands + ":q\n";
    fail_at = std::string::npos;
    cursor = reads = 0;
    write_limit = 256;
    output.clear();
    try {
        xos::ui::edit("/document.txt");
        return output.find("| " + expected + "| :q\n") != std::string::npos;
    } catch (const endless_read&) { return false; }
}
}

namespace xos::sdk {
i64 syscall(u64 number, u64, u64 second, u64 third) {
    if (number == sys_handle_write) {
        if (++writes == 1) first_write = static_cast<size_t>(third);
        if (third > write_limit) third = write_limit;
        output.append(reinterpret_cast<const char*>(second), static_cast<size_t>(third));
        return static_cast<i64>(third);
    }
    if (number == sys_handle_read) {
        if (++reads > 200) throw endless_read{};
        if (!failure_injected && cursor == fail_at) {
            terminal_failed = failure_injected = true;
        }
        if (terminal_failed) return process_error_state;
        if (cursor == input.size()) return 0;
        *reinterpret_cast<char*>(second) = input[cursor++];
        return 1;
    }
    return 0;
}
}

namespace xos::user::shell_terminal {
bool needs_recovery() { return terminal_failed; }
i64 recover(const char*) {
    ++recoveries;
    if (recoveries <= failed_recoveries) return process_error_would_block;
    terminal_failed = false;
    return 57;
}
}

namespace xos::file {
i64 client::read_all(const char*, void* data, u32 capacity, u32& length) {
    if (document.size() > capacity) return -1;
    std::memcpy(data, document.data(), document.size());
    length = static_cast<u32>(document.size());
    return 0;
}
i64 client::replace(const char*, const void* data, u32 length) {
    saved.assign(static_cast<const char*>(data), length);
    ++saves;
    return 0;
}
}

int main() {
    const char* before_failure[] = {"added\npartial", ":r 1\nreplacement", ":i 1\ninsertion"};
    unsigned failures = 0;
    for (unsigned test = 0; test < 3; ++test) {
        input = before_failure[test];
        fail_at = input.size();
        input += ":wq\n";
        saved.clear(); output.clear(); cursor = 0;
        reads = recoveries = saves = 0;
        terminal_failed = failure_injected = false;
        failed_recoveries = test == 2 ? 2 : 0;
        bool passed = false;
        try {
            xos::ui::edit("/document.txt");
            passed = saved == (test == 0 ? "kept\nadded\n" : "kept\n") && saves == 1 &&
                     recoveries == failed_recoveries + 1 &&
                     output.find("buffer retained") != std::string::npos;
        } catch (const endless_read&) {}
        std::printf("editor recovery case %u: %s\n", test, passed ? "ok" : "FAIL");
        if (!passed) ++failures;
    }
    if (failures != 0) return 1;
    const std::string full(8192, 'a');
    if (!renders(full, full) || writes != 32 || first_write != 256) return 1;
    std::printf("editor full ASCII bytes=%zu writes=%zu\n", output.size(), writes);
    if (!renders(full, "", 0) || writes != 1) return 1;
    const std::string prefix(255, 'b');
    const std::string mixed = prefix + "文\n" + '\0' + "\r\x1b\x7f\xc2\x80\xff\xe4\xb8";
    const std::string escaped = prefix + "文\n\\x00\\x0D\\x1B\\x7F\\xC2\\x80\\xFF\\xE4\\xB8";
    if (!renders(mixed, escaped) || first_write != 255 || writes != 2 ||
        !renders(mixed, escaped, 1) || writes != escaped.size()) return 1;
    if (!renders(prefix + "\x1b", prefix + "\\x1B") || first_write != 255) return 1;
    document.clear();
    if (!prints(":p\n:p   \n:p 1\n", ":p\n| :p   \n| :p 1\n[edit] invalid range\n")) return 1;
    document = "first\n\nlast";
    if (!prints(":p\n:p 2 3\n:p 1\n", ":p\nfirst\n\nlast\n| :p 2 3\n2: \n3: last\n| :p 1\n1: first\n") ||
        !prints(":p 1 4\n:p 0\n:p 3 2\n", ":p 1 4\n[edit] invalid range\n| :p 0\n[edit] invalid range\n"
                "| :p 3 2\n[edit] invalid range\n")) return 1;
    document.assign(8192, '\n');
    std::string numbered = ":p 1 8192\n";
    for (unsigned i = 1; i <= 8192; ++i) numbered += std::to_string(i) + ": \n";
    if (!prints(":p 1 8192\n", numbered)) return 1;
    std::puts("editor batch and range output: ok");
    std::puts("FILE_UI_TERMINAL_CASES_PASSED=5");
    return 0;
}
