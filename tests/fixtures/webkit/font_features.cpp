// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "CSSFontFaceSrcValue.h"
#include "CSSSupportsParser.h"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <JavaScriptCore/InitializeThreading.h>
#include <WebCore/CSSParserContext.h>
#include <WebCore/FontCustomPlatformData.h>
#include <cstdio>
#include <wtf/MainThread.h>
#include <wtf/text/WTFString.h>

namespace {

using parser = WebCore::CSSSupportsParser;
using font_data = WebCore::FontCustomPlatformData;

struct font_query {
    ASCIILiteral condition;
    parser::SupportsResult expected;
};

// Check the CSS surface of the locked XOS software graph, including the
// distinction between standalone SVG fonts and SVG glyphs in OpenType.
constexpr font_query queries[] {
    { "font-format(truetype)"_s, parser::Supported },
    { "font-format(OpenType)"_s, parser::Supported },
    { "font-format(collection)"_s, parser::Supported },
    { "font-format(woff)"_s, parser::Supported },
    { "font-format(svg)"_s, parser::Supported },
    { "font-format(embedded-opentype)"_s, parser::Unsupported },
    { "font-format(woff2)"_s, parser::Unsupported },
    { "font-tech(features-opentype)"_s, parser::Supported },
    { "font-tech(features-aat)"_s, parser::Supported },
    { "font-tech(color-COLRv0)"_s, parser::Supported },
    { "font-tech(color-COLRv1)"_s, parser::Supported },
    { "font-tech(features-graphite)"_s, parser::Unsupported },
    { "font-tech(color-cbdt)"_s, parser::Unsupported },
    { "font-tech(color-sbix)"_s, parser::Unsupported },
    { "font-tech(color-svg)"_s, parser::Unsupported },
    { "font-tech(palettes)"_s, parser::Unsupported },
    { "font-tech(incremental)"_s, parser::Unsupported },
    { "font-tech(variations)"_s, parser::Unsupported },
    { "font-tech(unknown)"_s, parser::Unsupported },
    { "font-tech(features-opentype, variations)"_s, parser::Unsupported },
    { "font-format(woff) and font-tech(features-opentype)"_s, parser::Supported },
    { "font-format(woff) and font-tech(variations)"_s, parser::Unsupported },
    { "font-format(woff2) or font-format(woff)"_s, parser::Supported },
};

int page_main(int argc, char**)
{
    if (argc != 1)
        return 2;
    JSC::initialize();
    WTF::initializeMainThread();
    const auto& context = WebCore::strictCSSParserContext();
    for (const auto& query : queries) {
        const auto result = parser::supportsCondition(query.condition, context, parser::ParsingMode::ForAtRuleSupports);
        if (result != query.expected) {
            std::fprintf(stderr, "Unexpected CSS font support for %s\n", query.condition.characters());
            return 3;
        }
    }
    // Quoted legacy format hints in @font-face also use the platform checks.
    if (font_data::supportsTechnology(WebCore::FontTechnology::Invalid)
        || font_data::supportsFormat("truetype-variations"_s)
        || font_data::supportsFormat("opentype-variations"_s)
        || font_data::supportsFormat("woff-variations"_s)
        || font_data::supportsFormat("woff2-variations"_s)
        || font_data::supportsFormat("collection2"_s))
        return 4;
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    const int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts("XOS_WEBCORE_FONT_FEATURES_PASS");
    return result;
}
