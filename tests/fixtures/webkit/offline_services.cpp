// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "AuthenticationChallenge.h"
#include "CertificateInfo.h"
#include "GraphicsContextSkia.h"
#include "GraphicsLayer.h"
#include "GraphicsLayerClient.h"
#include "GraphicsLayerFactory.h"
#include "PublicSuffixStore.h"
#include "SynchronousLoaderClient.h"
#include "WebCorePersistentCoders.h"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <JavaScriptCore/InitializeThreading.h>
#include <cstdio>
#include <skia/core/SkCanvas.h>
#include <skia/core/SkPixmap.h>
#include <skia/core/SkSurface.h>
#include <wtf/MainThread.h>
#include <wtf/persistence/PersistentCoders.h>

namespace {

using namespace WebCore;

bool round_trip(const CertificateInfo& input)
{
    WTF::Persistence::Encoder encoder;
    encoder << input;
    const auto bytes = encoder.span();
    for (size_t n = 0; n <= bytes.size(); ++n) {
        WTF::Persistence::Decoder decoder(bytes.first(n));
        std::optional<CertificateInfo> output;
        decoder >> output;
        if (n == bytes.size()) {
            if (!output || *output != input || decoder.currentOffset() != n)
                return false;
        } else if (output)
            return false;
    }
    return true;
}

bool check_domains()
{
    auto& store = PublicSuffixStore::singleton();
    return store.isPublicSuffix("Co.UK"_s) && store.isPublicSuffix("foo.ck"_s)
        && !store.isPublicSuffix("www.ck"_s) && !store.isPublicSuffix("example.org"_s)
        && store.topPrivatelyControlledDomain("abc.X.GITHUB.io"_s) == "x.github.io"_s
        && store.topPrivatelyControlledDomain("a.b.foo.ck"_s) == "b.foo.ck"_s
        && store.topPrivatelyControlledDomain("x.www.ck"_s) == "www.ck"_s
        && store.topPrivatelyControlledDomain("x.city.kobe.jp"_s) == "city.kobe.jp"_s
        && store.topPrivatelyControlledDomain("x.xn--85x722f.xn--55qx5d.cn"_s) == "xn--85x722f.xn--55qx5d.cn"_s
        && store.topPrivatelyControlledDomain("x.alpha.test"_s) == "alpha.test"_s
        && store.topPrivatelyControlledDomain("127.0.0.1"_s) == "127.0.0.1"_s;
}

class challenge_client final : public RefCounted<challenge_client>, public AuthenticationClient {
public:
    void ref() const final { RefCounted::ref(); }
    void deref() const final { RefCounted::deref(); }
    void receivedCredential(const AuthenticationChallenge&, const Credential&) final { ++other; }
    void receivedRequestToContinueWithoutCredential(const AuthenticationChallenge&) final { ++other; }
    void receivedCancellation(const AuthenticationChallenge&) final { ++other; }
    void receivedRequestToPerformDefaultHandling(const AuthenticationChallenge&) final { ++other; }
    void receivedChallengeRejection(const AuthenticationChallenge&) final { ++rejected; }

    unsigned other { 0 };
    unsigned rejected { 0 };
};

bool check_loader()
{
    auto listener = adoptRef(*new challenge_client);
    ProtectionSpace space("offline.clarke.test"_s, 443, ProtectionSpace::ServerType::HTTPS,
                          "offline"_s, ProtectionSpace::AuthenticationScheme::HTTPBasic);
    AuthenticationChallenge challenge(space, Credential(), 0, ResourceResponse(), ResourceError(), listener.ptr());
    SynchronousLoaderClient client;
    ResourceHandleClient& callback = client;
    if (callback.shouldUseCredentialStorage(nullptr) || client.messageQueue().killed() || !client.error().isNull())
        return false;
    callback.didReceiveAuthenticationChallenge(nullptr, challenge);
    callback.didReceiveAuthenticationChallenge(nullptr, challenge);
    return listener->rejected == 1 && !listener->other && client.messageQueue().killed()
        && client.error().isAccessControl() && client.error().domain() == "ClarkEOffline"_s
        && SynchronousLoaderClient::platformBadResponseError().isAccessControl();
}

class paint_client final : public GraphicsLayerClient {
public:
    void notifyFlushRequired(const GraphicsLayer*) final { ++flushes; }
    void paintContents(const GraphicsLayer&, GraphicsContext& context, const FloatRect& clip,
                       OptionSet<GraphicsLayerPaintBehavior>) final
    {
        ++paints;
        context.fillRect(clip, Color::blue);
    }
    unsigned flushes { 0 };
    unsigned paints { 0 };
};

class layer_factory final : public GraphicsLayerFactory {
public:
    Ref<GraphicsLayer> createGraphicsLayer(GraphicsLayerType type, GraphicsLayerClient& client) final
    {
        ++requests;
        return GraphicsLayer::create(nullptr, client, type);
    }
    unsigned requests { 0 };
};

bool check_layer()
{
    paint_client client;
    layer_factory factory;
    auto layer = GraphicsLayer::create(&factory, client);
    if (factory.requests != 1 || layer->backingStoreAttached() || layer->backingStoreMemoryEstimate())
        return false;
    layer->setSize({ 8, 8 });
    layer->setDrawsContent(false);
    client.flushes = 0;
    layer->setNeedsDisplay();
    if (client.flushes)
        return false;
    layer->setDrawsContent(true);
    client.flushes = 0;
    layer->setNeedsDisplayInRect({ 10, 10, 8, 8 });
    layer->setContentsNeedsDisplayInRect({ 1, 1, 0, 0 });
    if (client.flushes)
        return false;
    layer->setContentsNeedsDisplayInRect({ 6, 6, 4, 4 });
    layer->setNeedsDisplay();
    if (client.flushes != 2)
        return false;

    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(8, 8));
    if (!surface)
        return false;
    auto& canvas = *surface->getCanvas();
    canvas.clear(SK_ColorWHITE);
    GraphicsContextSkia graphics(canvas, RenderingMode::Unaccelerated, RenderingPurpose::DOM);
    layer->paintGraphicsLayerContents(graphics, { 2, 3, 4, 2 });
    SkPixmap pixels;
    if (!surface->peekPixels(&pixels) || client.paints != 1)
        return false;
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            bool blue = x >= 2 && x < 6 && y >= 3 && y < 5;
            if (pixels.getColor(x, y) != (blue ? SK_ColorBLUE : SK_ColorWHITE))
                return false;
        }
    }
    return true;
}

int page_main(int argc, char**)
{
    if (argc != 1)
        return 2;
    JSC::initialize();
    WTF::initializeMainThread();
    if (!round_trip({ }) || !round_trip(CertificateInfo({ { 1, 0, 2 }, { 255, 254 } }, 0x81234567)))
        return 3;
    if (!check_domains())
        return 4;
    if (!check_loader())
        return 5;
    if (!check_layer())
        return 6;
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts("XOS_WEBCORE_OFFLINE_SERVICES_PASS certificate suffix challenge layer");
    return result;
}
