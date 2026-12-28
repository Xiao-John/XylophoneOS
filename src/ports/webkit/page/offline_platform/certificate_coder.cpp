// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "CertificateInfo.h"
#include "WebCorePersistentCoders.h"

#include <wtf/persistence/PersistentCoders.h>

namespace WTF::Persistence {

// Preserve the XOS response metadata as-is. Decoding never promotes a cached
// chain to trusted TLS state. The leaf summary has its own DER parser.
void Coder<WebCore::CertificateInfo>::encodeForPersistence(Encoder& encoder, const WebCore::CertificateInfo& info)
{
    encoder << static_cast<uint32_t>(info.validationErrors()) << info.certificateChain();
}

std::optional<WebCore::CertificateInfo> Coder<WebCore::CertificateInfo>::decodeForPersistence(Decoder& decoder)
{
    std::optional<uint32_t> errors;
    decoder >> errors;
    if (!errors)
        return std::nullopt;

    std::optional<WebCore::CertificateInfo::certificate_chain> chain;
    decoder >> chain;
    if (!chain)
        return std::nullopt;
    return WebCore::CertificateInfo(WTF::move(*chain), *errors);
}

}
