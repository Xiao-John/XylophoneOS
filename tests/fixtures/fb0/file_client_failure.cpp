// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Host-only production-client check: broken reply routes and rejected sends.
#include <xos/file_client.hpp>
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>
#include <cassert>
#include <cstdio>

static xos::u64 caller_pid = 42;
static unsigned sends, receives, waits;
static bool fail_send;

namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    if (number == 6) return static_cast<i64>(caller_pid);
    if (number == sys_ipc_handles) {
        auto* handles = reinterpret_cast<u32*>(first);
        handles[0] = 12; handles[1] = 13;
        return 0;
    }
    if (number == 4) { ++sends; return fail_send ? -1 : 0; }
    if (number == 5) { ++receives; return process_error_would_block; }
    if (number == sys_ipc_wait) {
        assert(first == 13 && second == static_cast<u64>(ipc_wait_mode::file_reply_until));
        assert(third == thread_deadline_infinite);
        ++waits;
        return pipe_error_broken;
    }
    assert(false);
    return -1;
}
}

int main() {
    xos::file::client client{}, another{};
    assert(client.init() && another.init());
    const auto broken = client.ping();
    assert(broken == static_cast<xos::i64>(xos::file::status::io));
    assert(sends == 1 && receives == 1 && waits == 1);
    assert(client.init() && another.init());
    assert(client.abort_replace() == broken && another.ping() == broken && sends == 1);
    // A distinct process has its own fallback failure state. Its rejected send
    // must return without waiting for a response to an unqueued request.
    ++caller_pid;
    fail_send = true;
    xos::file::client fresh{};
    assert(fresh.init());
    const auto failed = fresh.ping();
    assert(failed == static_cast<xos::i64>(xos::file::status::io));
    assert(sends == 2 && receives == 1 && waits == 1);
    std::printf("PASS IPC broken route poisons without cleanup replay; rejected send=%lld\n",
                static_cast<long long>(failed));
}
