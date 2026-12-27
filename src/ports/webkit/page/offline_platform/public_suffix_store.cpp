// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "PublicSuffixStore.h"
#include "public_suffix.hpp"

#include <wtf/text/CString.h>

namespace WebCore {

bool PublicSuffixStore::platformIsPublicSuffix(StringView domain) const
{
    auto bytes = domain.convertToASCIILowercase().utf8();
    return clarke::suffix::is_public({ bytes.data(), bytes.length() });
}

String PublicSuffixStore::platformTopPrivatelyControlledDomain(StringView domain) const
{
    // WebCore already handles IP literals, localhost and non-ASCII strings.
    const auto bytes = domain.utf8();
    auto result = clarke::suffix::registrable({ bytes.data(), bytes.length() });
    return result.empty() ? String() : domain.right(result.size()).toString();
}

}
