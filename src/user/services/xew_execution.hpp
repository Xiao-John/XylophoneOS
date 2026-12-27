// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "xew_protocol.hpp"

namespace xos::xew {
result execute(operation op, const u8* data, u32 length, response& out);
}
