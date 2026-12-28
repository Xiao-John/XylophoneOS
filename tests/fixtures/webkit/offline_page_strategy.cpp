// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "Page.h"
#include "TestPage.h"
#include "ThreadGlobalData.h"
#include "../../../src/ports/webkit/page/offline_platform/offline_fonts.hpp"
#include "../../../src/ports/webkit/page/offline_platform/page_options.hpp"
#include "../../../src/ports/webkit/page/offline_page_strategy.hpp"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <JavaScriptCore/InitializeThreading.h>
#include <WebCore/BlobURL.h>
#include <WebCore/CachedRawResource.h>
#include <WebCore/CachedResourceRequest.h>
#include <WebCore/HTTPHeaderMap.h>
#include <WebCore/ResourceHandleClient.h>
#include <cstring>
#include <wtf/RunLoop.h>

namespace {

namespace wc = WebCore;

class handle_client final : public wc::ResourceHandleClient {
public:
    void wasBlocked(wc::ResourceHandle*) final { ++blocked; }
    void cannotShowURL(wc::ResourceHandle*) final { ++invalid; }
    void didFail(wc::ResourceHandle*, const wc::ResourceError&) final { ++unexpected; }
    void didFinishLoading(wc::ResourceHandle*, const wc::NetworkLoadMetrics&) final { ++unexpected; }

    void willSendRequestAsync(wc::ResourceHandle*, wc::ResourceRequest&&, wc::ResourceResponse&&,
        CompletionHandler<void(wc::ResourceRequest&&)>&& complete) final
    {
        ++unexpected;
        complete({ });
    }

    void didReceiveResponseAsync(wc::ResourceHandle*, wc::ResourceResponse&&,
        CompletionHandler<void()>&& complete) final
    {
        ++unexpected;
        complete();
    }

#if USE(PROTECTION_SPACE_AUTH_CALLBACK)
    void canAuthenticateAgainstProtectionSpaceAsync(wc::ResourceHandle*, const wc::ProtectionSpace&,
        CompletionHandler<void(bool)>&& complete) final
    {
        ++unexpected;
        complete(false);
    }
#endif

    unsigned blocked { 0 };
    unsigned invalid { 0 };
    unsigned unexpected { 0 };
};

bool check_handles(const wc::ResourceRequest& network)
{
    wc::ResourceError error;
    wc::ResourceResponse response;
    Vector<uint8_t> bytes;
    auto load = [&](const wc::ResourceRequest& request) {
        wc::ResourceHandle::loadResourceSynchronously(nullptr, request, wc::StoredCredentialsPolicy::DoNotUse,
            nullptr, error, response, bytes);
    };
    load(wc::ResourceRequest { URL { { }, "data:text/plain;base64,eG9z"_s } });
    if (!error.isNull() || response.isNull() || bytes != Vector<uint8_t> { 'x', 'o', 's' })
        return false;
    load(network);
    if (!error.isAccessControl() || error.failingURL() != network.url() || !response.isNull() || !bytes.isEmpty())
        return false;

    handle_client client;
    auto open = [&](const wc::ResourceRequest& request, bool deferred) {
        return wc::ResourceHandle::create(nullptr, request, &client, deferred, false,
            wc::ContentEncodingSniffingPolicy::Default, nullptr, false);
    };
    auto deferred = open(network, true);
    if (!deferred || deferred->shouldUseCredentialStorage())
        return false;
    WTF::RunLoop::cycle();
    deferred->setDefersLoading(false);
    deferred->setDefersLoading(true);
    WTF::RunLoop::cycle();
    if (client.blocked)
        return false;
    deferred->setDefersLoading(false);
    WTF::RunLoop::cycle();
    if (client.blocked != 1)
        return false;

    auto cancelled = open(network, false);
    auto invalid = open({ }, false);
    if (!cancelled || !invalid)
        return false;
    cancelled->cancel();
    WTF::RunLoop::cycle();
    WTF::RunLoop::cycle();
    return client.blocked == 1 && client.invalid == 1 && !client.unexpected;
}

bool check_callbacks(wc::LoaderStrategy& loader, wc::Page& page, wc::LocalFrame& frame, wc::ResourceRequest& network)
{
    auto blocked = [&](const wc::ResourceError& error) {
        return loader.isBlockedError(error) && error.failingURL() == network.url();
    };
    unsigned pings = 0;
    unsigned preconnects = 0;
    unsigned loads = 0;
    unsigned finished = 0;
    bool ok = true;
    loader.startPingLoad(frame, network, { }, { }, wc::ContentSecurityPolicyImposition::DoPolicyCheck,
        [&](const wc::ResourceError& error, const wc::ResourceResponse& response) {
            ++pings;
            ok &= blocked(error) && response.isNull();
        });
    loader.preconnectTo(frame.loader(), wc::ResourceRequest { network }, wc::StoredCredentialsPolicy::DoNotUse,
        wc::LoaderStrategy::ShouldPreconnectAsFirstParty::No, [&](const wc::ResourceError& error) {
            ++preconnects;
            ok &= blocked(error);
        });

    wc::ResourceLoaderOptions options;
    wc::CachedResourceRequest request { wc::ResourceRequest { network }, options };
    request.setOrigin(Ref { frame.document()->securityOrigin() });
    auto raw = adoptRef(*new wc::CachedRawResource(WTF::move(request), wc::CachedResource::Type::RawResource,
        page.sessionID(), &page.cookieJar()));
    loader.loadResource(frame, raw.get(), wc::ResourceRequest { network }, options,
        [&](RefPtr<wc::SubresourceLoader>&& result) {
            ++loads;
            ok &= !result && blocked(raw->resourceError());
            raw->error(wc::CachedResource::LoadError);
        });
    loader.isResourceLoadFinished(raw.get(), [&](bool done) {
        ++finished;
        ok &= done;
    });
    auto policy = loader.httpNavigationWithHTTPSOnlyError(network);
    return ok && pings == 1 && preconnects == 1 && loads == 1 && finished == 1
        && loader.ongoingLoads().isEmpty() && loader.isHttpNavigationWithHTTPSOnlyError(policy)
        && !loader.isBlockedError(policy) && loader.cancelledError(network).isCancellation();
}

int page_main(int argc, char** argv)
{
    JSC::initialize();
    WTF::initializeMainThread();
    if (argc == 2 && !std::strcmp(argv[1], "--foreign")) {
        static WTF::NeverDestroyed<clarke::offline_page::offline_platform> other;
        wc::setPlatformStrategies(&other.get());
        return !clarke::install_offline_page_strategy() && wc::platformStrategies() == &other.get() ? 0 : 2;
    }
    if (argc != 1 || !clarke::install_offline_page_strategy() || !clarke::install_offline_page_strategy())
        return 3;
    auto loader = wc::platformStrategies()->loaderStrategy();
    if (!loader || loader->isOnLine())
        return 4;

    if (!clarke::install_offline_fonts())
        return 16;
    struct owner_cleanup {
        ~owner_cleanup() { wc::threadGlobalDataSingleton().destroy(); }
    } cleanup;
    auto page = wc::createTestPage(clarke::offline_options({ 120, 90 }));
    auto* frame = page->localMainFrame();
    if (!frame)
        return 5;
    wc::loadHTMLIntoTestPage(*frame, "<!doctype html><p>ClarkE</p>"_s);
    auto* document = frame->document();
    if (!document)
        return 6;
    wc::ResourceRequest network { URL { { }, "https://offline.invalid/test"_s } };
    if (!check_handles(network))
        return 7;
    if (!check_callbacks(*loader, page.get(), *frame, network))
        return 8;

    wc::ResourceError error;
    wc::ResourceResponse response;
    Vector<uint8_t> data;
    auto load = [&](const wc::ResourceRequest& request) {
        loader->loadResourceSynchronously(frame->loader(), wc::ResourceLoaderIdentifier::generate(), request,
            wc::ClientCredentialPolicy::CannotAskClientForCredentials, { }, { }, error, response, data);
    };
    auto denied = [&](const wc::ResourceRequest& request) {
        load(request);
        return loader->isBlockedError(error) && error.failingURL() == request.url() && response.isNull() && data.isEmpty();
    };
    wc::ResourceRequest local { URL { { }, "data:text/plain,x%6Fs"_s } };
    load(local);
    if (!error.isNull() || response.url() != local.url() || response.mimeType() != "text/plain"_s
        || data != Vector<uint8_t> { 'x', 'o', 's' })
        return 9;
    if (!denied(network) || !denied(wc::ResourceRequest { URL { { }, "file:///unavailable"_s } }))
        return 10;
    local.setHTTPMethod("POST"_s);
    if (!denied(local))
        return 11;
    load(wc::ResourceRequest { URL { { }, "data:text/plain;base64,!"_s } });
    if (!error.isGeneral() || !response.isNull() || !data.isEmpty())
        return 20;

    auto blobs = wc::platformStrategies()->blobRegistry();
    if (!blobs || !blobs->blobRegistryImpl())
        return 21;
    auto source = wc::BlobURL::createInternalURL();
    auto slice = wc::BlobURL::createInternalURL();
    auto url = wc::BlobURL::createPublicURL(&document->securityOrigin());
    auto origin = document->topOrigin().data();
    Vector<wc::BlobPart> parts;
    parts.append(wc::BlobPart { Vector<uint8_t> { 'x', 'o', 's' } });
    blobs->registerInternalBlobURL(source, WTF::move(parts), "text/plain"_s);
    blobs->registerInternalBlobURLForSlice(slice, source, 1, 3, "text/plain"_s);
    blobs->registerBlobURL(url, slice, { }, origin);
    auto foreign_origin = wc::SecurityOrigin::create(URL { { }, "https://other.invalid/"_s });
    auto foreign_url = wc::BlobURL::createPublicURL(foreign_origin.ptr());
    blobs->registerBlobURL(foreign_url, source, { }, foreign_origin->data());
    if (blobs->blobSize(foreign_url) != 3 || !denied(wc::ResourceRequest { URL { foreign_url } }))
        return 27;
    blobs->unregisterBlobURL(foreign_url, foreign_origin->data());
    blobs->unregisterBlobURL(slice, std::nullopt);
    blobs->unregisterBlobURL(source, std::nullopt);
    if (blobs->blobType(url) != "text/plain"_s || blobs->blobSize(url) != 2)
        return 22;
    wc::ResourceRequest blob { URL { url } };
    load(blob);
    if (!error.isNull() || response.url() != url || data != Vector<uint8_t> { 'o', 's' })
        return 23;

    unsigned writes = 0;
    bool refused = false;
    blobs->writeBlobsToTemporaryFilesForIndexedDB({ url.string() }, [&](Vector<String>&& paths) {
        ++writes;
        refused = paths.isEmpty();
    });
    if (writes != 1 || !refused)
        return 24;
    blobs->unregisterBlobURL(url, origin);
    if (!denied(blob))
        return 25;

    auto file = wc::BlobURL::createInternalURL();
    blobs->registerInternalFileBlobURL(file, wc::BlobDataFileReference::create("/unavailable"_s),
        "/unavailable"_s, "text/plain"_s);
    if (blobs->blobRegistryImpl()->blobDataFromURL(file))
        return 26;
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts(argc == 2 ? "XOS_WEBCORE_OFFLINE_FOREIGN_PASS" : "XOS_WEBCORE_OFFLINE_STRATEGY_PASS");
    return result;
}
