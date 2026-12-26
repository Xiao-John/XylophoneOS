// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <JavaScriptCore/InitializeThreading.h>
#include <WebCore/PlatformKeyboardEvent.h>
#include <cstdio>
#include <wtf/MainThread.h>
#include <wtf/MonotonicTime.h>
#include <wtf/OptionSet.h>
#include <wtf/text/WTFString.h>

namespace {

using keyboard_event = WebCore::PlatformKeyboardEvent;
using event_type = WebCore::PlatformEvent::Type;
using modifier = WebCore::PlatformEvent::Modifier;

bool modifiers_match(WTF::OptionSet<modifier> expected)
{
    bool shift = !expected.contains(modifier::ShiftKey);
    bool control = !expected.contains(modifier::ControlKey);
    bool alt = !expected.contains(modifier::AltKey);
    bool meta = !expected.contains(modifier::MetaKey);
    keyboard_event::getCurrentModifierState(shift, control, alt, meta);
    return keyboard_event::currentStateOfModifierKeys() == expected
        && shift == expected.contains(modifier::ShiftKey)
        && control == expected.contains(modifier::ControlKey)
        && alt == expected.contains(modifier::AltKey)
        && meta == expected.contains(modifier::MetaKey)
        && keyboard_event::currentCapsLockState() == expected.contains(modifier::CapsLockKey);
}

bool check_modifiers()
{
    if (!modifiers_match({ }))
        return false;
    for (auto key : { modifier::ShiftKey, modifier::ControlKey, modifier::AltKey,
             modifier::MetaKey, modifier::CapsLockKey, modifier::AltGraphKey }) {
        keyboard_event::setCurrentModifierState(key);
        if (!modifiers_match(key))
            return false;
    }
    WTF::OptionSet<modifier> combined { modifier::ShiftKey, modifier::AltKey, modifier::CapsLockKey };
    keyboard_event::setCurrentModifierState(combined);
    if (!modifiers_match(combined))
        return false;
    keyboard_event::setCurrentModifierState({ });
    return modifiers_match({ });
}

bool check_split(bool compatibility)
{
    const auto text = String::fromUTF8("字🙂");
    if (text.length() != 3)
        return false;
    const keyboard_event original { event_type::KeyDown, text, "e"_s, text, "KeyE"_s, "U+0045"_s,
        0x45, true, false, false, { modifier::ShiftKey }, WTF::MonotonicTime::now() };

    // EventHandler dispatches two copies of the original combined event.
    auto raw = original;
    auto character = original;
    raw.disambiguateKeyDownEvent(event_type::RawKeyDown, compatibility);
    character.disambiguateKeyDownEvent(event_type::Char, compatibility);
    auto unchanged = [&](const keyboard_event& event) {
        return event.key() == text && event.code() == "KeyE"_s && event.isAutoRepeat()
            && event.modifiers() == original.modifiers() && event.timestamp() == original.timestamp();
    };
    if (!unchanged(raw) || !unchanged(character) || original.type() != event_type::KeyDown)
        return false;
    if (raw.type() != event_type::RawKeyDown || raw.windowsVirtualKeyCode() != 0x45
        || raw.keyIdentifier() != "U+0045"_s)
        return false;
    if (character.type() != event_type::Char || character.windowsVirtualKeyCode() != 0
        || character.windowsVirtualKeyCodeWithoutKeyPressOverride() != 0x45
        || character.text() != text || character.unmodifiedText() != "e"_s)
        return false;
    if (compatibility)
        return raw.text() == text && raw.unmodifiedText() == "e"_s && character.keyIdentifier() == "U+0045"_s;
    return raw.text().isNull() && raw.unmodifiedText().isNull() && character.keyIdentifier().isNull();
}

int page_main(int argc, char**)
{
    if (argc != 1)
        return 2;
    JSC::initialize();
    WTF::initializeMainThread();
    if (!WTF::isMainThread())
        return 3;
    if (!check_modifiers())
        return 4;
    if (!check_split(false))
        return 5;
    if (!check_split(true))
        return 6;
    auto letter = keyboard_event::syntheticEventFromText(event_type::KeyDown, "a"_s);
    if (!letter || letter->code() != "KeyA"_s || letter->keyIdentifier() != "U+0041"_s)
        return 7;
    letter->disambiguateKeyDownEvent(event_type::RawKeyDown);
    if (!letter->text().isNull() || letter->windowsVirtualKeyCode() != 0x41)
        return 8;
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    const int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts("XOS_WEBCORE_KEYBOARD_EVENTS_PASS");
    return result;
}
