// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "include/codec/SkJpegDecoder.h"
#include "include/codec/SkPngDecoder.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkData.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkStream.h"
#include "include/encode/SkJpegEncoder.h"
#include "include/encode/SkPngEncoder.h"
#include "include/encode/SkWebpEncoder.h"
#include <webp/decode.h>
#include <webp/mux.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace {

constexpr int width = 16;
constexpr int height = 16;
constexpr int stride = width * 4;
using pixels = std::array<std::uint8_t, height * stride>;

// Distinct 8x8 tiles give JPEG four constant DCT blocks per channel.
pixels make_pixels(bool alpha)
{
    pixels result{};
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            auto offset = y * stride + x * 4;
            result[offset] = x < 8 ? 231 : 17;
            result[offset + 1] = y < 8 ? 51 : 203;
            result[offset + 2] = (x < 8) == (y < 8) ? 71 : 188;
            result[offset + 3] = alpha && x >= 8 ? 128 : 255;
        }
    }
    return result;
}

bool check_png(const pixels& expected, const SkImageInfo& info)
{
    SkDynamicMemoryWStream stream;
    if (!SkPngEncoder::Encode(&stream, SkPixmap(info, expected.data(), stride), {}))
        return false;
    SkCodec::Result result;
    auto codec = SkPngDecoder::Decode(stream.detachAsData(), &result);
    pixels decoded{};
    return codec && result == SkCodec::kSuccess && codec->dimensions() == info.dimensions()
        && codec->getPixels(info, decoded.data(), stride) == SkCodec::kSuccess && decoded == expected;
}

bool check_jpeg()
{
    auto expected = make_pixels(false);
    auto info = SkImageInfo::Make(width, height, kRGBA_8888_SkColorType, kOpaque_SkAlphaType);
    SkJpegEncoder::Options options;
    options.fQuality = 100;
    options.fDownsample = SkJpegEncoder::Downsample::k444;
    SkDynamicMemoryWStream stream;
    if (!SkJpegEncoder::Encode(&stream, SkPixmap(info, expected.data(), stride), options))
        return false;
    SkCodec::Result result;
    auto codec = SkJpegDecoder::Decode(stream.detachAsData(), &result);
    pixels decoded{};
    if (!codec || result != SkCodec::kSuccess || codec->dimensions() != info.dimensions()
        || codec->getPixels(info, decoded.data(), stride) != SkCodec::kSuccess)
        return false;
    for (size_t i = 0; i < decoded.size(); ++i) {
        if (std::abs(decoded[i] - expected[i]) > (i % 4 == 3 ? 0 : 5))
            return false;
    }
    return true;
}

bool check_webp(const pixels& expected, const SkImageInfo& info)
{
    // A tagged pixmap exercises Skia's ICC mux path as well as libwebp's encoder.
    SkPixmap source(info.makeColorSpace(SkColorSpace::MakeSRGB()), expected.data(), stride);
    SkWebpEncoder::Options options;
    options.fCompression = SkWebpEncoder::Compression::kLossless;
    SkDynamicMemoryWStream stream;
    if (!SkWebpEncoder::Encode(&stream, source, options))
        return false;
    auto data = stream.detachAsData();
    WebPBitstreamFeatures features{};
    if (!data || WebPGetFeatures(data->bytes(), data->size(), &features) != VP8_STATUS_OK
        || features.width != width || features.height != height || !features.has_alpha || features.format != 2)
        return false;
    WebPData encoded{data->bytes(), data->size()};
    std::unique_ptr<WebPMux, decltype(&WebPMuxDelete)> mux(WebPMuxCreate(&encoded, 0), WebPMuxDelete);
    WebPData profile{};
    if (!mux || WebPMuxGetChunk(mux.get(), "ICCP", &profile) != WEBP_MUX_OK
        || profile.size < 128 || std::memcmp(profile.bytes + 36, "acsp", 4))
        return false;
    pixels decoded{};
    return WebPDecodeRGBAInto(data->bytes(), data->size(), decoded.data(), decoded.size(), stride)
        && decoded == expected;
}

bool reject_empty()
{
    SkPixmap empty;
    SkDynamicMemoryWStream stream;
    return !SkPngEncoder::Encode(&stream, empty, {}) && !SkJpegEncoder::Encode(&stream, empty, {})
        && !SkWebpEncoder::Encode(&stream, empty, {}) && !stream.bytesWritten();
}

} // namespace

int main()
{
    auto expected = make_pixels(true);
    auto info = SkImageInfo::Make(width, height, kRGBA_8888_SkColorType, kUnpremul_SkAlphaType);
    if (!check_png(expected, info))
        return 1;
    if (!check_jpeg())
        return 2;
    if (!check_webp(expected, info))
        return 3;
    if (!reject_empty())
        return 4;
    std::puts("XOS_SKIA_ENCODERS_PASS png=rgba jpeg=444 webp=lossless-icc empty=rejected");
    return 0;
}
