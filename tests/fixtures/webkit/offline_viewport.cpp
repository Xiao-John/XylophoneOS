// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "DOMRect.h"
#include "DocumentView.h"
#include "HTMLElement.h"
#include "HTMLImageElement.h"
#include "../../../src/ports/webkit/page/offline_viewport.hpp"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <time.h>
#include <vector>

namespace {

using view = clarke::offline_viewport;
constexpr int height = 360;

RefPtr<WebCore::Element> element(view& page, const char* id)
{
    return page.document()->getElementById(AtomString::fromUTF8(id));
}

bool images_ready(view& page)
{
    for (const char* id : { "png", "webp", "jpeg" }) {
        auto image = dynamicDowncast<WebCore::HTMLImageElement>(element(page, id));
        unsigned side = id[0] == 'j' ? 4 : 2;
        if (!image || !image->complete() || image->naturalWidth() != side || image->naturalHeight() != side)
            return false;
    }
    return true;
}

bool near(uint32_t pixel, uint32_t expected)
{
    for (int shift = 0; shift < 32; shift += 8) {
        int component = (pixel >> shift) & 255;
        int target = (expected >> shift) & 255;
        if (std::abs(component - target) > 4)
            return false;
    }
    return true;
}

bool check_frame(view& page, int width)
{
    std::vector<uint32_t> pixels(width * height);
    if (!page.paint(width, height, pixels))
        return false;
    auto sample = [&](int x, int y) -> uint32_t {
        return x >= 0 && x < width && y >= 0 && y < height ? pixels[y * width + x] : 0;
    };

    int scroll = page.scroll_y();
    if (!scroll) {
        auto title = element(page, "title");
        if (!title || title->textContent() != "Color atlas"_s)
            return false;
        auto box = title->getBoundingClientRect();
        if (box->x() != 24 || box->height() != 42)
            return false;
        unsigned ink = 0;
        for (int y = box->y(); y < box->bottom(); ++y) {
            for (int x = box->x(); x < box->right(); ++x)
                ink += near(sample(x, y), 0xff162e38);
        }
        if (ink < 60)
            return false;
    }

    constexpr const char* cards[] { "first", "middle", "last" };
    constexpr const char* formats[] { "png", "webp", "jpeg" };
    const int card_width = (width - 48 - 24) / 3;
    for (int i = 0; i < 3; ++i) {
        auto card = element(page, cards[i]);
        auto image = element(page, formats[i]);
        if (!card || !image)
            return false;
        auto box = card->getBoundingClientRect();
        if (box->x() != 24 + i * (card_width + 12) || box->width() != card_width || box->y() != 164 - scroll)
            return false;
        auto rect = image->getBoundingClientRect();
        if (rect->width() != 72 || rect->height() != 72 || rect->x() != box->x() + (card_width - 72) / 2)
            return false;
        int x = rect->x();
        int y = rect->y();
        if (i == 2) {
            if (!near(sample(x + 36, y + 36), 0xfff01020))
                return false;
        } else {
            constexpr std::array<uint32_t, 4> expected { 0xffff0000, 0xff7fff7f, 0xff0000ff, 0xffffffbf };
            for (int n = 0; n < 4; ++n) {
                auto color = sample(x + 12 + 48 * (n % 2), y + 12 + 48 * (n / 2));
                if (!near(color, expected[n])) {
                    std::printf("ClarkE %s quadrant %d: got %08x expected %08x\n", formats[i], n, color, expected[n]);
                    return false;
                }
            }
        }
    }
    return true;
}

bool check_input(view& page, int width)
{
    auto save = element(page, "save");
    auto status = element(page, "status");
    if (!save || !status || !page.focused() || status->textContent() != "UNMARKED"_s)
        return false;
    auto box = save->getBoundingClientRect();
    const int x = box->x() + 56;
    const int y = box->y() + 18;
    if (!page.button(true, x, y) || !page.button(false, x, y) || save->textContent() != "Bookmarked"_s
        || status->textContent() != "MARKED"_s)
        return false;
    std::vector<uint32_t> pixels(width * height);
    if (x < 46 || y < 0 || x >= width || y >= height || !page.paint(width, height, pixels)
        || !near(pixels[y * width + x - 46], 0xffaf4032))
        return false;

    page.focus(false);
    if (page.focused() || page.letter(true, 'k', false) || page.button(true, x, y))
        return false;
    page.focus(true);
    if (!page.focused() || !page.letter(true, 'k', false) || !page.letter(true, 'k', true)
        || !page.letter(false, 'k', false) || status->textContent() != "UNMARKED"_s
        || save->textContent() != "Bookmark"_s)
        return false;
    return page.paint(width, height, pixels) && near(pixels[y * width + x - 46], 0xff075d57);
}

int page_main(int argc, char** argv)
{
    if (argc != 2)
        return 2;
    view page;
    if (!page.load(argv[1], 576, height, true))
        return 3;
    constexpr timespec delay { 0, 5'000'000 };
    for (int attempt = 0; attempt < 200 && !images_ready(page); ++attempt) {
        if (nanosleep(&delay, nullptr) || !page.refresh())
            return 4;
    }
    if (!images_ready(page))
        return 5;
    if (!check_frame(page, 576))
        return 6;
    if (!check_input(page, 576))
        return 7;
    if (!page.resize(696, height) || !check_frame(page, 696))
        return 8;
    if (!page.scroll(120) || page.scroll_y() != 120 || !check_frame(page, 696))
        return 9;
    if (!page.scroll(-120) || page.scroll_y() || !check_frame(page, 696))
        return 10;
    if (page.resize(-1, height) || page.resize(view::max_dimension + 1, height)
        || page.paint(696, height, { }) || page.letter(true, '\0', false))
        return 11;
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts("XOS_WEBCORE_VIEWPORT_PASS flex text png webp jpeg click key focus resize scroll");
    return result;
}
