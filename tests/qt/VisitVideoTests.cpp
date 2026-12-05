#include "VisitVideo.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
using namespace MikuMikuDesktopPerch::Visit;
namespace
{
void require(bool value, const char *what)
{
    if (!value)
        throw std::runtime_error(what);
}
void run()
{
    const std::uint8_t slice[] = {0, 0, 0, 1, 0x65, 0x88};
    require(VideoLooksRight(slice, sizeof(slice)), "allow a complete Annex B slice");
    const std::uint8_t forbidden[] = {0, 0, 1, 0xe5, 0x88};
    const std::uint8_t wrongKind[] = {0, 0, 1, 0x6a, 0x88};
    const std::uint8_t leadingJunk[] = {0, 0x77, 0, 0, 1, 0x65, 0x88};
    require(!VideoLooksRight(forbidden, sizeof(forbidden)) &&
                !VideoLooksRight(wrongKind, sizeof(wrongKind)) &&
                !VideoLooksRight(leadingJunk, sizeof(leadingJunk)),
            "reject forbidden NALs and data before start codes");
    // A baseline SPS claiming 16 by 16 pixels, followed by an IDR slice.
    const std::uint8_t tiny[] = {0, 0, 1, 0x67, 0x42, 0, 0x1e, 0xf4, 0xf2, 0, 0, 1, 0x65, 0x88};
    require(!VideoLooksRight(tiny, sizeof(tiny)),
            "reject sequence dimensions before a decoder sees them");
    std::wstring error;
    VideoEncoder encoder;
    VideoDecoder decoder;
    require(!encoder.Start(0, 600000, error) && !error.empty(),
            "invalid encoder configuration reports a problem");
#ifdef PERCH_VISIT_HAS_FFMPEG
    if (!VideoAvailable())
    {
        require(!encoder.Start(25, 600000, error) && !error.empty(),
                "missing software codec reports unavailable");
        std::puts("Visit video: native libraries lack a software codec; raw fallback passed");
        return;
    }
    require(encoder.Start(25, 1000000, error) && decoder.Start(error), "start real H264 coders");
    VideoFrame input;
    input.pixels.assign(static_cast<size_t>(VideoFrame::Width) * VideoFrame::Height * 4, 0);
    const auto pixel = [](int x, int y) {
        return (static_cast<size_t>(y) * VideoFrame::Width + x) * 4;
    };
    for (int y = 64; y < 512; ++y)
        for (int x = 128; x < 896; ++x)
        {
            const auto at = pixel(x, y);
            input.pixels[at] = 20;
            input.pixels[at + 1] = 40;
            input.pixels[at + 2] = 180;
            input.pixels[at + 3] = 255;
        }
    for (int y = 200; y < 400; ++y)
        for (int x = 400; x < 600; ++x)
        {
            const auto at = pixel(x, y);
            input.pixels[at] = 20;
            input.pixels[at + 1] = 40;
            input.pixels[at + 2] = 90;
            input.pixels[at + 3] = 128;
        }
    std::vector<VideoFrame> outputs;
    for (int n = 0; n < 3; ++n)
    {
        std::vector<std::vector<std::uint8_t>> coded;
        require(encoder.Encode(input, n != 1, 0.04 * n, coded) && !coded.empty(),
                "each H264 frame is emitted without delay");
        for (const auto &packet : coded)
        {
            require(VideoLooksRight(packet.data(), packet.size()),
                    "encoder emits compatible baseline Annex B");
            require(decoder.Decode(packet.data(), packet.size(), outputs),
                    "incrementally decode a real encoded frame");
        }
    }
    require(outputs.size() == 3, "all reference frames and forced keyframes decode in order");
    const auto &out = outputs.back().pixels;
    require(out.size() == input.pixels.size(), "transparent frame retains fixed dimensions");
    const auto opaque = pixel(256, 256), half = pixel(500, 300);
    require(out[3] == 0 && out[opaque + 3] == 255 && std::abs(int(out[opaque + 2]) - 180) < 12 &&
                std::abs(int(out[half + 3]) - 128) < 12,
            "split alpha reconstructs clear, opaque and translucent pixels");
    for (size_t i = 0; i < out.size(); i += 4)
        require(out[i] <= out[i + 3] && out[i + 1] <= out[i + 3] && out[i + 2] <= out[i + 3],
                "decoded BGRA remains premultiplied");
    require(!decoder.Decode(tiny, sizeof(tiny), outputs), "decoder refuses a foreign frame size");
    VideoFrame shortFrame;
    std::vector<std::vector<std::uint8_t>> coded;
    require(!encoder.Encode(shortFrame, false, 1, coded), "encoder refuses incomplete BGRA");
    require(!encoder.Encode(input, false, std::nan(""), coded),
            "encoder refuses non-finite timestamp");
    std::puts("Visit video: native H264 baseline, incremental frames, forced keys, transparent "
              "alpha and hostile input passed");
#else
    require(!VideoAvailable() && !decoder.Start(error) && !error.empty(),
            "missing optional coders report unavailable and preserve raw fallback");
    std::puts("Visit video: packet validation and unavailable-codec raw fallback passed");
#endif
}
} // namespace
int main()
{
    try
    {
        run();
        return 0;
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "Visit video: %s\n", e.what());
        return 1;
    }
}
