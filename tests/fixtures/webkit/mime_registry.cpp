// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <JavaScriptCore/InitializeThreading.h>
#include <WebCore/MIMETypeRegistry.h>
#include <cstdio>
#include <wtf/MainThread.h>
#include <wtf/Vector.h>
#include <wtf/text/StringView.h>
#include <wtf/text/WTFString.h>

namespace {

using registry = WebCore::MIMETypeRegistry;

bool round_trip(const String& mime, ASCIILiteral preferred)
{
    auto suffixes = registry::extensionsForMIMEType(mime);
    if (suffixes.isEmpty() || suffixes[0] != preferred || registry::preferredExtensionForMIMEType(mime) != preferred)
        return false;
    Vector<String> distinct;
    for (auto& suffix : suffixes) {
        if (suffix.isEmpty() || suffix.startsWith('.') || registry::mimeTypeForExtension(suffix) != mime
            || !distinct.appendIfNotContains(suffix))
            return false;
    }
    return true;
}

int page_main(int argc, char**)
{
    if (argc != 1)
        return 2;
    JSC::initialize();
    WTF::initializeMainThread();
    if (!WTF::isMainThread())
        return 3;

    if (!round_trip("text/html"_s, "html"_s) || !round_trip("text/javascript"_s, "js"_s)
        || !round_trip("text/css"_s, "css"_s) || !round_trip("application/json"_s, "json"_s)
        || !round_trip("application/xml"_s, "xml"_s) || !round_trip("application/wasm"_s, "wasm"_s)
        || !round_trip("application/manifest+json"_s, "webmanifest"_s))
        return 4;
    if (!round_trip("image/jpeg"_s, "jpg"_s) || !round_trip("image/svg+xml"_s, "svg"_s)
        || !round_trip("image/webp"_s, "webp"_s) || !round_trip("font/woff2"_s, "woff2"_s)
        || !round_trip("font/ttf"_s, "ttf"_s) || !round_trip("application/pdf"_s, "pdf"_s)
        || !round_trip("audio/mpeg"_s, "mp3"_s) || !round_trip("video/mp4"_s, "mp4"_s)
        || registry::mediaMIMETypeForExtension("Mp3"_s) != "audio/mpeg"_s)
        return 5;

    const Vector<String> scripts { "js"_s, "mjs"_s };
    if (registry::mimeTypeForExtension("MjS"_s) != "text/javascript"_s
        || registry::extensionsForMIMEType("Application/JavaScript"_s) != scripts
        || registry::preferredExtensionForMIMEType("application/x-javascript"_s) != "js"_s
        || registry::preferredExtensionForMIMEType("IMAGE/pJPEG"_s) != "jpg"_s
        || registry::preferredExtensionForMIMEType("application/font-woff"_s) != "woff"_s)
        return 6;
    if (!registry::mimeTypeForExtension(StringView { }).isEmpty() || !registry::mimeTypeForExtension(""_s).isEmpty()
        || !registry::mimeTypeForExtension("unknown"_s).isEmpty()
        || !registry::preferredExtensionForMIMEType(String { }).isEmpty()
        || !registry::preferredExtensionForMIMEType("application/x-unknown"_s).isEmpty()
        || !registry::extensionsForMIMEType(""_s).isEmpty() || !registry::extensionsForMIMEType("image/*"_s).isEmpty())
        return 7;

    if (registry::mimeTypeForPath("/assets.v1/icon.SVG"_s) != "image/svg+xml"_s
        || registry::mimeTypeForPath("/site/index.HTM"_s) != "text/html"_s
        || registry::mimeTypeForPath("/site.v1/index"_s) != "application/octet-stream"_s
        || registry::mimeTypeForPath("index.unknown"_s) != "application/octet-stream"_s
        || registry::mimeTypeForPath("index."_s) != "application/octet-stream"_s)
        return 8;
    if (registry::appendFileExtensionIfNecessary("style"_s, "Text/CSS"_s) != "style.css"_s
        || registry::appendFileExtensionIfNecessary("README"_s, "text/plain"_s) != "README"_s
        || registry::extensionsForMIMEType("text/plain"_s) != Vector<String> { "txt"_s, "text"_s }
        || registry::correctExtensionForMIMEType("photo.png"_s, "image/jpeg"_s) != "photo.jpg"_s
        || registry::correctExtensionForMIMEType("photo.html.jpeg"_s, "image/jpeg"_s) != "photo.jpg"_s
        || registry::correctExtensionForMIMEType("archive.tar.gz"_s, "application/x-gzip"_s) != "archive.tar.gz"_s)
        return 9;

    auto types = registry::allowedMIMETypes({ "TEXT/HTML"_s, "text/html"_s }, { ".HTM"_s, ".js"_s, "mjs"_s, ".unknown"_s });
    auto suffixes = registry::allowedFileExtensions({ "text/javascript"_s, "application/javascript"_s }, { ".mjs"_s, "js"_s });
    if (types != Vector<String> { "text/html"_s, "text/javascript"_s } || suffixes != scripts)
        return 10;
    if (registry::isApplicationPluginMIMEType("application/pdf"_s)
        || registry::isApplicationPluginMIMEType("application/x-shockwave-flash"_s)
        || registry::isApplicationPluginMIMEType(""_s))
        return 11;
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    const int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts("XOS_WEBCORE_MIME_REGISTRY_PASS");
    return result;
}
