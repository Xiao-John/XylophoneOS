// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <JavaScriptCore/InitializeThreading.h>
#include <WebCore/Image.h>
#include <WebCore/ImageAdapter.h>
#include <WebCore/NativeImage.h>
#include <cstdio>
#include <skia/core/SkColor.h>
#include <skia/core/SkImage.h>
#include <skia/core/SkPixmap.h>
#include <wtf/MainThread.h>

namespace {

struct image_sample {
    const char* name;
    int side;
    int x;
    int y;
    SkColor color;
};

// The same blue detail at each scale, then the pan mark and translucent handles.
constexpr image_sample samples[] {
    { "missingImage", 16, 2, 2, 0xff319dd2 },
    { "missingImage@2x", 32, 4, 4, 0xff319dd2 },
    { "missingImage@3x", 48, 6, 6, 0xff319dd2 },
    { "panIcon", 16, 8, 8, 0xff000003 },
    { "textAreaResizeCorner", 8, 6, 0, 0x99000000 },
    { "textAreaResizeCorner@2x", 16, 11, 1, 0x7a000000 },
};

bool matches(const image_sample& sample)
{
    auto image = WebCore::ImageAdapter::loadPlatformResource(sample.name);
    if (image->width() != sample.side || image->height() != sample.side || image->frameCount() != 1)
        return false;
    auto native = image->nativeImageAtIndex(0);
    if (!native || !native->platformImage())
        return false;
    SkPixmap pixels;
    return native->platformImage()->peekPixels(&pixels)
        && pixels.width() == sample.side && pixels.height() == sample.side
        && pixels.getColor(sample.x, sample.y) == sample.color;
}

int page_main(int argc, char**)
{
    if (argc != 1)
        return 2;
    JSC::initialize();
    WTF::initializeMainThread();
    for (const auto& sample : samples) {
        if (!matches(sample)) {
            std::fprintf(stderr, "Unexpected built-in image %s\n", sample.name);
            return 3;
        }
    }
    auto unknown = WebCore::ImageAdapter::loadPlatformResource("missingImage@4x");
    if (!unknown->isNull() || unknown->data())
        return 4;
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    const int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts("XOS_WEBCORE_IMAGE_RESOURCES_PASS");
    return result;
}
