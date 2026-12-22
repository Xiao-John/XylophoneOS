// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "network/readiness_pages.hpp"
#include <cassert>
#include <cstdio>
using namespace xos;
using namespace xos::user::network;
struct fixture {
    struct reference { u32 holders = 2, mappings = 2; bool busy = false; } refs[32]{};
    net2::readiness_page memory[net2::client_sessions]{};
    u64 next = 1;
    u32 releases = 0;
    readiness_page_pool pool;
    fixture() {
        pool.initialize({this,
            [](void* context, u32 slot, readiness_page_owner& page) -> i64 {
                auto& self = *static_cast<fixture*>(context); page.grant = self.next++;
                page.map = page.grant; self.memory[slot] = {}; page.page = &self.memory[slot]; return 0;
            },
            [](void* context, u64 grant, u32& holders, u32& mappings) -> i64 {
                auto& reference = static_cast<fixture*>(context)->refs[grant];
                holders = reference.holders; mappings = reference.mappings; return 0;
            },
            [](void* context, u64 grant) -> i64 {
                auto& self = *static_cast<fixture*>(context);
                if (self.refs[grant].busy) return -114;
                ++self.releases; self.refs[grant] = {}; return 0;
            }});
    }
    ipc_peer_budget_snapshot identity(u64 pid, u64 root) {
        ipc_peer_budget_snapshot result{}; result.peer_pid = pid; result.image_generation = 1;
        result.domain_count = 2; result.domain_ids[0] = root; result.domain_ids[1] = root + pid;
        return result;
    }
};
int main() {
    fixture f; u32 tokens[4]{};
    for (u32 i = 0; i < 4; ++i) {
        assert(!f.pool.acquire(f.identity(i + 1, 100), tokens[i]));
        f.pool.retire(tokens[i]);
        assert(f.pool.get(tokens[i])->page->sequence == ~u64{0});
    }
    u32 denied = 0;
    assert(f.pool.acquire(f.identity(5, 100), denied) == net2::resources && !denied && !f.releases);
    u32 other = 0; assert(!f.pool.acquire(f.identity(6, 300), other));
    const auto first = f.pool.get(tokens[0])->grant;
    f.refs[first].holders = 1; f.pool.reap();
    assert(f.pool.get(tokens[0]) && !f.releases); // An external mapping still exists.
    f.refs[first].mappings = 1; f.refs[first].busy = true; f.pool.reap();
    assert(f.pool.get(tokens[0]) && !f.releases); // Actual kernel release veto retains charge.
    f.refs[first].busy = false; f.pool.reap();
    assert(!f.pool.get(tokens[0]) && f.releases == 1);
    assert(!f.pool.acquire(f.identity(5, 100), denied) && f.pool.get(denied)->grant != first);
    assert(f.pool.get(other) && !f.pool.get(other)->retiring);
    std::puts("PASS readiness retirement: original tree charge, external holders/maps, busy release and other-tree progress");
}
