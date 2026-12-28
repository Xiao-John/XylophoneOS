// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include "ActivityState.h"
#include "Document.h"
#include "DocumentView.h"
#include "EventHandler.h"
#include "FocusController.h"
#include "GraphicsContextSkia.h"
#include "HandleUserInputEventResult.h"
#include "LocalFrame.h"
#include "LocalFrameView.h"
#include "Page.h"
#include "PlatformKeyboardEvent.h"
#include "PlatformMouseEvent.h"
#include "TestPage.h"
#include "ThreadGlobalData.h"
#include "offline_page_strategy.hpp"
#include "offline_platform/offline_fonts.hpp"
#include "offline_platform/page_options.hpp"

#include <JavaScriptCore/InitializeThreading.h>
#include <cstdio>
#include <skia/core/SkCanvas.h>
#include <skia/core/SkSurface.h>
#include <span>
#include <wtf/MainThread.h>
#include <wtf/RunLoop.h>
#include <wtf/text/WTFString.h>

namespace clarke {

// All methods, including destruction, run on the WebCore owner thread. The
// view borrows the caller's pixel buffer only for the duration of paint().
class offline_viewport {
    using kind = WebCore::PlatformEvent::Type;
    using modifier = WebCore::PlatformEvent::Modifier;
    class pointer_event final : public WebCore::PlatformMouseEvent {
    public:
        pointer_event(kind type, const WebCore::DoublePoint& point)
            : PlatformMouseEvent(point, point, WebCore::MouseButton::Left, type, 1, { },
                  WTF::MonotonicTime::now(), WebCore::ForceAtClick, WebCore::SyntheticClickType::NoTap,
                  WebCore::MouseEventInputSource::UserDriven)
        {
            m_buttons = type == kind::MousePressed;
            m_canInitiateDrag = CanInitiateDrag::No;
        }
    };

public:
    static constexpr int max_dimension = 2048;
    static constexpr size_t max_html_bytes = 32 * 1024;

    offline_viewport() = default;
    offline_viewport(const offline_viewport&) = delete;
    offline_viewport& operator=(const offline_viewport&) = delete;

    ~offline_viewport()
    {
        if (!initialized_)
            return;
        // A reader may have a committed page and a provisional page on
        // its sole WebCore thread. Tear down font caches only at final exit.
        page_ = nullptr;
        if (!--owners_)
            WebCore::threadGlobalDataSingleton().destroy();
    }

    static bool valid_size(int width, int height)
    {
        return width > 0 && width <= max_dimension && height > 0 && height <= max_dimension;
    }

    bool load(const char* file, int width, int height, bool scripts)
    {
        if (initialized_ || !file || !valid_size(width, height))
            return false;
        auto* input = std::fopen(file, "rb");
        if (!input)
            return false;
        char bytes[max_html_bytes + 1];
        size_t count = std::fread(bytes, 1, sizeof(bytes), input);
        bool ok = std::feof(input) && !std::ferror(input);
        if (std::fclose(input) || !ok || !count || count > max_html_bytes)
            return false;
        return load_bytes(bytes, count, width, height, scripts);
    }

    bool load_static(std::span<const char> bytes, int width, int height)
    {
        if (initialized_ || bytes.empty() || bytes.size() > max_html_bytes || !valid_size(width, height))
            return false;
        return load_bytes(bytes.data(), bytes.size(), width, height, false);
    }

private:
    // All pages share the same single WebCore owner thread.
    inline static unsigned owners_ = 0;

    bool load_bytes(const char* bytes, size_t count, int width, int height, bool scripts)
    {
        if (!owners_) {
            if (!install_offline_fonts())
                return false;
            JSC::initialize();
            WTF::initializeMainThread();
        }
        ++owners_;
        initialized_ = true;
        if (!install_offline_page_strategy())
            return false;
        auto html = String::fromUTF8(std::span<const char>(bytes, count));
        if (html.isNull())
            return false;

        page_ = create_offline_page({ width, height },
            scripts ? offline_document::atlas : offline_document::static_page, { bytes, count });
        if (!frame() || !frame()->view())
            return false;
        page_->settings().setImagesEnabled(true);
        page_->settings().setLoadsImagesAutomatically(true);
        frame()->view()->setCanHaveScrollbars(false);
        WebCore::loadHTMLIntoTestPage(*frame(), html);
        if (!document() || document()->isSandboxed(WebCore::SandboxFlag::Scripts) == scripts
            || !document()->isSandboxed(WebCore::SandboxFlag::Origin))
            return false;
        focus(true);
        return refresh();
    }

public:
    WebCore::Document* document() const { return frame() ? frame()->document() : nullptr; }

    bool refresh()
    {
        WTF::RunLoop::cycle();
        if (!document() || !frame()->view())
            return false;
        document()->updateLayoutIgnorePendingStylesheets();
        return true;
    }

    bool resize(int width, int height)
    {
        if (!valid_size(width, height) || !frame() || !frame()->view())
            return false;
        frame()->view()->setFrameRect({ 0, 0, width, height });
        return refresh();
    }

    int scroll_y() const
    {
        return frame() && frame()->view() ? frame()->view()->scrollPosition().y() : 0;
    }

    int scroll_limit() const
    {
        return frame() && frame()->view() ? frame()->view()->maximumScrollPosition().y() : 0;
    }

    bool scroll(int delta)
    {
        if (!frame() || !frame()->view() || delta < -max_dimension || delta > max_dimension)
            return false;
        frame()->view()->scrollBy({ 0, delta });
        return refresh();
    }

    void focus(bool focused)
    {
        if (!frame())
            return;
        using state = WebCore::ActivityState;
        auto flags = page_->activityState();
        flags.add({ state::IsVisible, state::IsVisibleOrOccluded, state::IsInWindow });
        flags.remove(state::IsVisuallyIdle);
        flags.set(state::IsFocused, focused);
        flags.set(state::WindowIsActive, focused);
        page_->setActivityState(flags);
        if (focused)
            page_->focusController().setFocusedFrame(frame());
    }

    bool focused() const { return frame() && page_->focusController().isFocused(); }

    bool button(bool pressed, int x, int y)
    {
        if (!focused() || !frame()->view())
            return false;
        pointer_event event(pressed ? kind::MousePressed : kind::MouseReleased,
                            { static_cast<double>(x), static_cast<double>(y) });
        if (pressed)
            frame()->eventHandler().handleMousePressEvent(event);
        else
            frame()->eventHandler().handleMouseReleaseEvent(event);
        return refresh();
    }

    // The local viewer accepts ASCII letters. Preserve character, physical
    // key, shift state and repeat independently for WebCore's key splitting.
    bool letter(bool pressed, char key, bool repeat)
    {
        bool shift = key >= 'A' && key <= 'Z';
        char lower = shift ? key + ('a' - 'A') : key;
        if (!focused() || lower < 'a' || lower > 'z')
            return false;
        char upper = lower - ('a' - 'A');
        char code[] { 'K', 'e', 'y', upper, 0 };
        char identifier[8];
        std::snprintf(identifier, sizeof(identifier), "U+%04X", static_cast<unsigned>(upper));
        auto text = String::fromUTF8(std::span<const char>(&key, 1));
        auto unmodified = String::fromUTF8(std::span<const char>(&lower, 1));
        OptionSet<modifier> modifiers;
        if (shift)
            modifiers.add(modifier::ShiftKey);
        WebCore::PlatformKeyboardEvent::setCurrentModifierState(modifiers);
        WebCore::PlatformKeyboardEvent event(pressed ? kind::KeyDown : kind::KeyUp, text, unmodified, text,
            String::fromUTF8(code), String::fromUTF8(identifier), upper, repeat, false, false, modifiers,
            WTF::MonotonicTime::now());
        frame()->eventHandler().keyEvent(event);
        WebCore::PlatformKeyboardEvent::setCurrentModifierState({ });
        return refresh();
    }

    bool paint(int width, int height, std::span<uint32_t> bgra)
    {
        if (!valid_size(width, height) || bgra.size() != static_cast<size_t>(width) * height
            || !frame() || !frame()->view() || frame()->view()->size() != WebCore::IntSize { width, height })
            return false;
        auto info = SkImageInfo::Make(width, height, kBGRA_8888_SkColorType, kPremul_SkAlphaType);
        auto surface = SkSurfaces::WrapPixels(info, bgra.data(), info.minRowBytes());
        if (!surface)
            return false;
        auto& canvas = *surface->getCanvas();
        canvas.clear(SK_ColorWHITE);
        WebCore::GraphicsContextSkia context(canvas, WebCore::RenderingMode::Unaccelerated, WebCore::RenderingPurpose::DOM);
        frame()->view()->paint(context, { 0, 0, width, height });
        return true;
    }

private:
    WebCore::LocalFrame* frame() const { return page_ ? page_->localMainFrame() : nullptr; }
    bool initialized_ { false };
    RefPtr<WebCore::Page> page_;
};

} // namespace clarke
