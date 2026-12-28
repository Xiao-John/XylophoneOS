// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "offline_fonts.hpp"

#include <fontconfig/fontconfig.h>
#include <memory>

namespace clarke {

bool install_offline_fonts(const char* file)
{
    // Use the application font on the verified work disk. WebCore's Skia
    // manager obtains its own reference to the current configuration.
    constexpr FcChar8 rules[] =
        "<?xml version=\"1.0\"?><fontconfig>"
        "<alias binding=\"strong\"><family>sans-serif</family>"
        "<prefer><family>DejaVu Sans</family></prefer></alias>"
        "<alias binding=\"strong\"><family>serif</family>"
        "<prefer><family>DejaVu Sans</family></prefer></alias>"
        "</fontconfig>";
    std::unique_ptr<FcConfig, decltype(&FcConfigDestroy)> config(FcConfigCreate(), FcConfigDestroy);
    if (!file || !config || !FcConfigParseAndLoadFromMemory(config.get(), rules, FcTrue)
        || !FcConfigAppFontAddFile(config.get(), reinterpret_cast<const FcChar8*>(file)))
        return false;
    auto* faces = FcConfigGetFonts(config.get(), FcSetApplication);
    return faces && faces->nfont && FcConfigSetCurrent(config.get());
}

}
