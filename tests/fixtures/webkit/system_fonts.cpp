// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <JavaScriptCore/InitializeThreading.h>
#include <WebCore/SystemFontDatabase.h>
#include <WebCore/SystemSettings.h>
#include <WebCore/WebKitFontFamilyNames.h>
#include <cstdio>
#include <wtf/MainThread.h>
#include <wtf/text/WTFString.h>

namespace {

namespace wc = WebCore;
using shorthand = wc::SystemFontDatabase::FontShorthand;
using settings_state = wc::SystemSettings::State;

bool matches(const String& family, float size, int weight, const String& system_ui)
{
    if (wc::SystemSettings::singleton().defaultSystemFont() != system_ui)
        return false;
    auto& database = wc::SystemFontDatabase::singleton();
    for (unsigned index = 0; index <= static_cast<unsigned>(shorthand::StatusBar); ++index) {
        auto key = static_cast<shorthand>(index);
        if (database.systemFontShorthandFamily(key) != family || database.systemFontShorthandSize(key) != size
            || database.systemFontShorthandWeight(key) != wc::FontSelectionValue(weight))
            return false;
    }
    return true;
}

int page_main(int argc, char**)
{
    if (argc != 1)
        return 2;
    JSC::initialize();
    WTF::initializeMainThread();
    if (!WTF::isMainThread())
        return 3;
    wc::WebKitFontFamilyNames::init();
    auto& settings = wc::SystemSettings::singleton();
    // Prime every shorthand before changing the font. The observer must see
    // the new values without the probe explicitly invalidating any cache.
    if (!matches("-webkit-standard"_s, 16, 400, "Sans"_s))
        return 4;
    unsigned notifications = 0;
    bool updated = false;
    settings.addObserver([&](const settings_state& change) {
        ++notifications;
        updated = change.fontName && matches("DejaVu Sans"_s, 17, 700, "DejaVu Sans"_s);
    }, &notifications);
    settings_state first;
    first.fontName = "DejaVu Sans Bold 17"_s;
    first.fontFamily = "DejaVu Sans"_s;
    first.fontSize = 17;
    first.fontWeight = 700;
    settings.updateSettings(first);
    settings.removeObserver(&notifications);
    if (!updated || notifications != 1)
        return 5;

    // The upstream settings API applies the font fields as one group.
    settings_state partial;
    partial.fontSize = 99;
    settings.updateSettings(partial);
    if (!matches("DejaVu Sans"_s, 17, 700, "DejaVu Sans"_s))
        return 6;

    settings_state second;
    second.fontName = "Noto Serif CJK SC Medium 14.5"_s;
    second.fontFamily = "Noto Serif CJK SC"_s;
    second.fontSize = 14.5f;
    second.fontWeight = 500;
    settings.updateSettings(second);
    if (!matches("Noto Serif CJK SC"_s, 14.5f, 500, "Noto Serif CJK SC"_s))
        return 7;

    settings_state reset;
    reset.fontName = ""_s;
    settings.updateSettings(reset);
    if (notifications != 1 || settings.fontFamily() || settings.fontSize() || settings.fontWeight()
        || !matches("-webkit-standard"_s, 16, 400, "Sans"_s))
        return 8;
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    const int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts("XOS_WEBCORE_SYSTEM_FONTS_PASS");
    return result;
}
