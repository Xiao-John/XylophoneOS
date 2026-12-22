// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/net_service_abi.hpp>
#include <xos/ipc_peer_budget_abi.hpp>

namespace xos::user::network {
struct readiness_page_owner {
    u64 grant = 0, map = 0;
    net2::readiness_page* page = nullptr;
    ipc_peer_budget_snapshot identity{};
    bool retiring = false;
};
struct readiness_page_api {
    void* context;
    i64 (*create)(void*, u32, readiness_page_owner&);
    i64 (*references)(void*, u64, u32&, u32&);
    i64 (*release)(void*, u64);
};
// A closed session does not prove its client released the read-only page.
// Keep owner/mapping and every original domain charge until reference evidence
// proves local release cannot leave a detached client-owned grant behind.
class readiness_page_pool {
public:
    void initialize(const readiness_page_api& api) { api_ = api; }
    readiness_page_owner* get(u32 token) {
        return token && token <= net2::client_sessions && pages_[token - 1].grant ? &pages_[token - 1] : nullptr;
    }
    i64 acquire(const ipc_peer_budget_snapshot& identity, u32& token) {
        token = 0; reap();
        if (!identity.peer_pid || identity.domain_count > ipc_peer_budget_max_domains) return net2::invalid;
        for (u32 domain = 0; domain < (identity.domain_count ? identity.domain_count : 1); ++domain) {
            const u64 id = identity.domain_count ? identity.domain_ids[domain] : 0;
            u32 used = 0;
            for (const auto& page : pages_) {
                if (!page.grant) continue;
                bool matches = !id && !page.identity.domain_count;
                for (u32 i = 0; i < page.identity.domain_count; ++i) matches |= page.identity.domain_ids[i] == id;
                used += matches;
            }
            if (used >= net2::sessions_per_domain) return net2::resources;
        }
        for (u32 slot = 0; slot < net2::client_sessions; ++slot) {
            auto& page = pages_[slot];
            if (page.grant) continue;
            page = {}; page.identity = identity;
            const i64 result = api_.create(api_.context, slot, page);
            if (result || !page.grant || !page.page) {
                if (page.grant) retire(slot + 1);
                else page = {};
                reap(); return result ? result : net2::resources;
            }
            token = slot + 1; return 0;
        }
        return net2::resources;
    }
    void retire(u32 token) {
        auto* page = get(token);
        if (!page) return;
        if (page->page) __atomic_store_n(&page->page->sequence, ~u64{0}, __ATOMIC_RELEASE);
        page->retiring = true;
    }
    void reap() {
        for (auto& page : pages_) {
            if (!page.grant || !page.retiring) continue;
            u32 holders = 0, mappings = 0;
            if (api_.references(api_.context, page.grant, holders, mappings) ||
                holders != 1 || mappings != (page.page ? 1u : 0u)) continue;
            // Mapping pins/continuations can still refuse the actual release.
            if (!api_.release(api_.context, page.grant)) page = {};
        }
    }
private:
    readiness_page_api api_{};
    readiness_page_owner pages_[net2::client_sessions]{};
};
}
