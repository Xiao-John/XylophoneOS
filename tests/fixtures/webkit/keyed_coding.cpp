// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "config.h"
#include "../../../src/ports/webkit/threading/page_owner.hpp"

#include <JavaScriptCore/InitializeThreading.h>
#include <WebCore/IDBSerialization.h>
#include <WebCore/KeyedCoding.h>
#include <WebCore/SharedBuffer.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <wtf/MainThread.h>
#include <wtf/text/WTFString.h>

namespace {

namespace wc = WebCore;

bool check_fields()
{
    constexpr std::array<uint8_t, 5> payload { 0x00, 0xff, 0x80, 0x00, 0x42 };
    constexpr uint64_t identifier = 0x1020304050607080ULL;
    const auto title = String::fromUTF8("消息");
    auto encoder = wc::KeyedEncoder::encoder();
    if (!encoder || title.isNull())
        return false;
    encoder->encodeUInt64("id"_s, identifier);
    encoder->encodeObject("entry"_s, title, [](wc::KeyedEncoder& entry, const String& value) {
        entry.encodeString("title"_s, value);
        entry.encodeBool("visible"_s, true);
    });
    encoder->encodeBytes("payload"_s, payload);
    auto buffer = encoder->finishEncoding();
    if (!buffer || buffer->span().empty())
        return false;
    encoder.reset();

    auto decoder = wc::KeyedDecoder::decoder(buffer->span());
    if (!decoder)
        return false;
    String decoded_title;
    if (!decoder->decodeObject("entry"_s, decoded_title, [](wc::KeyedDecoder& entry, String& value) {
            bool visible = false;
            return entry.decodeBool("visible"_s, visible) && visible && entry.decodeString("title"_s, value);
        }) || decoded_title != title)
        return false;

    uint64_t decoded_id = 0;
    std::span<const uint8_t> decoded_payload;
    String unexpected;
    return decoder->decodeUInt64("id"_s, decoded_id) && decoded_id == identifier
        && decoder->decodeBytes("payload"_s, decoded_payload)
        && std::equal(decoded_payload.begin(), decoded_payload.end(), payload.begin(), payload.end())
        && !decoder->decodeString("id"_s, unexpected)
        && !decoder->decodeString("title"_s, unexpected);
}

bool check_key_path(const std::optional<wc::IDBKeyPath>& expected)
{
    auto buffer = wc::serializeIDBKeyPath(expected);
    std::optional<wc::IDBKeyPath> actual;
    return buffer && !buffer->span().empty()
        && wc::deserializeIDBKeyPath(buffer->span(), actual) && actual == expected;
}

bool check_invalid_paths()
{
    std::optional<wc::IDBKeyPath> decoded;
    if (wc::deserializeIDBKeyPath({ }, decoded))
        return false;
    auto encoder = wc::KeyedEncoder::encoder();
    if (!encoder)
        return false;
    encoder->encodeInt64("type"_s, 99);
    auto invalid = encoder->finishEncoding();
    if (!invalid || invalid->span().empty() || wc::deserializeIDBKeyPath(invalid->span(), decoded))
        return false;

    // Remove the final byte of a required string. The type alone cannot
    // satisfy the key path reader, even if it was decoded successfully.
    auto path = wc::serializeIDBKeyPath(wc::IDBKeyPath { String { "entry.id"_s } });
    if (!path || path->span().size() < 2)
        return false;
    auto bytes = path->span();
    return !wc::deserializeIDBKeyPath(bytes.first(bytes.size() - 1), decoded) && !decoded;
}

int page_main(int argc, char**)
{
    if (argc != 1)
        return 2;
    JSC::initialize();
    WTF::initializeMainThread();
    if (!WTF::isMainThread() || !check_fields())
        return 3;
    if (!check_key_path(std::nullopt))
        return 4;
    if (!check_key_path(wc::IDBKeyPath { String { "entry.id"_s } }))
        return 5;
    if (!check_key_path(wc::IDBKeyPath { Vector<String> { "entry.id"_s, "entry.version"_s } }))
        return 6;
    if (!check_invalid_paths())
        return 7;
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    const int result = clarke::run_page_owner(page_main, argc, argv);
    if (!result)
        std::puts("XOS_WEBCORE_KEYED_CODING_PASS");
    return result;
}
