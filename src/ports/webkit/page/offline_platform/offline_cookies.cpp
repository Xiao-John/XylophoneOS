// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "NetworkStorageSession.h"
#include "Cookie.h"

#include <cstdio>
#include <wtf/CompletionHandler.h>

#if !OS(XOS) || USE(SOUP) || USE(CURL)
#error The offline cookie policy is only for XOS WebCore without a network backend
#endif

namespace WebCore {

// The local page disables cookies in Settings before frame initialisation
// and uses WebCore's EmptyStorageSessionProvider. A future caller supplying
// a session must still get neither stored credentials nor access to writes.
std::pair<String, bool> NetworkStorageSession::cookiesForDOM(const URL&, const SameSiteInfo&, const URL&,
    std::optional<FrameIdentifier>, std::optional<PageIdentifier>, IncludeSecureCookies, ApplyTrackingPrevention,
    ShouldRelaxThirdPartyCookieBlocking, IsKnownCrossSiteTracker) const
{
    return { emptyString(), false };
}

std::pair<String, bool> NetworkStorageSession::cookieRequestHeaderFieldValue(const URL&, const SameSiteInfo&, const URL&,
    std::optional<FrameIdentifier>, std::optional<PageIdentifier>, IncludeSecureCookies, ApplyTrackingPrevention,
    ShouldRelaxThirdPartyCookieBlocking, IsKnownCrossSiteTracker) const
{
    return { emptyString(), false };
}

bool NetworkStorageSession::getRawCookies(const URL&, const SameSiteInfo&, const URL&, std::optional<FrameIdentifier>,
    std::optional<PageIdentifier>, ApplyTrackingPrevention, ShouldRelaxThirdPartyCookieBlocking, Vector<Cookie>& output) const
{
    output.clear();
    return false;
}

void NetworkStorageSession::setCookie(const Cookie&)
{
    std::fputs("ClarkE offline page rejected a raw cookie write\n", stderr);
}

void NetworkStorageSession::setCookiesFromDOM(const URL&, const SameSiteInfo&, const URL&, std::optional<FrameIdentifier>,
    std::optional<PageIdentifier>, ApplyTrackingPrevention, RequiresScriptTrackingPrivacy, const String&,
    ShouldRelaxThirdPartyCookieBlocking, IsKnownCrossSiteTracker) const
{
    std::fputs("ClarkE offline page rejected a DOM cookie write\n", stderr);
}

void NetworkStorageSession::deleteCookie(const URL&, const URL&, const String&, CompletionHandler<void()>&& complete) const
{
    // The policy admits no stored records. Deletion is already complete.
    complete();
}

void NetworkStorageSession::deleteCookiesForHostnames(std::span<const String>, IncludeHttpOnlyCookies,
    ScriptWrittenCookiesOnly, CompletionHandler<void()>&& complete)
{
    complete();
}

}
