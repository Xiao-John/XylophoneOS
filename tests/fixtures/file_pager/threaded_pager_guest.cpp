// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../vm2/file_pager_fixture.hpp"
#include <xos/thread_core.hpp>

namespace {
using namespace pager_fixture;
constexpr char name[] = "f22_threaded_pager";
constexpr u64 bytes = 2 * page_bytes;
constexpr u64 private_address = address + 16 * page_bytes;
alignas(page_bytes) u8 source[bytes];
u32 start_word;
struct work { u32 index; bool private_mapping; } arguments[3];

thread_stats stats() {
    thread_stats result{};
    expect(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&result)), 0, "threaded_stats");
    return result;
}

u64 worker(void* raw) {
    const auto& argument = *static_cast<work*>(raw);
    while (!__atomic_load_n(&start_word, __ATOMIC_ACQUIRE)) {
        const i64 result = thread::wait(&start_word, 0, now() + long_timeout);
        need(!result || result == thread_value_changed, "threaded_start_wait");
    }
    const u64 page = argument.index == 2 ? 1 : 0;
    const u64 offset = page * page_bytes + 17 + argument.index;
    const auto* location = reinterpret_cast<const volatile u8*>((argument.private_mapping ? private_address : address) + offset);
    const u64 sentinel = 0x1234abc000000000ull + argument.index;
    u64 preserved = sentinel;
    u8 observed = 0;
    // The cold load faults with a meaningful RAX value unrelated to a syscall.
    __asm__ volatile("movb (%2), %1" : "+a"(preserved), "=c"(observed) : "r"(location) : "memory");
    need(preserved == sentinel && observed == expected_byte(offset), "threaded_exception_frame_and_bytes");
    if (argument.private_mapping)
        *reinterpret_cast<volatile u8*>(private_address + offset) = static_cast<u8>(0xa0 + argument.index);
    return preserved;
}

void start_workers(u64 (&ids)[3], bool private_mapping) {
    __atomic_store_n(&start_word, 0u, __ATOMIC_RELEASE);
    for (u32 i = 0; i < 3; ++i) {
        arguments[i] = {i, private_mapping};
        expect(thread::create(ids[i], worker, &arguments[i], thread_stack_min), 0, "threaded_create_worker");
    }
}
void finish_workers(u64 (&ids)[3]) {
    __atomic_store_n(&start_word, 1u, __ATOMIC_RELEASE);
    need(thread::wake(&start_word, 3) >= 0, "threaded_start_workers");
    for (u32 i = 0; i < 3; ++i) {
        u64 result = 0;
        expect(thread::join(ids[i], result), 0, "threaded_join_worker");
        need(result == 0x1234abc000000000ull + i, "threaded_worker_result");
    }
}

void reservation_limit() {
    const auto before = stats();
    thread_prepare_request request{{thread_abi_version, sizeof(request), 0}, thread_stack_min, page_bytes, 0};
    thread_reservation reservations[7]{};
    for (auto& reservation : reservations)
        expect(sdk::syscall(sys_thread_prepare, reinterpret_cast<u64>(&request), reinterpret_cast<u64>(&reservation)),
               0, "threaded_reserve_eighth_consumer");
    thread_reservation extra{};
    expect(sdk::syscall(sys_thread_prepare, reinterpret_cast<u64>(&request), reinterpret_cast<u64>(&extra)),
           process_error_resources, "threaded_ninth_consumer_rejected");
    need(!extra.tid, "threaded_failed_prepare_preserves_output");
    for (const auto& reservation : reservations)
        expect(sdk::syscall(sys_thread_abort, reservation.tid), 0, "threaded_abort_reservation");
    need(stats().process_user_pages == before.process_user_pages, "threaded_abort_reclaims_pages");
    receipt("F22_THREADED_LIMIT", sdk::pid(), 8);
}

u64 obtain(ipc_channel channel, u64 provider, u64 offered) {
    u64 permission = 0;
    expect(ipc_v1::delegation_authorize(provider, ipc_v1_object_kind::endpoint, call_right,
           permission, offered, badge), 0, "threaded_authorize_pager");
    send(channel, cookie);
    const u64 alias = receive(channel);
    u64 confirmed = 0;
    expect(ipc_v1::delegation_finish(permission, confirmed), 0, "threaded_finish_pager_offer");
    need(confirmed == alias, "threaded_owned_pager_handle");
    return alias;
}

void consumer(u64 provider, u64 offered) {
    ipc_channel channel{};
    expect(sdk::ipc_name_connect(name, channel), 0, "threaded_connect");
    u64 peer = 0;
    expect(sdk::ipc_endpoint_peer(channel.receive, peer), 0, "threaded_provider_identity");
    need(peer == provider, "threaded_expected_provider");
    const auto before = stats();
    const u64 first = obtain(channel, provider, offered);
    expect(sdk::vm_map_pager_shared(address, bytes, first, cookie, long_timeout), static_cast<i64>(address), "threaded_map_before_profile");
    expect(thread::configure(16), 0, "threaded_profile_after_mapping");
    reservation_limit();
    send(channel, badge);
    u64 ids[3]{};
    start_workers(ids, false);
    finish_workers(ids);
    need(stats().process_user_pages == before.process_user_pages + 2, "threaded_shared_two_resident_pages");
    receipt("F22_THREADED_SHARED", sdk::pid(), 3);

    // The second binding is installed while three prepared/running workers
    // already share the consumer. They wait only on ordinary resident memory.
    start_workers(ids, true);
    const u64 second = obtain(channel, provider, receive(channel));
    expect(sdk::vm_map_pager_private(private_address, bytes, second, cookie, long_timeout),
           static_cast<i64>(private_address), "threaded_map_existing_workers");
    send(channel, badge);
    finish_workers(ids);
    for (u32 i = 0; i < 3; ++i) {
        const u64 offset = (i == 2 ? page_bytes : 0) + 17 + i;
        need(*reinterpret_cast<const volatile u8*>(private_address + offset) == static_cast<u8>(0xa0 + i), "threaded_private_writes_visible");
        need(*reinterpret_cast<const volatile u8*>(address + offset) == expected_byte(offset), "threaded_shared_source_unchanged");
    }
    need(stats().process_user_pages == before.process_user_pages + 4, "threaded_private_two_resident_pages");
    receipt("F22_THREADED_PRIVATE", sdk::pid(), 3);
    expect(sdk::vm_unmap_pager(address, bytes), 0, "threaded_unmap_shared");
    expect(sdk::vm_unmap_pager(private_address, bytes), 0, "threaded_unmap_private");
    need(stats().process_user_pages == before.process_user_pages, "threaded_exact_page_reclamation");
    send(channel, 99);
    // Keep the consumer alive until the provider consumes our final request
    // and closes its channel. An unread final reply is discarded by exit.
    const i64 ended = sdk::ipc_wait_until(channel.receive, ipc_wait_mode::receive, now() + long_timeout);
    need(ended == ipc_error_broken || ended == process_error_invalid, "threaded_provider_released_pin");
    receipt("F22_THREADED_CLIENT_DONE", sdk::pid(), 0);
}

void delegate(ipc_channel channel, u64 endpoint, u64 consumer_pid) {
    need(receive(channel) == cookie, "threaded_consumer_permission");
    u64 alias = 0;
    expect(ipc_v1::endpoint_delegate(endpoint, consumer_pid, badge, call_right, alias), 0, "threaded_delegate");
    send(channel, alias);
    need(receive(channel) == badge, "threaded_mapping_installed");
}
void supply_three(u64 endpoint, u64 grant) {
    u64 tokens[3]{}, pages[3]{};
    u32 duplicate = 3, first = 3, other = 3;
    for (u32 i = 0; i < 3; ++i) {
        ipc_v1_page_fault_message fault{}; u64 incoming_badge = 0;
        expect(ipc_v1::pager_receive(endpoint, fault, tokens[i], incoming_badge, now() + long_timeout), 0, "threaded_receive_three_faults");
        need(fault.backing_cookie == cookie && incoming_badge == badge && fault.page_index < 2 && fault.deadline_ns > now(), "threaded_fault_identity");
        pages[i] = fault.page_index;
        if (pages[i]) other = i;
        else if (first == 3) first = i;
        else duplicate = i;
    }
    need(first < 3 && duplicate < 3 && other < 3, "threaded_same_and_different_pages");
    expect(ipc_v1::pager_supply_grant(tokens[first], grant, 0), 0, "threaded_supply_same_page_once");
    expect(ipc_v1::pager_supply_grant(tokens[duplicate], grant, 0), static_cast<i64>(ipc_v1_error::stale_token), "threaded_sibling_token_consumed");
    expect(ipc_v1::pager_supply_grant(tokens[other], grant, 1), 0, "threaded_supply_different_page");
}

void provider(const char* path) {
    file::client files; need(files.init(), "threaded_files");
    u32 handle = 0, size = 0, version = 0;
    expect(files.open(path, file::read_only, handle, size, version), 0, "threaded_open_source");
    file::retained_page_source pin(files);
    expect(pin.retain(handle), 0, "threaded_pin_source");
    expect(files.close(handle), 0, "threaded_close_source_description");
    need(size == bytes && pin.size() == bytes, "threaded_source_size");
    for (u32 page = 0; page < 2; ++page)
        expect(pin.read_page(page * page_bytes, source + page * page_bytes), page_bytes, "threaded_source_page");
    u64 grant = 0, length = 0;
    expect(ipc_v1::grant_create(reinterpret_cast<u64>(source), bytes,
           static_cast<u32>(ipc_v1_grant_right::read_mapping) | static_cast<u32>(ipc_v1_grant_right::manage), grant, length),
           0, "threaded_immutable_grant");
    need(length == bytes, "threaded_grant_length");
    u64 endpoints[2]{};
    expect(ipc_v1::pager_endpoint_create(endpoints[0]), 0, "threaded_create_first_endpoint");
    expect(thread::enable(), thread_error_unsupported, "threaded_provider_stays_single_threaded");
    expect(sdk::ipc_name_publish(name), 0, "threaded_publish");
    receipt("F22_THREADED_READY", sdk::pid(), endpoints[0]);
    ipc_channel channel{};
    expect(sdk::ipc_name_accept(channel), 0, "threaded_accept");
    u64 consumer_pid = 0;
    expect(sdk::ipc_endpoint_peer(channel.receive, consumer_pid), 0, "threaded_consumer_identity");
    delegate(channel, endpoints[0], consumer_pid);
    supply_three(endpoints[0], grant);
    expect(ipc_v1::pager_endpoint_create(endpoints[1]), 0, "threaded_create_second_endpoint");
    send(channel, endpoints[1]);
    delegate(channel, endpoints[1], consumer_pid);
    supply_three(endpoints[1], grant);
    need(receive(channel) == 99, "threaded_consumer_unmapped");
    expect(ipc_v1::grant_release(grant), 0, "threaded_release_grant");
    expect(pin.close(), 0, "threaded_release_source_pin");
    expect(sdk::ipc_name_unpublish(name), 0, "threaded_unpublish");
    receipt("F22_THREADED_PROVIDER_DONE", sdk::pid(), 6);
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace pager_fixture;
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    if (startup->argc == 3 && sdk::equal(argv[1], "provider")) provider(argv[2]);
    else if (startup->argc == 4 && sdk::equal(argv[1], "consumer")) consumer(parse(argv[2]), parse(argv[3]));
    else fail("threaded_arguments");
    return 0;
}
