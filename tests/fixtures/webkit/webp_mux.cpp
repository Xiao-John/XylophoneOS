// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cstdio>
#include <cstring>
#include <webp/decode.h>
#include <webp/demux.h>
#include <webp/encode.h>
#include <webp/mux.h>

namespace {

constexpr uint8_t pixels[] {
    255, 0, 0, 255, 0, 255, 0, 128,
    0, 0, 255, 255, 7, 32, 151, 63,
};
constexpr uint8_t metadata[] = "<x:xmpmeta xmlns:x='adobe:ns:meta/'/>";

bool check_container(const WebPData& data)
{
    auto* demux = WebPDemux(&data);
    if (!demux)
        return false;
    WebPChunkIterator chunk { };
    const bool found = WebPDemuxGetChunk(demux, "XMP ", 1, &chunk);
    const bool valid = found && chunk.num_chunks == 1 && chunk.chunk.size == sizeof(metadata) - 1
        && !std::memcmp(chunk.chunk.bytes, metadata, chunk.chunk.size)
        && WebPDemuxGetI(demux, WEBP_FF_CANVAS_WIDTH) == 2
        && WebPDemuxGetI(demux, WEBP_FF_CANVAS_HEIGHT) == 2
        && WebPDemuxGetI(demux, WEBP_FF_FRAME_COUNT) == 1
        && (WebPDemuxGetI(demux, WEBP_FF_FORMAT_FLAGS) & XMP_FLAG);
    if (found)
        WebPDemuxReleaseChunkIterator(&chunk);
    WebPDemuxDelete(demux);
    return valid;
}

bool check_pixels(const WebPData& data)
{
    int width = 0;
    int height = 0;
    auto* decoded = WebPDecodeRGBA(data.bytes, data.size, &width, &height);
    const bool valid = decoded && width == 2 && height == 2
        && !std::memcmp(decoded, pixels, sizeof(pixels));
    WebPFree(decoded);
    return valid;
}

} // namespace

int main(int argc, char**)
{
    constexpr int version = 0x010600;
    if (argc != 1 || WebPGetEncoderVersion() != version || WebPGetDecoderVersion() != version
        || WebPGetMuxVersion() != version || WebPGetDemuxVersion() != version)
        return 2;

    uint8_t* encoded = nullptr;
    const auto size = WebPEncodeLosslessRGBA(pixels, 2, 2, 8, &encoded);
    if (!size || !encoded)
        return 3;
    const WebPData image { encoded, size };
    const WebPData xmp { metadata, sizeof(metadata) - 1 };
    WebPData result { };
    auto* mux = WebPMuxNew();
    const bool assembled = mux && WebPMuxSetImage(mux, &image, 0) == WEBP_MUX_OK
        && WebPMuxSetChunk(mux, "XMP ", &xmp, 0) == WEBP_MUX_OK
        && WebPMuxAssemble(mux, &result) == WEBP_MUX_OK;
    WebPMuxDelete(mux);
    WebPFree(encoded);
    const bool container = assembled && check_container(result);
    const bool decoded = container && check_pixels(result);
    WebPDataClear(&result);
    if (!assembled)
        return 4;
    if (!container)
        return 5;
    if (!decoded)
        return 6;
    std::puts("XOS_WEBP_MUX_PASS");
    return 0;
}
