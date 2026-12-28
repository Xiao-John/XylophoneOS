// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "GraphicsLayer.h"
#include "GraphicsLayerClient.h"
#include "GraphicsLayerFactory.h"

namespace WebCore {

// The offline page disables accelerated compositing. Overlay clients paint
// synchronously through GraphicsLayer::paintGraphicsLayerContents into the
// caller's CPU context, so no layer owns GPU handles or a second bitmap.
class software_layer final : public GraphicsLayer {
    WTF_MAKE_TZONE_ALLOCATED_INLINE(software_layer);
public:
    software_layer(Type type, GraphicsLayerClient& client)
        : GraphicsLayer(type, client)
    {
    }

    ~software_layer() final { willBeDestroyed(); }

    void setNeedsDisplay() final
    {
        setNeedsDisplayInRect({ FloatPoint(), size() }, ShouldClipToLayer::Clip);
    }

    void setNeedsDisplayInRect(const FloatRect& damage, ShouldClipToLayer mode) final
    {
        if (!drawsContent())
            return;
        auto rect = damage;
        if (mode == ShouldClipToLayer::Clip)
            rect.intersect({ FloatPoint(), size() });
        if (rect.isEmpty())
            return;
        addRepaintRect(rect);
        client().notifyFlushRequired(this);
    }

    void setContentsNeedsDisplay() final { setNeedsDisplay(); }
    void setContentsNeedsDisplayInRect(const FloatRect& rect) final
    {
        setNeedsDisplayInRect(rect, ShouldClipToLayer::Clip);
    }

    bool backingStoreAttached() const final { return false; }
    double backingStoreMemoryEstimate() const final { return 0; }
};

Ref<GraphicsLayer> GraphicsLayer::create(GraphicsLayerFactory* factory, GraphicsLayerClient& client, Type type)
{
    if (factory)
        return factory->createGraphicsLayer(type, client);
    return adoptRef(*new software_layer(type, client));
}

}
