// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "SynchronousLoaderClient.h"
#include "AuthenticationChallenge.h"
#include "ResourceHandle.h"
#include "ResourceRequest.h"

namespace WebCore {

void SynchronousLoaderClient::didReceiveAuthenticationChallenge(ResourceHandle* handle, const AuthenticationChallenge& challenge)
{
    if (messageQueue().killed())
        return;
    // Stop the outstanding failure timer before rejecting the challenge. The
    // callback can re-enter the loader, so publish the terminal result first.
    auto url = handle ? handle->firstRequest().url() : URL { };
    if (handle)
        handle->cancel();
    didFail(handle, { "ClarkEOffline"_s, 1, url, "Authentication is disabled"_s, ResourceError::Type::AccessControl });
    if (RefPtr client = challenge.authenticationClient())
        client->receivedChallengeRejection(challenge);
}

ResourceError SynchronousLoaderClient::platformBadResponseError()
{
    return { "ClarkEOffline"_s, 1, { }, "Cross-origin redirect is disabled"_s, ResourceError::Type::AccessControl };
}

}
