// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <JavaScriptCore/InitializeThreading.h>
#include <WebCore/LoaderStrategy.h>
#include <WebCore/NetworkStateNotifier.h>
#include <WebCore/PlatformStrategies.h>
#include <WebCore/ResourceError.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <wtf/CompletionHandler.h>
#include <wtf/Function.h>
#include <wtf/MainThread.h>
#include <wtf/NeverDestroyed.h>
#include <wtf/SetForScope.h>

namespace {

using namespace WebCore;

// Connectivity must use only the two state operations on the host loader.
[[noreturn]] void unexpected_call()
{
    std::fputs("Unexpected WebCore host call during network state probe\n", stderr);
    std::_Exit(90);
}

class state_loader final : public LoaderStrategy {
public:
    bool isOnLine() const final
    {
        ++reads;
        return online;
    }

    void addOnlineStateChangeListener(Function<void(bool)>&& callback) final
    {
        if (listener)
            unexpected_call();
        listener = WTF::move(callback);
        // A query during registration must not re-enter the host.
        queried_during_registration = NetworkStateNotifier::singleton().onLine();
    }

    void publish(bool value)
    {
        online = value;
        listener(value);
    }

    bool online { true };
    bool queried_during_registration { true };
    mutable unsigned reads { 0 };
    Function<void(bool)> listener;

private:
    void loadResource(LocalFrame&, CachedResource&, ResourceRequest&&, const ResourceLoaderOptions&,
        CompletionHandler<void(RefPtr<SubresourceLoader>&&)>&&) final { unexpected_call(); }
    void loadResourceSynchronously(FrameLoader&, ResourceLoaderIdentifier, const ResourceRequest&, ClientCredentialPolicy,
        const FetchOptions&, const HTTPHeaderMap&, ResourceError&, ResourceResponse&, Vector<uint8_t>&) final { unexpected_call(); }
    void pageLoadCompleted(Page&) final { unexpected_call(); }
    void browsingContextRemoved(LocalFrame&) final { unexpected_call(); }
    void remove(ResourceLoader*) final { unexpected_call(); }
    void setDefersLoading(ResourceLoader&, bool) final { unexpected_call(); }
    void crossOriginRedirectReceived(ResourceLoader*, const URL&) final { unexpected_call(); }
    void servePendingRequests(ResourceLoadPriority) final { unexpected_call(); }
    void suspendPendingRequests() final { unexpected_call(); }
    void resumePendingRequests() final { unexpected_call(); }
    void startPingLoad(LocalFrame&, ResourceRequest&, const HTTPHeaderMap&, const FetchOptions&,
        ContentSecurityPolicyImposition, PingLoadCompletionHandler&&) final { unexpected_call(); }
    void preconnectTo(FrameLoader&, ResourceRequest&&, StoredCredentialsPolicy, ShouldPreconnectAsFirstParty,
        PreconnectCompletionHandler&&) final { unexpected_call(); }
    void setCaptureExtraNetworkLoadMetricsEnabled(bool) final { unexpected_call(); }
    void isResourceLoadFinished(CachedResource&, CompletionHandler<void(bool)>&&) final { unexpected_call(); }
    ResourceError cancelledError(const ResourceRequest&) const final { unexpected_call(); }
    ResourceError blockedError(const ResourceRequest&) const final { unexpected_call(); }
    bool isBlockedError(const ResourceError&) const final { unexpected_call(); }
    ResourceError blockedByContentBlockerError(const ResourceRequest&) const final { unexpected_call(); }
    ResourceError cannotShowURLError(const ResourceRequest&) const final { unexpected_call(); }
    ResourceError interruptedForPolicyChangeError(const ResourceRequest&) const final { unexpected_call(); }
#if ENABLE(CONTENT_FILTERING)
    ResourceError blockedByContentFilterError(const ResourceRequest&) const final { unexpected_call(); }
#endif
    ResourceError cannotShowMIMETypeError(const ResourceResponse&) const final { unexpected_call(); }
    ResourceError fileDoesNotExistError(const ResourceResponse&) const final { unexpected_call(); }
    ResourceError httpsUpgradeRedirectLoopError(const ResourceRequest&) const final { unexpected_call(); }
    ResourceError httpNavigationWithHTTPSOnlyError(const ResourceRequest&) const final { unexpected_call(); }
    bool isHttpNavigationWithHTTPSOnlyError(const ResourceError&) const final { unexpected_call(); }
    ResourceError pluginWillHandleLoadError(const ResourceResponse&) const final { unexpected_call(); }
};

class state_host final : public PlatformStrategies {
public:
    state_loader loader;
    char events[32] { };

    void watch(char name)
    {
        NetworkStateNotifier::singleton().addListener([this, name](bool online) {
            auto& notifier = NetworkStateNotifier::singleton();
            if (dispatching || notifier.onLine() != online || count + 1 >= sizeof(events))
                unexpected_call();
            SetForScope guard { dispatching, true };
            events[count++] = online ? name : name + ('a' - 'A');
            if (name == 'A' && !online && !added) {
                added = true;
                watch('C');
                loader.publish(true);
                loader.publish(true);
                if (notifier.onLine())
                    unexpected_call();
            }
        });
    }

private:
    LoaderStrategy* createLoaderStrategy() final { return &loader; }
    PasteboardStrategy* createPasteboardStrategy() final { unexpected_call(); }
    MediaStrategy* createMediaStrategy() final { unexpected_call(); }
    BlobRegistry* createBlobRegistry() final { unexpected_call(); }
#if ENABLE(DECLARATIVE_WEB_PUSH)
    PushStrategy* createPushStrategy() final { unexpected_call(); }
#endif
    unsigned count { 0 };
    bool dispatching { false };
    bool added { false };
};

int page_main(int argc, char**)
{
    if (argc != 1)
        return 2;
    JSC::initialize();
    WTF::initializeMainThread();
    auto& notifier = NetworkStateNotifier::singleton();
    if (hasPlatformStrategies() || notifier.onLine())
        return 3;
    static NeverDestroyed<state_host> owner;
    auto& host = owner.get();
    host.watch('A');
    host.watch('B');
    if (notifier.onLine() || host.events[0])
        return 4;

    setPlatformStrategies(&host);
    if (std::strcmp(host.events, "AB") || !notifier.onLine() || !host.loader.listener
        || host.loader.queried_during_registration || host.loader.reads != 1)
        return 5;
    setPlatformStrategies(&host);
    host.loader.publish(true);
    host.loader.publish(false);
    if (std::strcmp(host.events, "ABabABC") || !notifier.onLine())
        return 6;
    host.loader.publish(false);
    host.loader.publish(false);
    if (std::strcmp(host.events, "ABabABCabc") || notifier.onLine() || host.loader.reads != 1)
        return 7;
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    const int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts("XOS_WEBCORE_NETWORK_STATE_PASS");
    return result;
}
