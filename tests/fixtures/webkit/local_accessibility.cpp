// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "AXNotifications.h"
#include "AXObjectCache.h"
#include "Document.h"
#include "DocumentView.h"
#include "Element.h"
#include "HTMLNames.h"
#include "HTMLTextFormControlElement.h"
#include "LocalFrame.h"
#include "LocalFrameView.h"
#include "Page.h"
#include "TestPage.h"
#include "ThreadGlobalData.h"
#include "../../../src/ports/webkit/page/offline_platform/offline_fonts.hpp"
#include "../../../src/ports/webkit/page/offline_platform/page_options.hpp"
#include "accessibility/xos/local_accessibility.h"
#include "../../../src/ports/webkit/page/offline_page_strategy.hpp"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <JavaScriptCore/InitializeThreading.h>
#include <cstdio>
#include <wtf/MainThread.h>
#include <wtf/RunLoop.h>
#include <wtf/text/AtomString.h>
#include <wtf/text/WTFString.h>

namespace {
namespace wc = WebCore;

class recorder final : public wc::local_accessibility_observer {
public:
    recorder(wc::AXID button, wc::AXID field)
        : button_id(button)
        , field_id(field)
    {
    }

    void notification(wc::AccessibilityObject& object, wc::AXNotification kind) final
    {
        ++total;
        if (object.objectID() != button_id)
            return;
        if (kind == wc::AXNotification::ScrolledToAnchor)
            ++anchors;
        if (kind == wc::AXNotification::TextChanged)
            ++labels;
    }

    void text_changed(wc::AccessibilityObject& object, wc::AXTextChange kind, unsigned offset, const String& text) final
    {
        ++total;
        const bool deleted = edits == 0 && kind == wc::AXTextChange::Deleted && text == "old"_s;
        const bool inserted = edits == 1 && kind == wc::AXTextChange::Inserted && text == "new"_s;
        if (object.objectID() != field_id || offset || !(deleted || inserted))
            edits_ok = false;
        ++edits;
    }

    void frame_loading(wc::AccessibilityObject&, wc::AXLoadingEvent event) final
    {
        ++total;
        if (event == wc::AXLoadingEvent::Finished)
            ++loads;
    }

    void cache_updated() final
    {
        ++total;
        ++updates;
    }

    const wc::AXID button_id;
    const wc::AXID field_id;
    unsigned total { 0 };
    unsigned anchors { 0 };
    unsigned labels { 0 };
    unsigned loads { 0 };
    unsigned edits { 0 };
    unsigned updates { 0 };
    bool edits_ok { true };
};

int check_page()
{
    if (!clarke::install_offline_fonts())
        return 16;
    auto page = wc::createTestPage(clarke::offline_options());
    auto* frame = page->localMainFrame();
    if (!frame || !frame->view())
        return 4;
    wc::loadHTMLIntoTestPage(*frame, "<!doctype html><button id='action' aria-label='Save'>Other</button>"
        "<input type='text' id='field' value='old'>"_s);
    auto* document = frame->document();
    if (!document)
        return 5;
    auto button = document->getElementById(AtomString::fromUTF8("action"));
    auto input = document->getElementById(AtomString::fromUTF8("field"));
    auto* field = dynamicDowncast<wc::HTMLTextFormControlElement>(input.get());
    if (!button || !field)
        return 6;

    wc::AXObjectCache::enableAccessibility();
    auto* cache = document->axObjectCache();
    if (!cache)
        return 7;
    cache->performDeferredCacheUpdate(wc::ForceLayout::Yes);
    RefPtr action = cache->exportedGetOrCreate(*button);
    RefPtr editor = cache->exportedGetOrCreate(*field);
    if (!action || !editor || !action->wrapper() || !editor->wrapper()
        || action->computedRoleString() != "button"_s || action->computedLabel() != "Save"_s)
        return 8;
    cache->handleScrolledToAnchor(*button);

    auto observer = adoptRef(*new recorder(action->objectID(), editor->objectID()));
    wc::set_local_accessibility_observer(page.get(), observer.ptr());
    button->setAttribute(wc::HTMLNames::aria_labelAttr, AtomString::fromUTF8("Send"));
    document->updateLayoutIgnorePendingStylesheets();
    cache->performDeferredCacheUpdate(wc::ForceLayout::Yes);
    if (cache->exportedGetOrCreate(*button) != action.get() || action->computedLabel() != "Send"_s
        || action->computedRoleString() != "button"_s || !observer->updates)
        return 9;
    // WebCore posts the DOM name change on its zero-delay notification timer.
    for (unsigned i = 0; i < 16 && !observer->labels; ++i)
        WTF::RunLoop::cycle();
    if (!observer->labels)
        return 10;
    cache->handleScrolledToAnchor(*button);
    cache->frameLoadingEventNotification(frame, wc::AXLoadingEvent::Finished);
    cache->postTextReplacementNotificationForTextControl(*field, "old"_s, "new"_s);
    if (observer->anchors != 1 || observer->loads != 1 || observer->edits != 2 || !observer->edits_ok)
        return 11;

    const auto delivered = observer->total;
    wc::set_local_accessibility_observer(page.get(), nullptr);
    button->setAttribute(wc::HTMLNames::aria_labelAttr, AtomString::fromUTF8("Done"));
    document->updateLayoutIgnorePendingStylesheets();
    cache->performDeferredCacheUpdate(wc::ForceLayout::Yes);
    cache->handleScrolledToAnchor(*button);
    cache->frameLoadingEventNotification(frame, wc::AXLoadingEvent::Finished);
    cache->postTextReplacementNotificationForTextControl(*field, "old"_s, "new"_s);
    WTF::RunLoop::cycle();
    if (observer->total != delivered || action->computedLabel() != "Done"_s)
        return 12;
    document->clearAXObjectCache();
    if (action->wrapper() || editor->wrapper())
        return 13;
    return 0;
}

int page_main(int argc, char**)
{
    if (argc != 1)
        return 2;
    JSC::initialize();
    WTF::initializeMainThread();
    if (!WTF::isMainThread() || !clarke::install_offline_page_strategy())
        return 3;
    const int result = check_page();
    wc::AXObjectCache::disableAccessibilityForTesting();
    wc::threadGlobalDataSingleton().destroy();
    return result;
}

} // namespace

int main(int argc, char** argv)
{
    const int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts("XOS_WEBCORE_LOCAL_ACCESSIBILITY_PASS");
    return result;
}
