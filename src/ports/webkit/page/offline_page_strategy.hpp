// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

// Process-wide strategies for the single-page, offline WebCore fixture.
#include "offline_platform/page_options.hpp"
#include <WebCore/EmptyClients.h>
#include <WebCore/LocalFrameView.h>
#include <WebCore/Page.h>
#include <WebCore/PageConfiguration.h>
#include <WebCore/ProcessWarming.h>
#include <WebCore/SandboxFlags.h>
#include <pal/SessionID.h>
#include <pal/crypto/CryptoDigest.h>
#include <WebCore/BlobDataFileReference.h>
#include <WebCore/BlobPart.h>
#include <WebCore/BlobRegistryImpl.h>
#include <WebCore/CachedResource.h>
#include <WebCore/Document.h>
#include <WebCore/FrameLoader.h>
#include <WebCore/LoaderStrategy.h>
#include <WebCore/LocalFrameInlines.h>
#include <WebCore/MediaStrategy.h>
#include <WebCore/PlatformStrategies.h>
#include <WebCore/PolicyContainer.h>
#include <WebCore/ResourceError.h>
#include <WebCore/ResourceHandle.h>
#include <WebCore/ResourceRequest.h>
#include <WebCore/ResourceResponse.h>
#include <WebCore/SecurityOrigin.h>
#include <WebCore/SubresourceLoader.h>
#include <cstdio>
#include <cstdlib>
#include <wtf/CompletionHandler.h>
#include <wtf/MainThread.h>
#include <wtf/NeverDestroyed.h>
#include <wtf/SetForScope.h>
#include <wtf/Vector.h>

#if ENABLE(WEB_AUDIO)
#include <WebCore/AudioDestination.h>
#endif

namespace clarke::offline_page {

namespace wc = WebCore;

// The built-in blob: handlers look this registry up through platformStrategies().
// Never supply a file fallback or give the registry a spill directory.
class memory_blobs final : public wc::BlobRegistry {
public:
    wc::BlobRegistryImpl* blobRegistryImpl() final { return &registry_; }

    void registerInternalFileBlobURL(const URL&, Ref<wc::BlobDataFileReference>&&, const String&, const String&) final
    {
        std::fputs("ClarkE offline page denied a file blob\n", stderr);
    }

    void registerInternalBlobURL(const URL& url, Vector<wc::BlobPart>&& parts, const String& type) final
    {
        registry_.registerInternalBlobURL(url, WTF::move(parts), type);
    }

    void registerBlobURL(const URL& url, const URL& source, const wc::PolicyContainer& policy,
        const std::optional<wc::SecurityOriginData>& origin) final
    {
        registry_.registerBlobURL(url, source, policy, origin);
    }

    void registerInternalBlobURLOptionallyFileBacked(const URL& url, const URL& source,
        RefPtr<wc::BlobDataFileReference>&&, const String& type) final
    {
        if (!registry_.blobDataFromURL(source)) {
            std::fputs("ClarkE offline page denied blob file fallback\n", stderr);
            return;
        }
        registry_.registerInternalBlobURLOptionallyFileBacked(url, source, nullptr, type, { });
    }

    void registerInternalBlobURLForSlice(const URL& url, const URL& source, long long start,
        long long end, const String& type) final
    {
        registry_.registerInternalBlobURLForSlice(url, source, start, end, type);
    }

    void unregisterBlobURL(const URL& url, const std::optional<wc::SecurityOriginData>& origin) final
    {
        registry_.unregisterBlobURL(url, origin);
    }

    void registerBlobURLHandle(const URL& url, const std::optional<wc::SecurityOriginData>& origin) final
    {
        registry_.registerBlobURLHandle(url, origin);
    }

    void unregisterBlobURLHandle(const URL& url, const std::optional<wc::SecurityOriginData>& origin) final
    {
        registry_.unregisterBlobURLHandle(url, origin);
    }

    String blobType(const URL& url) final { return registry_.blobType(url); }
    unsigned long long blobSize(const URL& url) final { return registry_.blobSize(url); }

    void writeBlobsToTemporaryFilesForIndexedDB(const Vector<String>&,
        CompletionHandler<void(Vector<String>&&)>&& complete) final
    {
        // BlobRegistryImpl reports file creation failure with an empty path vector.
        complete({ });
    }

private:
    wc::BlobRegistryImpl registry_;
};

class offline_loader final : public wc::LoaderStrategy {
public:
    explicit offline_loader(memory_blobs& blobs)
        : blobs_(blobs)
    {
    }

    bool isOnLine() const final { return false; }

    void addOnlineStateChangeListener(Function<void(bool)>&& listener) final
    {
        listeners_.append(WTF::move(listener));
    }

    void loadResource(wc::LocalFrame& frame, wc::CachedResource& resource, wc::ResourceRequest&& request,
        const wc::ResourceLoaderOptions& options, CompletionHandler<void(RefPtr<wc::SubresourceLoader>&&)>&& complete) final
    {
        if (!allowed(frame, request)) {
            resource.setResourceError(blockedError(request));
            complete(nullptr);
            return;
        }
        wc::SubresourceLoader::create(frame, resource, WTF::move(request), options,
            [this, complete = WTF::move(complete)](RefPtr<wc::SubresourceLoader>&& loader) mutable {
                auto retained = loader;
                complete(WTF::move(loader));
                if (!retained || retained->reachedTerminalState())
                    return;
                pending_.append(WTF::move(retained));
                servePendingRequests();
            });
    }

    void loadResourceSynchronously(wc::FrameLoader& frame, wc::ResourceLoaderIdentifier,
        const wc::ResourceRequest& request, wc::ClientCredentialPolicy, const wc::FetchOptions&,
        const wc::HTTPHeaderMap&, wc::ResourceError& error, wc::ResourceResponse& response, Vector<uint8_t>& data) final
    {
        response = { };
        data.clear();
        if (!allowed(frame.frame(), request)) {
            error = blockedError(request);
            return;
        }
        error = { };
        wc::ResourceHandle::loadResourceSynchronously(nullptr, request, wc::StoredCredentialsPolicy::DoNotUse,
            nullptr, error, response, data);
    }

    void startPingLoad(wc::LocalFrame&, wc::ResourceRequest& request, const wc::HTTPHeaderMap&,
        const wc::FetchOptions&, wc::ContentSecurityPolicyImposition, PingLoadCompletionHandler&& complete) final
    {
        if (complete)
            complete(blockedError(request), { });
    }

    void preconnectTo(wc::FrameLoader&, wc::ResourceRequest&& request, wc::StoredCredentialsPolicy,
        ShouldPreconnectAsFirstParty, PreconnectCompletionHandler&& complete) final
    {
        if (complete)
            complete(blockedError(request));
    }

    void pageLoadCompleted(wc::Page&) final { servePendingRequests(); }

    void browsingContextRemoved(wc::LocalFrame& frame) final
    {
        // Cancellation calls remove() and may dispatch further callbacks.
        auto snapshot = pending_;
        snapshot.appendVector(active_);
        for (auto& loader : snapshot) {
            if (loader->frame() == &frame)
                loader->cancel(cancelledError(loader->request()));
        }
    }

    void remove(wc::ResourceLoader* loader) final
    {
        auto matches = [loader](const auto& value) { return value.get() == loader; };
        pending_.removeFirstMatching(matches);
        active_.removeFirstMatching(matches);
    }

    void setDefersLoading(wc::ResourceLoader&, bool defers) final
    {
        if (!defers)
            servePendingRequests();
    }

    void crossOriginRedirectReceived(wc::ResourceLoader* loader, const URL& target) final
    {
        if (loader)
            loader->cancel(blockedError(wc::ResourceRequest { URL { target } }));
    }

    void suspendPendingRequests() final { ++suspensions_; }

    void resumePendingRequests() final
    {
        RELEASE_ASSERT(suspensions_);
        if (!--suspensions_)
            servePendingRequests();
    }

    void servePendingRequests(wc::ResourceLoadPriority minimum = wc::ResourceLoadPriority::VeryLow) final
    {
        if (serving_)
            return;
        WTF::SetForScope guard(serving_, true);
        while (!suspensions_) {
            auto index = pending_.findIf([minimum](const auto& item) {
                return !item->defersLoading() && item->request().priority() >= minimum;
            });
            if (index == WTF::notFound)
                return;
            auto loader = WTF::move(pending_[index]);
            pending_.removeAt(index);
            if (loader->reachedTerminalState())
                continue;
            // FrameLoader may have rewritten the request, or the blob may have
            // been revoked while style resolution suspended the queue.
            auto* frame = loader->frame();
            if (!frame || !allowed(*frame, loader->request())) {
                loader->didFail(blockedError(loader->request()));
                continue;
            }
            active_.append(loader);
            loader->start();
        }
    }

    Vector<wc::ResourceLoaderIdentifier> ongoingLoads() const final
    {
        Vector<wc::ResourceLoaderIdentifier> ids;
        for (const auto& loader : active_) {
            if (auto id = loader->identifier())
                ids.append(*id);
        }
        return ids;
    }

    void setCaptureExtraNetworkLoadMetricsEnabled(bool enabled) final
    {
        if (enabled)
            std::fputs("ClarkE offline page has no network metrics\n", stderr);
    }

    void isResourceLoadFinished(wc::CachedResource& resource, CompletionHandler<void(bool)>&& complete) final
    {
        complete(!resource.isLoading());
    }

    wc::ResourceError cancelledError(const wc::ResourceRequest& request) const final
    {
        return { "ClarkEOffline"_s, cancelled, request.url(), "Load cancelled"_s, wc::ResourceError::Type::Cancellation };
    }

    wc::ResourceError blockedError(const wc::ResourceRequest& request) const final
    {
        return { "ClarkEOffline"_s, blocked, request.url(), "External resources are disabled"_s, wc::ResourceError::Type::AccessControl };
    }

    bool isBlockedError(const wc::ResourceError& error) const final
    {
        return error.isAccessControl() && error.domain() == "ClarkEOffline"_s && error.errorCode() == blocked;
    }

    wc::ResourceError blockedByContentBlockerError(const wc::ResourceRequest& request) const final
    {
        return { "ClarkEOffline"_s, content_blocker, request.url(), "Blocked by content policy"_s, wc::ResourceError::Type::AccessControl };
    }

    wc::ResourceError cannotShowURLError(const wc::ResourceRequest& request) const final
    {
        return { "ClarkEOffline"_s, invalid_url, request.url(), "Cannot display URL"_s };
    }

    wc::ResourceError interruptedForPolicyChangeError(const wc::ResourceRequest& request) const final
    {
        return { "ClarkEOffline"_s, policy_change, request.url(), "Load interrupted by policy change"_s, wc::ResourceError::Type::Cancellation };
    }

#if ENABLE(CONTENT_FILTERING)
    wc::ResourceError blockedByContentFilterError(const wc::ResourceRequest& request) const final
    {
        return { "ClarkEOffline"_s, content_filter, request.url(), "Content filtered"_s, wc::ResourceError::Type::AccessControl };
    }
#endif

    wc::ResourceError cannotShowMIMETypeError(const wc::ResourceResponse& response) const final
    {
        return { "ClarkEOffline"_s, unsupported_type, response.url(), "Cannot display MIME type"_s };
    }

    wc::ResourceError fileDoesNotExistError(const wc::ResourceResponse& response) const final
    {
        return { "ClarkEOffline"_s, missing_file, response.url(), "File does not exist"_s };
    }

    wc::ResourceError httpsUpgradeRedirectLoopError(const wc::ResourceRequest& request) const final
    {
        return { "ClarkEOffline"_s, upgrade_loop, request.url(), "HTTPS upgrade redirect loop"_s };
    }

    wc::ResourceError httpNavigationWithHTTPSOnlyError(const wc::ResourceRequest& request) const final
    {
        return { "ClarkEOffline"_s, https_only, request.url(), "HTTPS required"_s, wc::ResourceError::Type::AccessControl };
    }

    bool isHttpNavigationWithHTTPSOnlyError(const wc::ResourceError& error) const final
    {
        return error.isAccessControl() && error.domain() == "ClarkEOffline"_s && error.errorCode() == https_only;
    }

    wc::ResourceError pluginWillHandleLoadError(const wc::ResourceResponse& response) const final
    {
        return { "ClarkEOffline"_s, plugin, response.url(), "Load handed to plugin"_s, wc::ResourceError::Type::Cancellation };
    }

private:
    // The first two error codes are shared with ResourceHandle's XOS path.
    enum error_code {
        blocked = 1, malformed_data, cancelled, content_blocker, invalid_url, policy_change,
        content_filter, unsupported_type, missing_file, upgrade_loop, https_only, plugin
    };

    bool allowed(wc::LocalFrame& frame, const wc::ResourceRequest& request) const
    {
        const auto& url = request.url();
        if (!url.isValid() || request.httpMethod() != "GET"_s)
            return false;
        if (url.protocolIsData())
            return true;
        auto* document = frame.document();
        if (!url.protocolIsBlob() || !document)
            return false;
        auto* registry = blobs_.blobRegistryImpl();
        const auto& origin = document->topOrigin().data();
        return registry->blobDataFromURL(url, origin) && registry->filesInBlob(url, origin).isEmpty();
    }

    memory_blobs& blobs_;
    Vector<Function<void(bool)>> listeners_;
    Vector<RefPtr<wc::SubresourceLoader>> pending_;
    Vector<RefPtr<wc::SubresourceLoader>> active_;
    unsigned suspensions_ { 0 };
    bool serving_ { false };
};

class offline_media final : public wc::MediaStrategy {
    bool enableWebMMediaPlayer() const final { return false; }

#if ENABLE(WEB_AUDIO)
    Ref<wc::AudioDestination> createAudioDestination(const wc::AudioDestinationCreationOptions&) final
    {
        // The interface requires a real non-null output device.
        std::fputs("ClarkE offline fixture requested unavailable audio output\n", stderr);
        std::fflush(stderr);
        std::_Exit(78);
    }
#endif
};

class offline_platform final : public wc::PlatformStrategies {
    wc::LoaderStrategy* createLoaderStrategy() final { return &loader_; }
    wc::BlobRegistry* createBlobRegistry() final { return &blobs_; }
    wc::MediaStrategy* createMediaStrategy() final { return &media_; }
    wc::PasteboardStrategy* createPasteboardStrategy() final { return nullptr; }
#if ENABLE(DECLARATIVE_WEB_PUSH)
    wc::PushStrategy* createPushStrategy() final
    {
        std::fputs("ClarkE offline fixture requested unavailable web push\n", stderr);
        std::fflush(stderr);
        std::_Exit(79);
    }
#endif

    memory_blobs blobs_;
    offline_loader loader_ { blobs_ };
    offline_media media_;
};

} // namespace clarke::offline_page

namespace clarke {

enum class offline_document { static_page, color_test, atlas };

inline RefPtr<WebCore::Page> create_offline_page(WebCore::IntSize size, offline_document kind,
    std::span<const char> source)
{
    if (kind == offline_document::static_page)
        return WebCore::createTestPage(offline_options(size));

    // EmptyClients defaults to a fully sandboxed main frame. Opt in to
    // scripting only for these exact, in-memory local document versions.
    using digest = PAL::Crypto::CryptoDigest;
    auto hash = digest::create(digest::Algorithm::SHA_256);
    if (!hash)
        return nullptr;
    hash->addBytes({ reinterpret_cast<const uint8_t*>(source.data()), source.size() });
    auto actual = hash->toHexString().convertToASCIILowercase();
    if (kind == offline_document::color_test) {
        if (actual != "7243fe195cf8fbea40e47970ec34406f70158143ea966591ebed7d28cba5222d"_s)
            return nullptr;
    } else if (kind != offline_document::atlas
        || actual != "23650c9002f79e7299d83be9fb59bdf108298a7e8330b7bb3db26aca4bd28174"_s)
        return nullptr;

    WebCore::ProcessWarming::prewarmGlobally();
    auto configuration = WebCore::pageConfigurationWithEmptyClients(std::nullopt, PAL::SessionID::defaultSessionID());
    using frame_parameters = WebCore::PageConfiguration::LocalMainFrameCreationParameters;
    auto& main = std::get<frame_parameters>(configuration.mainFrameCreationParameters);
    main.effectiveSandboxFlags.remove(WebCore::SandboxFlag::Scripts);
    auto page = WebCore::Page::create(WTF::move(configuration));
    page->settings().setAcceleratedCompositingEnabled(false);
    auto options = offline_options(size, true);
    options.configureSettings(page->settings());
    RefPtr frame = page->localMainFrame();
    if (!frame)
        return nullptr;
    frame->setView(WebCore::LocalFrameView::create(*frame, size));
    frame->init();
    return page;
}

inline bool install_offline_page_strategy()
{
    if (!WTF::isMainThread())
        return false;
    static WTF::NeverDestroyed<offline_page::offline_platform> platform;
    if (!WebCore::hasPlatformStrategies())
        WebCore::setPlatformStrategies(&platform.get());
    return WebCore::platformStrategies() == &platform.get();
}

} // namespace clarke
