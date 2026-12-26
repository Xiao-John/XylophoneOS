// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <JavaScriptCore/InitializeThreading.h>
#include <pal/system/Clock.h>
#include <pal/system/Sound.h>
#include <pal/text/KillRing.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <span>
#include <wtf/MainThread.h>
#include <wtf/Seconds.h>
#include <wtf/UniqueRef.h>
#include <wtf/text/WTFString.h>

namespace {

bool check_clock()
{
    auto clock = PAL::Clock::create();
    if (!clock || clock->isRunning() || clock->playRate() != 1 || clock->currentTime() != 0)
        return false;
    clock->setCurrentTime(2.5);
    clock->setPlayRate(0);
    clock->start();
    clock->start();
    if (!clock->isRunning() || clock->currentTime() != 2.5)
        return false;
    clock->setPlayRate(2);
    WTF::sleep(WTF::Seconds::fromMilliseconds(20));
    const double running = clock->currentTime();
    clock->stop();
    const double stopped = clock->currentTime();
    clock->stop();
    return !clock->isRunning() && clock->playRate() == 2 && std::isfinite(stopped)
        && running > 2.5 && stopped >= running && clock->currentTime() == stopped;
}

bool check_deletions()
{
    auto first = makeUniqueRef<PAL::KillRing>();
    auto second = makeUniqueRef<PAL::KillRing>();
    if (!first->yank().isEmpty() || !second->yank().isEmpty())
        return false;

    // TypingCommand puts backward deletions before the old text and forward
    // deletions after it. Include a surrogate pair and a combining accent.
    first->append("mid"_s);
    first->prepend(String::fromUTF8("前🙂"));
    first->append(String::fromUTF8("e\xcc\x81"));
    first->prepend("["_s);
    first->append("]"_s);
    const auto expected = String::fromUTF8("[前🙂mide\xcc\x81]");
    if (expected.isEmpty() || first->yank() != expected || !second->yank().isEmpty())
        return false;
    second->append("independent"_s);
    first->setToYankedState();
    first->append({ });
    if (first->yank() != expected)
        return false;

    first->prepend("new"_s);
    first->append(" entry"_s);
    if (first->yank() != "new entry"_s)
        return false;
    first->startNewSequence();
    first->prepend({ });
    if (first->yank() != "new entry"_s)
        return false;
    first->append("last"_s);
    return first->yank() == "last"_s && second->yank() == "independent"_s;
}

bool check_limit()
{
    constexpr unsigned maximum = 65535;
    std::span<char16_t> units;
    auto large = String::createUninitialized(maximum + 1, units);
    std::fill(units.begin(), units.end(), u'x');
    auto ring = makeUniqueRef<PAL::KillRing>();
    ring->append(large.left(maximum - 1));
    ring->prepend("x"_s);
    if (ring->yank() != large.left(maximum))
        return false;
    ring->append("y"_s);
    ring->prepend("ignored"_s);
    if (!ring->yank().isEmpty())
        return false;

    ring->startNewSequence();
    ring->prepend(large);
    if (!ring->yank().isEmpty())
        return false;
    ring->startNewSequence();
    ring->append(large.left(maximum - 1));
    ring->prepend(String::fromUTF8("🙂"));
    if (!ring->yank().isEmpty())
        return false;
    ring->startNewSequence();
    ring->append("recovered"_s);
    return ring->yank() == "recovered"_s;
}

int page_main(int argc, char**)
{
    if (argc != 1)
        return 2;
    JSC::initialize();
    WTF::initializeMainThread();
    if (!WTF::isMainThread() || !check_clock())
        return 3;
    if (!check_deletions())
        return 4;
    if (!check_limit())
        return 5;

    // The non-Mac WPE default is silent. Exercise only the linked call.
    PAL::systemBeep();
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    const int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts("XOS_WEBCORE_PAL_SERVICES_PASS");
    return result;
}
