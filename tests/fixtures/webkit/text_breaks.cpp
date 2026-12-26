// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "Hyphenation.h"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <cstdio>
#include <wtf/MainThread.h>
#include <wtf/text/AtomString.h>
#include <wtf/text/TextBreakIterator.h>
#include <wtf/text/WTFString.h>

namespace {

bool breaks_at(const String& text, const AtomString& locale, unsigned offset)
{
    using line_mode = TextBreakIterator::LineMode;
    CachedTextBreakIterator iterator(text, { }, line_mode { line_mode::Behavior::Default }, locale);
    return iterator.isBoundary(offset) && iterator.following(0) == offset
        && iterator.preceding(text.length()) == offset;
}

int page_main(int argc, char**)
{
    if (argc != 1)
        return 2;
    WTF::initializeMainThread();
    if (!WTF::isMainThread())
        return 3;

    const auto english = AtomString::fromUTF8("en-US");
    const auto chinese = AtomString::fromUTF8("zh-CN");
    if (WebCore::canHyphenate(english) || WebCore::canHyphenate(chinese))
        return 4;

    // U+00AD allows a break after the soft hyphen. Reusing the iterator on
    // the same word without that character must not retain the old boundary.
    if (!breaks_at(String::fromUTF8("soft\u00adhyphen"), english, 5))
        return 5;
    {
        const auto word = String::fromUTF8("softhyphen");
        using line_mode = TextBreakIterator::LineMode;
        CachedTextBreakIterator iterator(word, { }, line_mode { line_mode::Behavior::Default }, english);
        if (iterator.isBoundary(5) || iterator.following(0) != word.length())
            return 6;
    }
    if (!breaks_at(String::fromUTF8("中文"), chinese, 1))
        return 7;

    // The base and combining acute accent form one grapheme.
    const auto cluster = String::fromUTF8("e\u0301x");
    CachedTextBreakIterator characters(cluster, { }, TextBreakIterator::CharacterMode { }, english);
    if (characters.isBoundary(1) || characters.following(0) != 2 || characters.preceding(3) != 2)
        return 8;
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    const int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts("XOS_WEBCORE_TEXT_BREAKS_PASS");
    return result;
}
