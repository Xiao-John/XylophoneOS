// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/file_client.hpp>

namespace xos::user {
// A failed lookup cannot establish that a transaction is absent.
inline bool transaction_absent(file::client& files) {
    u32 size, attributes;
    constexpr auto absent = static_cast<i64>(file::status::not_found);
    return files.stat_info("/var/lib/xypm/transaction", size, attributes) == absent &&
           files.stat_info("/var/lib/xypm/txdata", size, attributes) == absent &&
           files.stat_info("/var/lib/xypm/transaction_commit", size, attributes) == absent;
}
}
