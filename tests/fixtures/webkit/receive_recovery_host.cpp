// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Compile the patch's actual receive/abort methods. WebCore ownership and
// mapping types are parse-only substitutes: every case ends before mapping.
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <utility>
#include <vector>
#include <xos/ipc_v1.hpp>
#include <xos/thread_core.hpp>

#define OS(name) 1
template<class T> using RefPtr = std::shared_ptr<T>;
template<class T> struct Ref { T& value; };
template<class T> Ref(T&) -> Ref<T>;
template<class T> RefPtr<T> adoptRef(T& value) { return RefPtr<T>(&value); }
namespace WTF { using std::move; }
namespace WebCore {
enum class SharedMemoryProtection : bool { ReadOnly, ReadWrite };
struct xos_memory_grant { xos_memory_grant(uint64_t, bool, bool) {} };
class SharedMemoryHandle {
public:
    struct Type { Type(Ref<xos_memory_grant>, SharedMemoryProtection) {} };
    SharedMemoryHandle(Type&&, uint64_t) {}
};
class SharedMemory {
public:
    static RefPtr<SharedMemory> map(SharedMemoryHandle&&, SharedMemoryProtection) {
        assert(!"mapping is outside this receipt recovery fixture"); return nullptr;
    }
};
}
#include "receipt_under_test.hpp"

namespace {
struct packet { uint32_t magic; uint8_t version, step, protection, reserved; uint64_t exchange, grant, size; };
static_assert(sizeof(packet) == 32);
std::vector<packet> incoming;
xos::u64 now, permit, receipt, next_permit = 1, authorized_buffer;
unsigned finishes, authorizations, reads, sends, releases, closes, finish_failures;
xos::i64 release_failure;
bool route_closed, held_reference;
void reset(bool delegated = true) {
    now = 100; permit = receipt = authorized_buffer = 0;
    finishes = authorizations = reads = sends = releases = closes = finish_failures = 0;
    release_failure = 0; route_closed = held_reference = false;
    incoming = {{0x314d5358, 2, 1, 0, 0, 77, 991, 4096}};
    if (delegated) incoming.push_back({0x314d5358, 2, 6, 0, 0, 77, 991, 4096});
}
}
namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    if (number == sys_clock_monotonic) return now;
    if (number == sys_sleep_until) { now = first; return 0; }
    if (number == sys_ipc_endpoint) {
        if (first == static_cast<u64>(ipc_endpoint_action::query_peer)) {
            if (route_closed) return process_error_denied;
            *reinterpret_cast<u64*>(third) = 42; return 0;
        }
        assert(first == static_cast<u64>(ipc_endpoint_action::close));
        ++closes; route_closed = true; return 0;
    }
    if (number == 4) {
        assert(!route_closed && first == 11 && third == sizeof(packet));
        const auto& value = *reinterpret_cast<const packet*>(second);
        assert(value.step == 5 && permit && value.exchange == 77);
        receipt = 991; held_reference = true; ++sends; return 0;
    }
    if (number == 5) {
        assert(!route_closed && first == 12 && third == sizeof(packet));
        ++reads;
        if (incoming.empty()) return process_error_would_block;
        std::memcpy(reinterpret_cast<void*>(second), &incoming.front(), sizeof(packet));
        incoming.erase(incoming.begin()); return sizeof(packet);
    }
    assert(number == sys_ipc_v1 && !third);
    if (first == static_cast<u64>(ipc_v1_action::grant_release)) {
        assert(reinterpret_cast<ipc_v1_object_close*>(second)->handle == 991 && held_reference);
        if (release_failure) return release_failure;
        held_reference = false; ++releases; return 0;
    }
    assert(first == static_cast<u64>(ipc_v1_action::delegation_authorize));
    auto& request = *reinterpret_cast<ipc_v1_delegation_authorize*>(second);
    if (!request.mode) {
        assert(!permit && request.source_pid == 42 && request.source_handle == 991 &&
               request.object_kind == 4 && request.rights == 1);
        request.authorization_id = permit = next_permit++; authorized_buffer = second;
        ++authorizations; return 0;
    }
    assert(request.mode == 1 && request.authorization_id == permit && second == authorized_buffer &&
           !request.source_pid && !request.source_handle && !request.badge &&
           !request.object_kind && !request.rights && !request.handle_out);
    ++finishes;
    if (finish_failures) { --finish_failures; return static_cast<i64>(ipc_v1_error::address); }
    request.handle_out = receipt; permit = receipt = 0; return 0;
}
}

int main() {
    using namespace WebCore;
    const xos_shared_memory_route route{{11, 12}, 42, 77};
    reset();
    {
        xos_memory_receive_state state(route); finish_failures = 2;
        assert(!xos_memory_loan::receive(state, SharedMemoryProtection::ReadOnly, now + 1'000'000));
        const auto original_id = permit;
        const auto original_reads = reads, original_sends = sends;
        assert(original_id && state.pending_cleanup() && route_closed && closes == 2 && held_reference);
        assert(!xos_memory_loan::receive(state, SharedMemoryProtection::ReadOnly, now + 1'000'000));
        assert(permit == original_id && state.pending_cleanup() && reads == original_reads &&
               sends == original_sends && authorizations == 1 && finishes == 2);
        release_failure = static_cast<xos::i64>(xos::ipc_v1_error::resources);
        assert(state.abort() == xos_loan_result::exchange_unconfirmed && !permit &&
               state.pending_cleanup() && held_reference && !releases);
        release_failure = 0;
        assert(state.abort() == xos_loan_result::ok && !state.pending_cleanup() && !held_reference && releases == 1);
        assert(!xos_memory_loan::receive(state, SharedMemoryProtection::ReadOnly, now + 1'000'000));
        assert(reads == original_reads && sends == original_sends && authorizations == 1 && closes == 2);
    }
    reset(false);
    {
        xos_memory_receive_state state(route);
        assert(!xos_memory_loan::receive(state, SharedMemoryProtection::ReadOnly, now + 1'000'000));
        assert(route_closed && !permit && !held_reference && !state.pending_cleanup() && releases == 1);
    }
    reset();
    {
        auto wrong = route; wrong.expected_peer = 999;
        xos_memory_receive_state state(wrong);
        assert(!xos_memory_loan::receive(state, SharedMemoryProtection::ReadOnly, now + 1'000'000));
        assert(!reads && !sends && !authorizations && !closes && !route_closed);
    }
    std::puts("PASS WebKit patch receive recovery: retained id, retry only aborts, deferred release, lost reply, unauthenticated route unchanged");
}
