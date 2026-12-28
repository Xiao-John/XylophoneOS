// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once

#include "Settings.h"
#include "TestPage.h"

namespace clarke {

inline WebCore::TestPageOptions offline_options(WebCore::IntSize viewport = { 800, 600 }, bool scripts = false)
{
    WebCore::TestPageOptions options;
    options.viewportSize = viewport;
    options.configureSettings = [scripts](WebCore::Settings& settings) {
        settings.setCookieEnabled(false);
        settings.setLocalStorageEnabled(false);
        settings.setScriptEnabled(scripts);
    };
    return options;
}

}
