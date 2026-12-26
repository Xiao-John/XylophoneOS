// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "vm2/file_pager_fixture.hpp"

namespace {
using namespace pager_fixture;

void close(u32 handle) { expect(sdk::syscall(sys_pipe_close, handle), 0, "pipe_close"); }
void gate_long(file::client& files, const char* path) {
    const u64 deadline = now() + 120'000'000'000ull;
    for (;;) {
        u32 size = 0, version = 0;
        const i64 result = files.stat(path, size, version);
        if (!result) return;
        if (result != static_cast<i64>(file::status::not_found) || now() >= deadline) fail("gate", result);
        expect(sdk::syscall(sys_sleep_until, now() + 20'000'000), 0, "gate_sleep");
    }
}
void rejected() {
    pipe_handles output{0x11223344, 0x55667788};
    const auto result = sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&output));
    expect(result, process_error_resources, "capacity_rejection");
    need(output.read_token == 0x11223344 && output.write_token == 0x55667788,
         "rejected_output_unchanged");
}
void work(const char* path) {
    file::client files{}; need(files.init(), "files_init");
    pipe_handles pipes[8]{};
    for (u32 i = 0; i < 8; ++i) {
        expect(sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&pipes[i])), 0, "create");
        char input = static_cast<char>('A' + i), output = 0;
        expect(sdk::syscall(sys_pipe_write, pipes[i].write_token, reinterpret_cast<u64>(&input), 1), 1, "write");
        expect(sdk::syscall(sys_pipe_read, pipes[i].read_token, reinterpret_cast<u64>(&output), 1), 1, "read");
        need(input == output, "data");
    }
    rejected();
    receipt("F23_PIPE_READY", sdk::pid(), 8);
    gate_long(files, path);
    for (u32 i = 0; i < 8; ++i) {
        if (i == 7) {
            close(pipes[i].read_token);
            char byte = 'X';
            expect(sdk::syscall(sys_pipe_write, pipes[i].write_token, reinterpret_cast<u64>(&byte), 1),
                   pipe_error_broken, "last_reader_epipe");
            close(pipes[i].write_token);
        } else {
            close(pipes[i].write_token);
            char byte = 'X';
            expect(sdk::syscall(sys_pipe_read, pipes[i].read_token, reinterpret_cast<u64>(&byte), 1), 0,
                   "last_writer_eof");
            close(pipes[i].read_token);
        }
    }
    receipt("F23_PIPE_DRAINED", sdk::pid(), 8);
}
void probe(bool allowed) {
    if (!allowed) rejected();
    else {
        for (u32 round = 0; round < 3; ++round) {
            pipe_handles handles{};
            expect(sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&handles)), 0, "independent_create");
            close(handles.read_token); close(handles.write_token);
        }
    }
    receipt("F23_PIPE_PROBE", sdk::pid(), allowed ? 1 : 0);
}
void owner_exit() {
    process_budget_snapshot before{};
    expect(sdk::query_process_budget(sdk::pid(), before), 0, "owner_budget_before");
    process_budget_vector limit{2, before.attributed.pages * 2 + 512, 2, 4, 2, 1};
    expect(sdk::set_process_budget(sdk::pid(), limit), 0, "owner_budget_set");
    pipe_handles held{};
    expect(sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&held)), 0, "owner_create");
    const i64 child = sdk::syscall(sys_process_fork_prepare);
    if (child < 0) fail("owner_fork_prepare", child);
    if (child > 0) {
        file::client files{}; need(files.init(), "owner_files_init");
        i64 status = static_cast<i64>(file::status::would_block);
        const u64 deadline = now() + long_timeout;
        while (status == static_cast<i64>(file::status::would_block) && now() < deadline) {
            status = files.clone_session(static_cast<u64>(child));
            if (status == static_cast<i64>(file::status::would_block)) sdk::yield();
        }
        expect(status, 0, "owner_clone_files");
        expect(sdk::syscall(sys_process_fork_commit, static_cast<u64>(child)), 0, "owner_fork_commit");
        receipt("F23_PIPE_OWNER_CHILD", sdk::pid(), static_cast<u64>(child));
        return; // Process teardown closes only the creator's references.
    }
    file::client files{}; need(files.init(), "alias_files_init");
    gate_long(files, "/powner");
    process_budget_snapshot after{};
    expect(sdk::query_process_budget(sdk::pid(), after), 0, "alias_budget_after_owner_exit");
    need(after.usage.processes == 1 && after.usage.pipes == 1, "orphan_keeps_original_budget");
    rejected();
    close(held.read_token);
    rejected();
    close(held.write_token);
    expect(sdk::query_process_budget(sdk::pid(), after), 0, "alias_budget_after_last_close");
    need(after.usage.pipes == 0, "orphan_last_alias_credit_returned");
    receipt("F23_PIPE_OWNER_DONE", sdk::pid(), 0);
}
void quota() {
    process_budget_snapshot before{};
    expect(sdk::query_process_budget(sdk::pid(), before), 0, "budget_before");
    process_budget_vector limit{1, before.attributed.pages + 64, 1,
                                before.attributed.ipc_objects, before.attributed.names, 1};
    expect(sdk::set_process_budget(sdk::pid(), limit), 0, "set_one_pipe_budget");
    pipe_handles held{};
    expect(sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&held)), 0, "budget_first");
    rejected();
    close(held.read_token);
    rejected(); // One surviving alias still owns the original domain credit.
    close(held.write_token);
    expect(sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&held)), 0, "budget_recycled");
    close(held.read_token); close(held.write_token);
    process_budget_snapshot after{};
    expect(sdk::query_process_budget(sdk::pid(), after), 0, "budget_after");
    need(after.usage.pipes == 0, "budget_credit_recovered");
    receipt("F23_PIPE_BUDGET", sdk::pid(), 1);
}
}
extern "C" int xos_user_main(const xos::startup_info* startup) {
    need(startup && startup->argc == 3, "arguments");
    const auto args = reinterpret_cast<const char* const*>(startup->argv);
    if (sdk::equal(args[1], "hold")) work(args[2]);
    else if (sdk::equal(args[1], "probe")) probe(sdk::equal(args[2], "allow"));
    else if (sdk::equal(args[1], "quota")) quota();
    else if (sdk::equal(args[1], "owner")) owner_exit();
    else fail("mode");
    return 0;
}
