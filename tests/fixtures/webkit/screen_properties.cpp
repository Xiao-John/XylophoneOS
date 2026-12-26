// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <JavaScriptCore/InitializeThreading.h>
#include <WebCore/PlatformScreen.h>
#include <WebCore/Widget.h>
#include <cstdio>
#include <wtf/MainThread.h>
#include <wtf/OptionSet.h>
#include <wtf/Ref.h>

namespace {

namespace wc = WebCore;
using screen = wc::PlatformScreen;
constexpr wc::PlatformDisplayID main_display = 101;
constexpr wc::PlatformDisplayID side_display = 207;

class detached_widget final : public wc::Widget {
public:
    void invalidateRect(const wc::IntRect&) final { ++invalidations; }
    unsigned invalidations { 0 };
};

wc::ScreenData display(wc::FloatRect frame, wc::FloatRect work_area, int depth, int component, bool inverted)
{
    wc::ScreenData data;
    data.screenRect = frame;
    data.screenAvailableRect = work_area;
    data.screenDepth = depth;
    data.screenDepthPerComponent = component;
    data.screenHasInvertedColors = inverted;
    return data;
}

bool software_output()
{
    return wc::screenColorSpace() == wc::DestinationColorSpace::SRGB()
        && wc::screenContentsFormats() == WTF::OptionSet<wc::ContentsFormat> { wc::ContentsFormat::RGBA8 }
        && !wc::screenSupportsExtendedColor() && !wc::screenSupportsHighDynamicRange()
        && wc::preferredDynamicRangeMode() == wc::DynamicRangeMode::Standard;
}

bool primary_matches(wc::Widget* widget, const wc::ScreenData& expected)
{
    return wc::screenRect(widget) == expected.screenRect
        && wc::screenAvailableRect(widget) == expected.screenAvailableRect
        && wc::screenDepth(widget) == expected.screenDepth
        && wc::screenDepthPerComponent(widget) == expected.screenDepthPerComponent
        && wc::screenIsMonochrome(widget) == (expected.screenDepth == 1)
        && wc::screenHasInvertedColors() == expected.screenHasInvertedColors;
}

int page_main(int argc, char**)
{
    if (argc != 1)
        return 2;
    JSC::initialize();
    WTF::initializeMainThread();
    if (!WTF::isMainThread())
        return 3;

    auto initial = screen::singleton();
    if (initial->primaryScreenDisplayID() || !initial->screenDatas().isEmpty() || initial->screenData(0)
        || initial->screenData(main_display) || !wc::collectScreenProperties().screenDataMap.isEmpty()
        || !wc::screenRect(nullptr).isEmpty() || !wc::screenAvailableRect(nullptr).isEmpty()
        || wc::screenDepth(nullptr) != 24 || wc::screenDepthPerComponent(nullptr) != 8
        || wc::screenIsMonochrome(nullptr) || wc::screenHasInvertedColors() || !software_output())
        return 4;

    auto widget = WTF::adoptRef(*new detached_widget);
    widget->setFrameRect({ 37, 19, 640, 480 });
    const wc::FloatRect bounds { 0, 0, 640, 480 };
    if (wc::screenRect(widget.ptr()) != bounds || wc::screenAvailableRect(widget.ptr()) != bounds)
        return 5;

    const auto main = display({ 0, 0, 1600, 900 }, { 0, 27, 1600, 833 }, 24, 8, false);
    const auto side = display({ -1280, 35, 1280, 720 }, { -1280, 35, 1232, 720 }, 18, 6, true);
    wc::ScreenProperties first;
    first.primaryDisplayID = main_display;
    first.screenDataMap.add(side_display, side);
    first.screenDataMap.add(main_display, main);
    screen::updateSingletonProperties(WTF::move(first));

    auto before = screen::singleton();
    auto* retained = before->screenData(side_display);
    if (initial->screenData(0) || before->primaryScreenDisplayID() != main_display
        || before->screenDatas().size() != 2 || !retained || *retained != side
        || !before->screenData(0) || before->screenData(0) != before->screenData(main_display)
        || *before->screenData(0) != main
        || before->screenData(999) != &before->screenDatas().begin()->value)
        return 6;
    if (!primary_matches(nullptr, main) || !primary_matches(widget.ptr(), main))
        return 7;

    // Changing a collected copy must leave the published map intact.
    auto copy = wc::collectScreenProperties();
    if (copy.primaryDisplayID != main_display || copy.screenDataMap.size() != 2
        || !copy.screenDataMap.remove(main_display) || before->screenDatas().size() != 2)
        return 8;

    const auto replacement = display({ -320, -40, 960, 640 }, { -320, -16, 960, 616 }, 1, 1, true);
    wc::ScreenProperties second;
    second.primaryDisplayID = side_display;
    second.screenDataMap.add(side_display, replacement);
    screen::updateSingletonProperties(WTF::move(second));

    auto after = screen::singleton();
    if (after->primaryScreenDisplayID() != side_display || after->screenDatas().size() != 1
        || after->screenDatas().contains(main_display) || !after->screenData(0)
        || *after->screenData(0) != replacement || after->screenData(main_display) != after->screenData(0)
        || before->primaryScreenDisplayID() != main_display || before->screenData(side_display) != retained
        || *retained != side || !before->screenData(0) || *before->screenData(0) != main)
        return 9;
    if (!primary_matches(nullptr, replacement) || !primary_matches(widget.ptr(), replacement)
        || !software_output() || widget->invalidations)
        return 10;

    screen::updateSingletonProperties({ });
    if (screen::singleton()->screenData(0) || !wc::screenRect(nullptr).isEmpty()
        || wc::screenRect(widget.ptr()) != bounds || !after->screenData(0) || *after->screenData(0) != replacement)
        return 11;
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    const int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts("XOS_WEBCORE_SCREEN_PROPERTIES_PASS");
    return result;
}
