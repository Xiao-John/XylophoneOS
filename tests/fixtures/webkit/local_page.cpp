// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "DOMRect.h"
#include "Document.h"
#include "DocumentView.h"
#include "Element.h"
#include "GraphicsContextSkia.h"
#include "LocalFrame.h"
#include "LocalFrameView.h"
#include "Page.h"
#include "TestPage.h"
#include "../../../src/ports/webkit/page/offline_platform/offline_fonts.hpp"
#include "../../../src/ports/webkit/page/offline_platform/page_options.hpp"
#include "../../../src/ports/webkit/page/offline_page_strategy.hpp"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <JavaScriptCore/InitializeThreading.h>
#include <cstdio>
#include <cstring>
#include <skia/core/SkCanvas.h>
#include <skia/core/SkPixmap.h>
#include <skia/core/SkSurface.h>
#include <span>
#include <time.h>
#include <wtf/MainThread.h>
#include <wtf/RunLoop.h>
#include <wtf/text/AtomString.h>
#include <wtf/text/WTFString.h>

static int page_main(int argc, char** argv)
{
    const bool scripted = argc == 3 && !std::strcmp(argv[2], "--script");
    if (argc != 2 && !scripted)
        return 2;
    auto* input = std::fopen(argv[1], "rb");
    if (!input)
        return 3;
    char bytes[8192];
    const auto count = std::fread(bytes, 1, sizeof(bytes), input);
    const bool complete = std::feof(input) && !std::ferror(input);
    if (std::fclose(input) || !count || !complete)
        return 4;
    if (!clarke::install_offline_fonts())
        return 16;
    JSC::initialize();
    WTF::initializeMainThread();
    if (!clarke::install_offline_page_strategy())
        return 15;
    const auto html = String::fromUTF8(std::span<const char>(bytes, count));
    if (html.isNull())
        return 5;

    auto kind = scripted ? clarke::offline_document::color_test : clarke::offline_document::static_page;
    auto page = clarke::create_offline_page({ 120, 90 }, kind, { bytes, count });
    if (!page)
        return 19;
    auto* frame = page->localMainFrame();
    if (!frame || !frame->view())
        return 6;
    WebCore::loadHTMLIntoTestPage(*frame, html);
    auto* document = frame->document();
    if (!document)
        return 7;
    if (document->isSandboxed(WebCore::SandboxFlag::Scripts) == scripted
        || !document->isSandboxed(WebCore::SandboxFlag::Origin))
        return 20;
    auto ready_id = AtomString::fromUTF8("ready");
    if (scripted) {
        constexpr timespec pause { 0, 5'000'000 };
        for (unsigned i = 0; i < 200 && !document->getElementById(ready_id); ++i) {
            WTF::RunLoop::cycle();
            if (!document->getElementById(ready_id) && nanosleep(&pause, nullptr))
                return 17;
        }
        document->updateLayoutIgnorePendingStylesheets();
    }
    if (!!document->getElementById(ready_id) != scripted)
        return 18;
    auto base = document->getElementById(AtomString::fromUTF8("base"));
    auto overlay = document->getElementById(AtomString::fromUTF8("overlay"));
    if (!base || !overlay)
        return 8;
    const auto base_bounds = base->getBoundingClientRect();
    const auto overlay_bounds = overlay->getBoundingClientRect();
    const int left = scripted ? 45 : 40;
    const int top = scripted ? 35 : 30;
    const int width = scripted ? 30 : 50;
    const int height = scripted ? 20 : 40;
    if (base_bounds->x() != 10 || base_bounds->y() != 20 || base_bounds->width() != 60 || base_bounds->height() != 40
        || overlay_bounds->x() != left || overlay_bounds->y() != top
        || overlay_bounds->width() != width || overlay_bounds->height() != height)
        return 9;

    const WebCore::IntRect bounds { 0, 0, 120, 90 };
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(bounds.width(), bounds.height()));
    if (!surface)
        return 10;
    auto& canvas = *surface->getCanvas();
    canvas.clear(SK_ColorMAGENTA);
    WebCore::GraphicsContextSkia context(canvas, WebCore::RenderingMode::Unaccelerated, WebCore::RenderingPurpose::DOM);
    frame->view()->paintContents(context, bounds);
    SkPixmap pixels;
    if (!surface->peekPixels(&pixels))
        return 11;
    for (int y = 0; y < bounds.height(); ++y) {
        for (int x = 0; x < bounds.width(); ++x) {
            bool in_base = x >= 10 && x < 70 && y >= 20 && y < 60;
            bool in_overlay = x >= left && x < left + width && y >= top && y < top + height;
            auto expected = in_base ? SK_ColorRED : SK_ColorWHITE;
            if (in_overlay)
                expected = scripted ? SK_ColorGREEN : SK_ColorBLUE;
            if (pixels.getColor(x, y) != expected)
                return 11;
        }
    }

    return 0;
}

int main(int argc, char** argv)
{
    const int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts(argc == 3 ? "XOS_WEBCORE_SCRIPT_PAGE_PASS 120x90 event promise timer cookies-off green"
                            : "XOS_WEBCORE_LOCAL_PAGE_PASS 120x90 DOM CSS red blue white");
    return result;
}
