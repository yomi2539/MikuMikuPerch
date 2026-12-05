#include "VisitVideo.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>
#ifdef PERCH_VISIT_HAS_FFMPEG
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavutil/error.h>
#include <libavutil/opt.h>
}
#endif

namespace MikuMikuDesktopPerch::Visit
{
namespace
{
constexpr int W = VideoFrame::Width, H = VideoFrame::Height;
constexpr size_t PacketMost = 512u << 10;
struct Bits
{
    std::vector<std::uint8_t> bytes;
    size_t at = 0;
    bool bad = false;
    unsigned bit()
    {
        if (at >= bytes.size() * 8)
        {
            bad = true;
            return 0;
        }
        const unsigned out = bytes[at / 8] >> (7 - at % 8) & 1;
        ++at;
        return out;
    }
    unsigned get(int n)
    {
        unsigned out = 0;
        while (n--)
            out = (out << 1) | bit();
        return out;
    }
    unsigned golomb()
    {
        int zeros = 0;
        while (!bit() && !bad)
        {
            if (++zeros >= 31)
            {
                bad = true;
                return 0;
            }
        }
        return (1u << zeros) - 1 + get(zeros);
    }
};
Bits unescape(const std::uint8_t *nal, size_t size)
{
    Bits bits;
    bits.bytes.reserve(size);
    int zeros = 0;
    for (size_t i = 1; i < size; ++i)
    {
        const auto byte = nal[i];
        if (zeros >= 2 && byte == 3)
        {
            if (i + 1 >= size || nal[i + 1] > 3)
            {
                bits.bad = true;
                return bits;
            }
            zeros = 0;
            continue;
        }
        bits.bytes.push_back(byte);
        zeros = byte == 0 ? zeros + 1 : 0;
    }
    return bits;
}
bool sequenceRight(const std::uint8_t *nal, size_t size)
{
    auto bits = unescape(nal, size);
    if (bits.bad || bits.get(8) != 66)
        return false;
    const auto constraints = bits.get(8);
    const auto level = bits.get(8);
    if ((constraints & 3) || level < 10 || level > 52 || bits.golomb() > 31 || bits.golomb() > 12)
        return false;
    const auto order = bits.golomb();
    if (order == 0)
    {
        if (bits.golomb() > 12)
            return false;
    }
    else if (order != 2)
        return false;
    if (bits.golomb() > 16)
        return false;
    bits.bit();
    const auto across = bits.golomb(), down = bits.golomb();
    if (across != W / 16 - 1 || down != 2 * H / 16 - 1 || bits.bit() != 1)
        return false;
    bits.bit();
    // Coded macroblocks and displayed size must both be fixed. Cropping cannot hide a
    // larger or differently shaped surface from the decoder allocation checks.
    if (bits.bit())
        for (int i = 0; i < 4; ++i)
            if (bits.golomb() != 0)
                return false;
    bits.bit();
    return !bits.bad;
}
bool pictureParametersRight(const std::uint8_t *nal, size_t size)
{
    auto bits = unescape(nal, size);
    if (bits.golomb() > 255 || bits.golomb() > 31 || bits.bit() != 0)
        return false;
    bits.bit();
    // Baseline encoder output has no flexible macroblock ordering / slice-group maps.
    return bits.golomb() == 0 && !bits.bad;
}
#ifdef PERCH_VISIT_HAS_FFMPEG
std::wstring errorText(int status)
{
    char text[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(status, text, sizeof(text));
    std::wstring out;
    for (const unsigned char *p = reinterpret_cast<unsigned char *>(text); *p; ++p)
        out.push_back(*p);
    return out;
}
const AVCodec *encoderCodec()
{
    if (const auto *codec = avcodec_find_encoder_by_name("libx264"))
        return codec;
    return avcodec_find_encoder_by_name("libopenh264");
}
void fillFrame(const std::vector<std::uint8_t> &bgra, AVFrame *frame)
{
    for (int r = 0; r < H; ++r)
    {
        const auto *p = bgra.data() + static_cast<size_t>(r) * W * 4;
        auto *row = frame->data[0] + static_cast<size_t>(r) * frame->linesize[0];
        auto *alpha = frame->data[0] + static_cast<size_t>(r + H) * frame->linesize[0];
        for (int c = 0; c < W; ++c)
        {
            const int b = p[c * 4], g = p[c * 4 + 1], red = p[c * 4 + 2], a = p[c * 4 + 3];
            row[c] = static_cast<std::uint8_t>(16 + ((66 * red + 129 * g + 25 * b + 128) >> 8));
            alpha[c] = static_cast<std::uint8_t>(16 + (a * 219 + 127) / 255);
        }
    }
    for (int r = 0; r < H / 2; ++r)
    {
        const auto *p0 = bgra.data() + static_cast<size_t>(2 * r) * W * 4;
        const auto *p1 = p0 + static_cast<size_t>(W) * 4;
        auto *u = frame->data[1] + static_cast<size_t>(r) * frame->linesize[1];
        auto *v = frame->data[2] + static_cast<size_t>(r) * frame->linesize[2];
        for (int c = 0; c < W / 2; ++c)
        {
            int b = 0, g = 0, red = 0;
            for (const auto *p : {p0 + c * 8, p0 + c * 8 + 4, p1 + c * 8, p1 + c * 8 + 4})
            {
                b += p[0];
                g += p[1];
                red += p[2];
            }
            b = (b + 2) / 4;
            g = (g + 2) / 4;
            red = (red + 2) / 4;
            u[c] = static_cast<std::uint8_t>(
                std::clamp(128 + ((-38 * red - 74 * g + 112 * b + 128) >> 8), 0, 255));
            v[c] = static_cast<std::uint8_t>(
                std::clamp(128 + ((112 * red - 94 * g - 18 * b + 128) >> 8), 0, 255));
        }
    }
    for (int r = H / 2; r < H; ++r)
    {
        std::memset(frame->data[1] + static_cast<size_t>(r) * frame->linesize[1], 128, W / 2);
        std::memset(frame->data[2] + static_cast<size_t>(r) * frame->linesize[2], 128, W / 2);
    }
}
bool readFrame(const AVFrame *frame, VideoFrame &out)
{
    if (frame->width != W || frame->height != 2 * H || frame->format != AV_PIX_FMT_YUV420P ||
        !frame->data[0] || !frame->data[1] || !frame->data[2] || frame->linesize[0] < W ||
        frame->linesize[1] < W / 2 || frame->linesize[2] < W / 2)
        return false;
    out.pixels.resize(static_cast<size_t>(W) * H * 4);
    for (int r = 0; r < H; ++r)
    {
        const auto *row = frame->data[0] + static_cast<size_t>(r) * frame->linesize[0];
        const auto *alpha = frame->data[0] + static_cast<size_t>(r + H) * frame->linesize[0];
        const auto *u = frame->data[1] + static_cast<size_t>(r / 2) * frame->linesize[1];
        const auto *v = frame->data[2] + static_cast<size_t>(r / 2) * frame->linesize[2];
        auto *p = out.pixels.data() + static_cast<size_t>(r) * W * 4;
        for (int c = 0; c < W; ++c)
        {
            int a = std::clamp(((alpha[c] - 16) * 255 + 109) / 219, 0, 255);
            if (a < 8)
            {
                std::memset(p + c * 4, 0, 4);
                continue;
            }
            if (a > 247)
                a = 255;
            const int y = 298 * (row[c] - 16), d = u[c / 2] - 128, e = v[c / 2] - 128;
            p[c * 4] = static_cast<std::uint8_t>(std::clamp((y + 516 * d + 128) >> 8, 0, a));
            p[c * 4 + 1] =
                static_cast<std::uint8_t>(std::clamp((y - 100 * d - 208 * e + 128) >> 8, 0, a));
            p[c * 4 + 2] = static_cast<std::uint8_t>(std::clamp((y + 409 * e + 128) >> 8, 0, a));
            p[c * 4 + 3] = static_cast<std::uint8_t>(a);
        }
    }
    return true;
}
#endif
} // namespace
bool VideoLooksRight(const std::uint8_t *data, size_t size)
{
    if (!data || size < 5 || size > PacketMost)
        return false;
    std::vector<std::pair<size_t, size_t>> units;
    size_t start = std::string::npos, first = 0;
    for (size_t i = 0; i + 2 < size; ++i)
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1)
        {
            if (start != std::string::npos)
            {
                size_t end = i;
                while (end > start && data[end - 1] == 0)
                    --end;
                units.emplace_back(start, end);
            }
            else
                first = i;
            start = i + 3;
            i += 2;
            if (units.size() > 64)
                return false;
        }
    if (start == std::string::npos || start >= size || first > 16)
        return false;
    for (size_t i = 0; i < first; ++i)
        if (data[i])
            return false;
    size_t end = size;
    while (end > start && data[end - 1] == 0)
        --end;
    units.emplace_back(start, end);
    if (units.size() > 64)
        return false;
    bool slice = false;
    for (const auto &[from, to] : units)
    {
        if (to - from < 2)
            return false;
        const auto header = data[from];
        if (header & 0x80)
            return false;
        switch (header & 31)
        {
        case 1:
        case 5:
            slice = true;
            break;
        case 6:
        case 9:
            break;
        case 8:
            if (!pictureParametersRight(data + from, to - from))
                return false;
            break;
        case 7:
            if (!sequenceRight(data + from, to - from))
                return false;
            break;
        default:
            return false;
        }
    }
    return slice;
}

struct VideoEncoder::State
{
#ifdef PERCH_VISIT_HAS_FFMPEG
    AVCodecContext *codec = nullptr;
    AVFrame *frame = nullptr;
    AVPacket *packet = nullptr;
    std::int64_t previous = -1;
    ~State()
    {
        av_packet_free(&packet);
        av_frame_free(&frame);
        avcodec_free_context(&codec);
    }
#endif
};
struct VideoDecoder::State
{
#ifdef PERCH_VISIT_HAS_FFMPEG
    AVCodecContext *codec = nullptr;
    AVFrame *frame = nullptr;
    AVPacket *packet = nullptr;
    std::uint64_t packets = 0, frames = 0;
    std::wstring lastError;
    ~State()
    {
        av_packet_free(&packet);
        av_frame_free(&frame);
        avcodec_free_context(&codec);
    }
#endif
};
VideoEncoder::VideoEncoder() = default;
VideoEncoder::~VideoEncoder() = default;
VideoDecoder::VideoDecoder() = default;
VideoDecoder::~VideoDecoder() = default;

bool VideoEncoder::Start(int fps, int bitsPerSecond, std::wstring &error)
{
    state.reset();
    error.clear();
    if (fps < 1 || fps > 60 || bitsPerSecond < 100000 || bitsPerSecond > 20000000)
    {
        error = L"H.264 needs 1 to 60 fps and 100000 to 20000000 bits per second.";
        return false;
    }
#ifdef PERCH_VISIT_HAS_FFMPEG
    const auto *codec = encoderCodec();
    if (!codec)
    {
        error = L"No software H.264 encoder is installed.";
        return false;
    }
    auto next = std::make_unique<State>();
    next->codec = avcodec_alloc_context3(codec);
    next->frame = av_frame_alloc();
    next->packet = av_packet_alloc();
    if (!next->codec || !next->frame || !next->packet)
    {
        error = L"Could not allocate the H.264 encoder.";
        return false;
    }
    auto *context = next->codec;
    context->log_level_offset = AV_LOG_INFO - AV_LOG_WARNING;
    context->width = W;
    context->height = 2 * H;
    context->pix_fmt = AV_PIX_FMT_YUV420P;
    context->time_base = {1, 1000000};
    context->framerate = {fps, 1};
    context->bit_rate = bitsPerSecond;
    context->gop_size = fps * 2;
    context->max_b_frames = 0;
    context->profile = 66;
    context->level = fps > 30 ? 42 : 40;
    context->thread_count = 1;
    context->flags |= AV_CODEC_FLAG_LOW_DELAY;
    context->color_range = AVCOL_RANGE_MPEG;
    context->colorspace = AVCOL_SPC_SMPTE170M;
    av_opt_set(context->priv_data, "preset", "ultrafast", 0);
    av_opt_set(context->priv_data, "tune", "zerolatency", 0);
    av_opt_set(context->priv_data, "profile", "baseline", 0);
    av_opt_set(context->priv_data, "x264-params", "repeat-headers=1:annexb=1:aud=1:scenecut=0", 0);
    av_opt_set(context->priv_data, "forced-idr", "1", 0);
    int result = avcodec_open2(context, codec, nullptr);
    if (result < 0)
    {
        error = L"Could not start the H.264 encoder: " + errorText(result);
        return false;
    }
    next->frame->format = context->pix_fmt;
    next->frame->width = W;
    next->frame->height = 2 * H;
    result = av_frame_get_buffer(next->frame, 32);
    if (result < 0)
    {
        error = L"Could not allocate the H.264 frame: " + errorText(result);
        return false;
    }
    state = std::move(next);
    return true;
#else
    error = L"H.264 support is unavailable; raw transparent pictures are available.";
    return false;
#endif
}
bool VideoEncoder::Encode(const VideoFrame &frame, bool key, double seconds,
                          std::vector<std::vector<std::uint8_t>> &coded)
{
    if (!state || frame.pixels.size() != static_cast<size_t>(W) * H * 4 ||
        !std::isfinite(seconds) || seconds < 0 || seconds > 1000000000)
        return false;
#ifdef PERCH_VISIT_HAS_FFMPEG
    if (av_frame_make_writable(state->frame) < 0)
        return false;
    fillFrame(frame.pixels, state->frame);
    auto time = static_cast<std::int64_t>(std::llround(seconds * 1000000));
    if (time <= state->previous)
        time = state->previous + 1;
    state->frame->pts = time;
    state->previous = time;
    state->frame->pict_type = key ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
    if (avcodec_send_frame(state->codec, state->frame) < 0)
        return false;
    std::vector<std::vector<std::uint8_t>> output;
    while (true)
    {
        const int result = avcodec_receive_packet(state->codec, state->packet);
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
            break;
        if (result < 0)
            return false;
        const auto size = static_cast<size_t>(state->packet->size);
        const bool right = VideoLooksRight(state->packet->data, size);
        if (right)
            output.emplace_back(state->packet->data, state->packet->data + size);
        av_packet_unref(state->packet);
        if (!right)
            return false;
    }
    coded.insert(coded.end(), std::make_move_iterator(output.begin()),
                 std::make_move_iterator(output.end()));
    return true;
#else
    return false;
#endif
}
void VideoEncoder::SetBitRate(int value)
{
#ifdef PERCH_VISIT_HAS_FFMPEG
    if (state && value >= 100000 && value <= 20000000)
        state->codec->bit_rate = value;
#endif
}
bool VideoEncoder::Started() const
{
    return state != nullptr;
}

bool VideoDecoder::Start(std::wstring &error)
{
    state.reset();
    error.clear();
#ifdef PERCH_VISIT_HAS_FFMPEG
    const auto *decoder = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!decoder)
    {
        error = L"No H.264 decoder is installed.";
        return false;
    }
    auto next = std::make_unique<State>();
    next->codec = avcodec_alloc_context3(decoder);
    next->frame = av_frame_alloc();
    next->packet = av_packet_alloc();
    if (!next->codec || !next->frame || !next->packet)
    {
        error = L"Could not allocate the H.264 decoder.";
        return false;
    }
    next->codec->thread_count = 1;
    next->codec->thread_type = 0;
    next->codec->flags |= AV_CODEC_FLAG_LOW_DELAY;
    next->codec->max_pixels = static_cast<std::int64_t>(W) * 2 * H;
    next->codec->err_recognition = AV_EF_CRCCHECK | AV_EF_BITSTREAM | AV_EF_BUFFER | AV_EF_EXPLODE;
    next->codec->error_concealment = 0;
    const int result = avcodec_open2(next->codec, decoder, nullptr);
    if (result < 0)
    {
        error = L"Could not start the H.264 decoder: " + errorText(result);
        return false;
    }
    state = std::move(next);
    return true;
#else
    error = L"H.264 support is unavailable; raw transparent pictures are available.";
    return false;
#endif
}
bool VideoDecoder::Decode(const std::uint8_t *data, size_t size, std::vector<VideoFrame> &frames)
{
    if (!state || !VideoLooksRight(data, size))
        return false;
#ifdef PERCH_VISIT_HAS_FFMPEG
    av_packet_unref(state->packet);
    int result = av_new_packet(state->packet, static_cast<int>(size));
    if (result < 0)
        return false;
    std::memcpy(state->packet->data, data, size);
    result = avcodec_send_packet(state->codec, state->packet);
    av_packet_unref(state->packet);
    if (result < 0)
    {
        state->lastError = errorText(result);
        avcodec_flush_buffers(state->codec);
        return false;
    }
    ++state->packets;
    std::vector<VideoFrame> output;
    while (true)
    {
        result = avcodec_receive_frame(state->codec, state->frame);
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
            break;
        if (result < 0)
        {
            state->lastError = errorText(result);
            avcodec_flush_buffers(state->codec);
            return false;
        }
        VideoFrame frame;
        const bool valid = readFrame(state->frame, frame);
        av_frame_unref(state->frame);
        if (!valid)
        {
            state->lastError = L"The H.264 frame dimensions or pixel format were invalid.";
            avcodec_flush_buffers(state->codec);
            return false;
        }
        output.push_back(std::move(frame));
    }
    state->frames += output.size();
    frames.insert(frames.end(), std::make_move_iterator(output.begin()),
                  std::make_move_iterator(output.end()));
    return true;
#else
    return false;
#endif
}
bool VideoDecoder::Started() const
{
    return state != nullptr;
}
std::wstring VideoDecoder::Describe() const
{
#ifdef PERCH_VISIT_HAS_FFMPEG
    if (state)
        return L"FFmpeg H.264: " + std::to_wstring(state->packets) + L" packets, " +
               std::to_wstring(state->frames) + L" frames" +
               (state->lastError.empty() ? L"" : L"; " + state->lastError);
#endif
    return L"H.264 decoder is stopped.";
}
bool VideoAvailable()
{
    static const bool available = []() {
        VideoEncoder encoder;
        VideoDecoder decoder;
        std::wstring error;
        return encoder.Start(25, 600000, error) && decoder.Start(error);
    }();
    return available;
}
} // namespace MikuMikuDesktopPerch::Visit
