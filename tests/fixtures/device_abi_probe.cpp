// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Header/authority probe for the callable sys_device backend. No hardware
// claim is made by this ordinary unprivileged process.
#include <xos/device_abi.hpp>
using namespace xos;


static i64 device_call(u64 request) {
    register long rax __asm__("rax") = 112;
    register unsigned long rdi __asm__("rdi") = request;
    register unsigned long rsi __asm__("rsi") = 0;
    register unsigned long rdx __asm__("rdx") = 0;
    long result;
    __asm__ volatile("int $0x80" : "+a"(rax) : "D"(rdi), "S"(rsi), "d"(rdx) : "rcx", "r11", "memory");
    result = rax;
    return result;
}
static void emit(const char* text) {
    unsigned long n = 0; while (text[n]) { ++n; }
    register long rax __asm__("rax") = 1;
    register const void* rdi __asm__("rdi") = text;
    register unsigned long rsi __asm__("rsi") = n;
    __asm__ volatile("int $0x80" : "+a"(rax) : "D"(rdi), "S"(rsi) : "memory");
}
static bool expect(const char* name, i64 got, i64 wanted) {
    if (got == wanted) { return true; }
    emit("DEVICE_ABI_PROBE_FAIL "); emit(name); emit(" got=");
    char buffer[16]; int index = 15; buffer[index--] = 0;
    unsigned long magnitude = static_cast<unsigned long>(got < 0 ? -got : got);
    do { buffer[index--] = static_cast<char>('0' + magnitude % 10); magnitude /= 10; } while (magnitude && index > 0);
    if (got < 0) { buffer[index--] = '-'; }
    emit(buffer + index + 1); emit("\n"); return false;
}

int main() {
    alignas(8) static unsigned char storage[64];
    auto* request = reinterpret_cast<xos::device_request*>(storage);
    device_grant_input grant{1, 1, device_right_query, 0};
    device_output output{};
    bool ok = true;
    auto reset = [&]() {
        *request = xos::device_request{};
        request->version = 1; request->size = sizeof(xos::device_request);
        request->operation = xos::device_operation::grant;
        request->input_address = reinterpret_cast<u64>(&grant); request->input_length = sizeof(grant);
        request->output_address = reinterpret_cast<u64>(&output); request->output_length = sizeof(output);
    };
    reset(); request->version = 2;
    ok &= expect("bad_version", device_call(reinterpret_cast<u64>(request)), xos::device_invalid);
    reset(); request->size = 63;
    ok &= expect("bad_size", device_call(reinterpret_cast<u64>(request)), xos::device_invalid);
    reset(); request->reserved = 1;
    ok &= expect("bad_reserved", device_call(reinterpret_cast<u64>(request)), xos::device_invalid);
    reset(); request->flags = 1;
    ok &= expect("bad_flags", device_call(reinterpret_cast<u64>(request)), xos::device_invalid);
    reset(); request->operation = static_cast<xos::device_operation>(999);
    ok &= expect("bad_op", device_call(reinterpret_cast<u64>(request)), xos::device_invalid);
    reset(); request->deadline_ns = 1;
    ok &= expect("deadline_on_query", device_call(reinterpret_cast<u64>(request)), xos::device_invalid);
    ok &= expect("unaligned_request", device_call(reinterpret_cast<u64>(request) + 1), xos::device_invalid);
    reset(); request->input_address = 8;
    ok &= expect("unreadable_input", device_call(reinterpret_cast<u64>(request)), xos::device_fault);
    reset();
    ok &= expect("ordinary_process_cannot_grant", device_call(reinterpret_cast<u64>(request)), xos::device_denied);
    reset(); request->input_length -= 8;
    ok &= expect("wrong_substructure_size", device_call(reinterpret_cast<u64>(request)), xos::device_invalid);
    reset(); request->output_length -= 8;
    ok &= expect("short_output_no_grant", device_call(reinterpret_cast<u64>(request)), xos::device_invalid);
    reset(); request->operation = device_operation::bootstrap_claim;
    request->input_address = 0; request->input_length = 0;
    ok &= expect("ordinary_process_cannot_claim_bootstrap_device", device_call(reinterpret_cast<u64>(request)), device_denied);
    request->object_token = 1;
    ok &= expect("bootstrap_claim_has_no_caller_token", device_call(reinterpret_cast<u64>(request)), device_invalid);
    request->object_token = 0; request->input_address = reinterpret_cast<u64>(&grant); request->input_length = sizeof(grant);
    ok &= expect("bootstrap_claim_has_no_caller_identity", device_call(reinterpret_cast<u64>(request)), device_invalid);
    if (!ok) { emit("DEVICE_ABI_PROBE done_with_failures\n"); return 1; }
    emit("DEVICE_ABI_PROBE ok\n"); return 0;
}
