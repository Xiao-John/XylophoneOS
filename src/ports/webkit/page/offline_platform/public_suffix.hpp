// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include <string_view>

namespace clarke::suffix {

// Input is a lower-case host name. The result borrows its bytes from the input.
bool is_public(std::string_view);
std::string_view registrable(std::string_view);

}
