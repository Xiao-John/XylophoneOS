// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "GraphicsContextSkia.h"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <JavaScriptCore/InitializeThreading.h>
#include <WebCore/Color.h>
#include <WebCore/FloatRect.h>
#include <cstdio>
#include <skia/core/SkCanvas.h>
#include <skia/core/SkPath.h>
#include <skia/core/SkPixmap.h>
#include <skia/core/SkSurface.h>
#include <wtf/MainThread.h>

namespace {

namespace wc = WebCore;
using context = wc::GraphicsContextSkia;
constexpr int width = 16;
constexpr int height = 10;

bool pixels_match(SkSurface& surface, auto expected)
{
    SkPixmap pixels;
    if (!surface.peekPixels(&pixels) || pixels.width() != width || pixels.height() != height)
        return false;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (pixels.getColor(x, y) != expected(x, y)) {
                std::fprintf(stderr, "Unexpected clipped pixel at %d,%d\n", x, y);
                return false;
            }
        }
    }
    return true;
}

bool source_limit(int x, int y)
{
    return x >= 2 && x < 14 && y >= 1 && y < 9 && (x < 8 || x >= 10);
}

bool target_limit(int x, int y)
{
    return x >= 1 && x < 12 && y >= 2 && y < 8 && x != 7;
}

bool check_replay(SkSurface& source, SkSurface& target)
{
    auto& canvas = *source.getCanvas();
    auto& replay = *target.getCanvas();
    canvas.clear(SK_ColorWHITE);
    replay.clear(SK_ColorWHITE);
    canvas.clipRect(SkRect::MakeLTRB(2, 1, 14, 9));
    canvas.clipRect(SkRect::MakeLTRB(8, 1, 10, 9), SkClipOp::kDifference);
    replay.clipRect(SkRect::MakeLTRB(1, 2, 12, 8));
    replay.clipRect(SkRect::MakeLTRB(7, 2, 8, 8), SkClipOp::kDifference);
    const auto initial_count = canvas.getSaveCount();
    const auto replay_count = replay.getSaveCount();

    context graphics(canvas, wc::RenderingMode::Unaccelerated, wc::RenderingPurpose::DOM);
    graphics.beginRecording(context::RecordingMode::Canvas);
    graphics.clip({ 2, 0, 3, height });
    graphics.save();
    graphics.translate(3, 0);
    graphics.clip({ 6, 0, 1, height });
    if (!canvas.isClipEmpty())
        return false;
    graphics.resetClip();
    if (canvas.isClipEmpty() || canvas.getSaveCount() != initial_count + 1
        || canvas.getTotalMatrix().getTranslateX() != 3)
        return false;
    const wc::FloatRect translated { -3, 0, width, height };
    graphics.fillRect(translated, wc::Color::red);
    graphics.clip({ 3, 0, 7, height });
    graphics.fillRect(translated, wc::Color::blue);
    graphics.endRecording();

    graphics.replayStateOnCanvas(replay);
    if (replay.getSaveCount() != replay_count + 2 || replay.getTotalMatrix().getTranslateX() != 3)
        return false;
    replay.drawColor(SK_ColorBLUE);
    replay.restore();
    graphics.restore();
    if (!canvas.getTotalMatrix().isIdentity() || !replay.getTotalMatrix().isIdentity()
        || canvas.getSaveCount() != initial_count)
        return false;
    const wc::FloatRect full { 0, 0, width, height };
    graphics.fillRect(full, wc::Color::green);
    replay.drawColor(SK_ColorGREEN);
    replay.restore();
    if (replay.getSaveCount() != replay_count)
        return false;

    if (!pixels_match(source, [](int x, int y) {
        if (!source_limit(x, y))
            return SK_ColorWHITE;
        if (x < 5)
            return SK_ColorGREEN;
        return x >= 6 && x < 13 ? SK_ColorBLUE : SK_ColorRED;
    }))
        return false;
    if (!pixels_match(target, [](int x, int y) {
        if (!target_limit(x, y))
            return SK_ColorWHITE;
        if (x >= 2 && x < 5)
            return SK_ColorGREEN;
        return x >= 6 ? SK_ColorBLUE : SK_ColorWHITE;
    }))
        return false;

    graphics.resetClip();
    graphics.fillRect(full, wc::Color::yellow);
    replay.drawColor(SK_ColorYELLOW);
    return pixels_match(source, [](int x, int y) { return source_limit(x, y) ? SK_ColorYELLOW : SK_ColorWHITE; })
        && pixels_match(target, [](int x, int y) { return target_limit(x, y) ? SK_ColorYELLOW : SK_ColorWHITE; });
}

bool check_masks(SkSurface& surface)
{
    auto& canvas = *surface.getCanvas();
    canvas.clear(SK_ColorWHITE);
    canvas.save();
    canvas.clipRect(SkRect::MakeEmpty());
    {
        context graphics(canvas, wc::RenderingMode::Unaccelerated, wc::RenderingPurpose::DOM);
        graphics.resetClip();
        canvas.drawColor(SK_ColorRED);
    }
    canvas.restore();
    if (!pixels_match(surface, [](int, int) { return SK_ColorWHITE; }))
        return false;

    canvas.clipPath(SkPath::Circle(8, 5, 4), true);
    context graphics(canvas, wc::RenderingMode::Unaccelerated, wc::RenderingPurpose::DOM);
    graphics.clip({ 7, 4, 2, 2 });
    graphics.resetClip();
    canvas.drawColor(SK_ColorBLUE);
    SkPixmap pixels;
    return surface.peekPixels(&pixels) && pixels.getColor(8, 5) == SK_ColorBLUE
        && pixels.getColor(4, 1) == SK_ColorWHITE && pixels.getColor(11, 8) == SK_ColorWHITE;
}

int page_main(int argc, char**)
{
    if (argc != 1)
        return 2;
    JSC::initialize();
    WTF::initializeMainThread();
    auto info = SkImageInfo::MakeN32Premul(width, height);
    auto source = SkSurfaces::Raster(info);
    auto target = SkSurfaces::Raster(info);
    auto masks = SkSurfaces::Raster(info);
    if (!source || !target || !masks)
        return 3;
    if (!check_replay(*source, *target))
        return 4;
    return check_masks(*masks) ? 0 : 5;
}

} // namespace

int main(int argc, char** argv)
{
    const int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts("XOS_WEBCORE_CLIP_RESET_PASS");
    return result;
}
