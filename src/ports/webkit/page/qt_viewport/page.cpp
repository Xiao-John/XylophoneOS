// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "page.hpp"
#include <cstring>
#include "../offline_viewport.hpp"

namespace clarke {

struct page::state {
    offline_viewport view;
};

page::page()
    : engine_(new state)
{
}

page::~page()
{
    delete engine_;
}

bool page::load(const char* file, int width, int height)
{
    if (!file)
        return false;
    if (!std::strcmp(file, "/VIEW.HTM"))
        return engine_->view.load(file, width, height, true);
    if (std::strcmp(file, "about:reader"))
        return false;
    constexpr char help[] = R"HTML(<!doctype html><meta charset="utf-8">
<style>body{background:#f8f7f2;color:#162e38;font:17px/1.6 sans-serif;margin:36px}
h1{font-size:32px}h2{font-size:18px;color:#075d57}article{background:white;padding:12px 24px}</style>
<h2>CLARKE &nbsp; / &nbsp; OFFLINE READER</h2><h1>Reading local pages</h1>
<article><h2>Color atlas</h2><p>Choose Atlas to open the local color samples.
Press K to mark a sample. Use Compact to switch to a narrower layout.</p>
<h2>Navigation</h2><p>Use Page up and Page down to scroll. Press F5 to reload.
Cancel or press Esc while loading to stay on this page.</p></article>)HTML";
    return engine_->view.load_static({ help, sizeof(help) - 1 }, width, height);
}

bool page::ready() const
{
    auto* document = engine_->view.document();
    return document && document->readyState() == WebCore::Document::ReadyState::Complete;
}

bool page::refresh()
{
    return engine_->view.refresh();
}

bool page::handle(request event)
{
    auto& view = engine_->view;
    switch (event.type) {
    case action::focus:
        view.focus(event.first);
        return view.focused() == !!event.first && view.refresh();
    case action::resize:
        return view.resize(event.first, event.second);
    case action::scroll:
        return view.scroll(event.first);
    case action::press:
    case action::release:
        return !view.focused() || view.button(event.type == action::press, event.first, event.second);
    case action::key_down:
    case action::key_up:
        return !view.focused() || view.letter(event.type == action::key_down,
            static_cast<char>(event.first), event.second);
    }
    return false;
}

bool page::cycle(bool& redraw)
{
    // Empty test clients have no native repaint callback. Pump the page
    // thread's actual RunLoop and observe DOM and style changes made by JS.
    auto& view = engine_->view;
    auto before = view.document()->domTreeVersion();
    WTF::RunLoop::cycle();
    auto* document = view.document();
    if (!document)
        return false;
    redraw = document->domTreeVersion() != before || document->needsStyleRecalc();
    if (redraw)
        document->updateLayoutIgnorePendingStylesheets();
    return true;
}

bool page::paint(int width, int height, uint32_t* pixels, size_t count)
{
    return pixels && engine_->view.paint(width, height, std::span<uint32_t>(pixels, count));
}

int page::offset() const { return engine_->view.scroll_y(); }
int page::limit() const { return engine_->view.scroll_limit(); }
bool page::focused() const { return engine_->view.focused(); }

} // namespace clarke
