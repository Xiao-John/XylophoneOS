// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/execution_domain_abi.hpp>

namespace xos::mwh {

// A failed single-page protect/remove restores the VMA and old translation
// before returning resources. A new invocation must acquire its own ticket.
// Never repeat a map, a copy, or a successful change, even for a partial range.
template<class invoke, class before_retry>
i64 update_page(const execution_domain::request& request, invoke submit, before_retry recover) {
    using namespace execution_domain;
    const i64 first = submit(request);
    if (first != static_cast<i64>(result::resources) ||
        (request.action != operation::page_protect && request.action != operation::page_remove))
        return first;
    if (!recover()) return first;
    return submit(request);
}
}
