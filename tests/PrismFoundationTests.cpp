#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "core/Config.hpp"
#include "core/FrameData.hpp"
#include "effects/ColorGradeEffect.hpp"
#include "effects/EffectChain.hpp"
#include "effects/StylizedEffect.hpp"
#include "export/AsciiExporter.hpp"
#include "export/ExportManager.hpp"
#include "export/ExportTypes.hpp"
#include "rendering/AsciiRenderer.hpp"
#include "rendering/Framebuffer.hpp"
#include "rendering/GlyphAtlas.hpp"
#include "rendering/Renderer.hpp"
#include "rendering/Texture2D.hpp"
#include "utils/Error.hpp"
#include "utils/Log.hpp"
#include "utils/Paths.hpp"
#include "video/AsyncVideoPlayer.hpp"
#include "video/BoundedFrameQueue.hpp"
#include "video/FFmpegRAII.hpp"
#include "video/VideoDecoder.hpp"

#include <glad/gl.h>
#include <GLFW/glfw3.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <thread>
#include <vector>

namespace {

struct ScopedTempFile {
    std::filesystem::path path;
    ~ScopedTempFile() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

struct ScopedTempDir {
    std::filesystem::path path;
    ~ScopedTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

bool createSyntheticVideoWithAudio(
    const std::filesystem::path& outputPath,
    int width,
    int height,
    int fps,
    double durationSeconds
) {
    AVFormatContext* rawFmt = nullptr;
    const std::string outStr = outputPath.string();
    if (avformat_alloc_output_context2(&rawFmt, nullptr, nullptr, outStr.c_str()) < 0 || rawFmt == nullptr) {
        return false;
    }
    struct FmtGuard {
        AVFormatContext* ctx = nullptr;
        ~FmtGuard() {
            if (ctx != nullptr) {
                if ((ctx->oformat->flags & AVFMT_NOFILE) == 0 && ctx->pb != nullptr) {
                    avio_closep(&ctx->pb);
                }
                avformat_free_context(ctx);
            }
        }
    } fmtGuard{rawFmt};

    const AVCodec* vEnc = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
    const AVCodec* aEnc = avcodec_find_encoder(AV_CODEC_ID_AAC);
    if (vEnc == nullptr || aEnc == nullptr) {
        return false;
    }

    AVStream* vStream = avformat_new_stream(rawFmt, nullptr);
    AVStream* aStream = avformat_new_stream(rawFmt, nullptr);
    if (vStream == nullptr || aStream == nullptr) {
        return false;
    }

    prism::video::AVCodecContextPtr vCtx(avcodec_alloc_context3(vEnc));
    prism::video::AVCodecContextPtr aCtx(avcodec_alloc_context3(aEnc));
    if (!vCtx || !aCtx) {
        return false;
    }

    vCtx->codec_id = AV_CODEC_ID_MPEG4;
    vCtx->width = width;
    vCtx->height = height;
    vCtx->time_base = AVRational{1, fps};
    vCtx->framerate = AVRational{fps, 1};
    vCtx->gop_size = 12;
    vCtx->max_b_frames = 0;
    vCtx->pix_fmt = AV_PIX_FMT_YUV420P;
    if ((rawFmt->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
        vCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }
    if (avcodec_open2(vCtx.get(), vEnc, nullptr) < 0) {
        return false;
    }
    if (avcodec_parameters_from_context(vStream->codecpar, vCtx.get()) < 0) {
        return false;
    }
    vStream->time_base = vCtx->time_base;

    aCtx->codec_id = AV_CODEC_ID_AAC;
    aCtx->sample_rate = 44100;
    aCtx->sample_fmt = AV_SAMPLE_FMT_FLTP;
    av_channel_layout_default(&aCtx->ch_layout, 2);
    aCtx->bit_rate = 128000;
    aCtx->time_base = AVRational{1, aCtx->sample_rate};
    if ((rawFmt->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
        aCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }
    if (avcodec_open2(aCtx.get(), aEnc, nullptr) < 0) {
        return false;
    }
    if (avcodec_parameters_from_context(aStream->codecpar, aCtx.get()) < 0) {
        return false;
    }
    aStream->time_base = aCtx->time_base;

    if ((rawFmt->oformat->flags & AVFMT_NOFILE) == 0) {
        if (avio_open(&rawFmt->pb, outStr.c_str(), AVIO_FLAG_WRITE) < 0) {
            return false;
        }
    }
    if (avformat_write_header(rawFmt, nullptr) < 0) {
        return false;
    }

    prism::video::AVFramePtr vFrame(av_frame_alloc());
    prism::video::AVFramePtr aFrame(av_frame_alloc());
    prism::video::AVPacketPtr pkt(av_packet_alloc());
    if (!vFrame || !aFrame || !pkt) {
        return false;
    }

    vFrame->format = vCtx->pix_fmt;
    vFrame->width = width;
    vFrame->height = height;
    if (av_frame_get_buffer(vFrame.get(), 0) < 0) {
        return false;
    }

    aFrame->format = aCtx->sample_fmt;
    aFrame->sample_rate = aCtx->sample_rate;
    aFrame->nb_samples = aCtx->frame_size > 0 ? aCtx->frame_size : 1024;
    if (av_channel_layout_copy(&aFrame->ch_layout, &aCtx->ch_layout) < 0 ||
        av_frame_get_buffer(aFrame.get(), 0) < 0) {
        return false;
    }

    auto drain = [&](AVCodecContext* c, AVStream* s) -> bool {
        while (true) {
            const int ret = avcodec_receive_packet(c, pkt.get());
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
                return true;
            }
            if (ret < 0) {
                return false;
            }
            av_packet_rescale_ts(pkt.get(), c->time_base, s->time_base);
            pkt->stream_index = s->index;
            if (av_interleaved_write_frame(rawFmt, pkt.get()) < 0) {
                return false;
            }
        }
    };

    const int totalVideoFrames = static_cast<int>(std::ceil(durationSeconds * fps));
    const std::int64_t totalAudioSamples = static_cast<std::int64_t>(std::ceil(durationSeconds * aCtx->sample_rate));
    int nextVideoIdx = 0;
    std::int64_t nextAudioPts = 0;

    while (nextVideoIdx < totalVideoFrames || nextAudioPts < totalAudioSamples) {
        const bool writeVideo =
            (nextVideoIdx < totalVideoFrames) &&
            (nextAudioPts >= totalAudioSamples ||
             av_compare_ts(nextVideoIdx, vCtx->time_base, nextAudioPts, aCtx->time_base) <= 0);
        if (writeVideo) {
            if (av_frame_make_writable(vFrame.get()) < 0) {
                return false;
            }
            const std::uint8_t yVal = static_cast<std::uint8_t>(40 + (nextVideoIdx * 7) % 180);
            for (int y = 0; y < height; ++y) {
                std::memset(vFrame->data[0] + y * vFrame->linesize[0], yVal, static_cast<std::size_t>(width));
            }
            for (int y = 0; y < height / 2; ++y) {
                std::memset(
                    vFrame->data[1] + y * vFrame->linesize[1],
                    static_cast<int>(90 + (nextVideoIdx * 4) % 80),
                    static_cast<std::size_t>(width / 2)
                );
                std::memset(
                    vFrame->data[2] + y * vFrame->linesize[2],
                    static_cast<int>(150 - (nextVideoIdx * 3) % 70),
                    static_cast<std::size_t>(width / 2)
                );
            }
            vFrame->pts = nextVideoIdx++;
            if (avcodec_send_frame(vCtx.get(), vFrame.get()) < 0 || !drain(vCtx.get(), vStream)) {
                return false;
            }
        } else {
            if (av_frame_make_writable(aFrame.get()) < 0) {
                return false;
            }
            const int n = aFrame->nb_samples;
            for (int ch = 0; ch < 2; ++ch) {
                auto* out = reinterpret_cast<float*>(aFrame->data[ch]);
                for (int i = 0; i < n; ++i) {
                    const double t = static_cast<double>(nextAudioPts + i) / static_cast<double>(aCtx->sample_rate);
                    out[i] = 0.25f * static_cast<float>(std::sin(2.0 * 3.14159265358979 * 440.0 * t));
                }
            }
            aFrame->pts = nextAudioPts;
            nextAudioPts += n;
            if (avcodec_send_frame(aCtx.get(), aFrame.get()) < 0 || !drain(aCtx.get(), aStream)) {
                return false;
            }
        }
    }

    avcodec_send_frame(vCtx.get(), nullptr);
    if (!drain(vCtx.get(), vStream)) {
        return false;
    }
    avcodec_send_frame(aCtx.get(), nullptr);
    if (!drain(aCtx.get(), aStream)) {
        return false;
    }
    return av_write_trailer(rawFmt) >= 0;
}

// Generates a real encoded video file in-process via FFmpeg muxer/encoder for reproducible testing.
bool createSyntheticVideo(
    const std::filesystem::path& outputPath,
    AVCodecID codecId,
    int width,
    int height,
    int timeBaseDen,
    const std::vector<std::int64_t>& ptsTicks
) {
    AVFormatContext* rawFmt = nullptr;
    const std::string outStr = outputPath.string();
    if (avformat_alloc_output_context2(&rawFmt, nullptr, nullptr, outStr.c_str()) < 0 || rawFmt == nullptr) {
        return false;
    }
    struct FmtGuard {
        AVFormatContext* ctx = nullptr;
        ~FmtGuard() {
            if (ctx != nullptr) {
                if ((ctx->oformat->flags & AVFMT_NOFILE) == 0 && ctx->pb != nullptr) {
                    avio_closep(&ctx->pb);
                }
                avformat_free_context(ctx);
            }
        }
    } fmtGuard{rawFmt};

    const AVCodec* encoder = avcodec_find_encoder(codecId);
    if (encoder == nullptr) {
        return false;
    }

    AVStream* stream = avformat_new_stream(rawFmt, nullptr);
    if (stream == nullptr) {
        return false;
    }

    prism::video::AVCodecContextPtr encCtx(avcodec_alloc_context3(encoder));
    if (!encCtx) {
        return false;
    }

    encCtx->codec_id = codecId;
    encCtx->width = width;
    encCtx->height = height;
    encCtx->time_base = AVRational{1, timeBaseDen};
    encCtx->framerate = AVRational{timeBaseDen, 1};
    encCtx->gop_size = 10;
    encCtx->max_b_frames = 0;
    encCtx->pix_fmt = AV_PIX_FMT_YUV420P;
    if ((rawFmt->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
        encCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    if (avcodec_open2(encCtx.get(), encoder, nullptr) < 0) {
        return false;
    }
    if (avcodec_parameters_from_context(stream->codecpar, encCtx.get()) < 0) {
        return false;
    }
    stream->time_base = encCtx->time_base;

    if ((rawFmt->oformat->flags & AVFMT_NOFILE) == 0) {
        if (avio_open(&rawFmt->pb, outStr.c_str(), AVIO_FLAG_WRITE) < 0) {
            return false;
        }
    }
    if (avformat_write_header(rawFmt, nullptr) < 0) {
        return false;
    }

    prism::video::AVFramePtr frame(av_frame_alloc());
    prism::video::AVPacketPtr pkt(av_packet_alloc());
    if (!frame || !pkt) {
        return false;
    }

    frame->format = encCtx->pix_fmt;
    frame->width = width;
    frame->height = height;
    if (av_frame_get_buffer(frame.get(), 0) < 0) {
        return false;
    }

    auto drainEncoder = [&]() -> bool {
        while (true) {
            const int ret = avcodec_receive_packet(encCtx.get(), pkt.get());
            if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
                return true;
            }
            if (ret < 0) {
                return false;
            }
            av_packet_rescale_ts(pkt.get(), encCtx->time_base, stream->time_base);
            pkt->stream_index = stream->index;
            if (av_interleaved_write_frame(rawFmt, pkt.get()) < 0) {
                return false;
            }
            av_packet_unref(pkt.get());
        }
    };

    for (std::size_t i = 0; i < ptsTicks.size(); ++i) {
        if (av_frame_make_writable(frame.get()) < 0) {
            return false;
        }
        const uint8_t luma = static_cast<uint8_t>((i * 25 + 40) % 220);
        for (int y = 0; y < height; ++y) {
            std::memset(frame->data[0] + y * frame->linesize[0], luma, static_cast<std::size_t>(width));
        }
        for (int y = 0; y < height / 2; ++y) {
            std::memset(frame->data[1] + y * frame->linesize[1], 128, static_cast<std::size_t>(width / 2));
            std::memset(frame->data[2] + y * frame->linesize[2], 128, static_cast<std::size_t>(width / 2));
        }
        frame->pts = ptsTicks[i];
        if (avcodec_send_frame(encCtx.get(), frame.get()) < 0 || !drainEncoder()) {
            return false;
        }
    }

    if (avcodec_send_frame(encCtx.get(), nullptr) < 0 || !drainEncoder()) {
        return false;
    }
    return av_write_trailer(rawFmt) >= 0;
}

template <typename Pred>
bool waitUntil(Pred&& pred, std::chrono::milliseconds timeout = std::chrono::milliseconds(4000)) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return pred();
}

}  // namespace

TEST_SUITE_BEGIN("unit");

TEST_CASE("Result holds value or structured error") {
    prism::utils::Result<int> ok(42);
    REQUIRE(ok.hasValue());
    CHECK(ok.value() == 42);

    prism::utils::Result<int> err(prism::utils::Error{
        .code = prism::utils::ErrorCode::InvalidArgument,
        .message = "bad input",
        .context = "test"
    });
    REQUIRE_FALSE(err.hasValue());
    CHECK(err.error().code == prism::utils::ErrorCode::InvalidArgument);
    CHECK(err.error().format() == "test: bad input");
}

TEST_CASE("Logger records and filters entries") {
    auto& logger = prism::utils::Logger::instance();
    logger.clearEntries();
    logger.setMinLevel(prism::utils::LogLevel::Debug);

    PRISM_LOG_INFO("test", "hello {}", 123);
    PRISM_LOG_WARN("test", "warning check");

    const auto entries = logger.entries();
    REQUIRE(entries.size() >= 2);
    CHECK(entries[entries.size() - 2].message == "hello 123");
    CHECK(entries[entries.size() - 1].level == prism::utils::LogLevel::Warn);
}

TEST_CASE("ConfigManager round-trips and clamps invalid values") {
    prism::core::AppConfig cfg = prism::core::ConfigManager::makeDefault();
    cfg.window.width = 100;
    cfg.effects.gamma = 9.0f;
    cfg.effects.brightness = 0.25f;
    cfg.effects.detailEnhancement = 2.0f;
    cfg.effects.selectedEffect = "Noir Monochrome";
    cfg.effects.effectIntensity = 0.75f;
    cfg.effects.bloom = {true, 0.8f};
    cfg.effects.glitch = {true, 0.4f};
    cfg.ascii.density = 250;
    cfg.ascii.edgeSensitivity = 5.0f;
    cfg.ascii.temporalStability = 0.8f;
    cfg.renderer.fitToWindow = false;
    cfg.renderer.showAsciiPreview = false;
    cfg.exportSettings.defaultFormat = "unsupported_fmt";

    const std::string jsonText = prism::core::ConfigManager::serializeToString(cfg);
    auto parsed = prism::core::ConfigManager::deserializeFromString(jsonText);
    REQUIRE(parsed.hasValue());

    CHECK(parsed.value().window.width == 640);
    CHECK(parsed.value().effects.gamma == doctest::Approx(2.5f));
    CHECK(parsed.value().effects.brightness == doctest::Approx(0.25f));
    CHECK(parsed.value().effects.detailEnhancement == doctest::Approx(1.0f));
    CHECK(parsed.value().effects.selectedEffect == "Noir Monochrome");
    CHECK(parsed.value().effects.effectIntensity == doctest::Approx(0.75f));
    CHECK(parsed.value().effects.bloom.enabled == true);
    CHECK(parsed.value().effects.bloom.intensity == doctest::Approx(0.8f));
    CHECK(parsed.value().effects.glitch.enabled == true);
    CHECK(parsed.value().ascii.density == 100);
    CHECK(parsed.value().ascii.edgeSensitivity == doctest::Approx(2.0f));
    CHECK(parsed.value().ascii.temporalStability == doctest::Approx(0.8f));
    CHECK(parsed.value().ascii.characterSpacing == doctest::Approx(1.0f));
    CHECK(parsed.value().renderer.fitToWindow == false);
    CHECK(parsed.value().renderer.showAsciiPreview == false);
    CHECK(parsed.value().exportSettings.defaultFormat == "ansi_txt");
}

TEST_CASE("ColorGradeEffect adjusts RGBA8 pixels accurately") {
    prism::core::VideoFrame frame;
    frame.width = 1;
    frame.height = 1;
    frame.format = prism::core::PixelFormat::RGBA8;
    frame.pixels = {100, 150, 200, 255};

    prism::core::EffectsConfig fx;
    fx.enabled = true;
    fx.brightness = 0.1f;
    fx.contrast = 1.0f;
    fx.gamma = 1.0f;
    fx.saturation = 1.0f;

    prism::effects::ColorGradeEffect effect(fx);
    effect.apply(frame);

    CHECK(frame.pixels[0] > 100);
    CHECK(frame.pixels[1] > 150);
    CHECK(frame.pixels[2] > 200);
    CHECK(frame.pixels[3] == 255);
}

TEST_CASE("AsciiExporter writes ANSI output cleanly") {
    prism::core::AsciiFrame frame;
    frame.columns = 2;
    frame.rows = 1;
    frame.cells = {
        prism::core::AsciiCell{.glyph = '#', .r = 255, .g = 0, .b = 0},
        prism::core::AsciiCell{.glyph = '@', .r = 0, .g = 255, .b = 0}
    };

    prism::core::ExportConfig exportCfg;
    exportCfg.outputDirectory = "exports";
    exportCfg.defaultFormat = "ansi_txt";

    const auto outPath = std::filesystem::temp_directory_path() / "prism_test_export.ans";
    std::filesystem::remove(outPath);

    auto res = prism::export_io::AsciiExporter::writeFrameToFile(outPath, frame, exportCfg);
    REQUIRE(res.hasValue());

    std::string content;
    {
        std::ifstream in(outPath, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        content = ss.str();
    }
    CHECK(content.find("\x1b[38;2;255;0;0m#") != std::string::npos);
    CHECK(content.find("\x1b[38;2;0;255;0m@") != std::string::npos);
    std::filesystem::remove(outPath);
}

TEST_CASE("StylizedEffect applies Noir Monochrome and respects intensity and enable toggle") {
    prism::core::VideoFrame frame;
    frame.width = 1;
    frame.height = 1;
    frame.format = prism::core::PixelFormat::RGBA8;
    frame.pixels = {200, 40, 20, 255};

    prism::core::EffectsConfig fx;
    fx.enabled = true;
    fx.selectedEffect = "Noir Monochrome";
    fx.effectIntensity = 1.0f;

    prism::effects::StylizedEffect effect(fx);
    effect.apply(frame);
    CHECK(frame.pixels[0] == frame.pixels[1]);
    CHECK(frame.pixels[1] == frame.pixels[2]);

    prism::core::VideoFrame disabledFrame;
    disabledFrame.width = 1;
    disabledFrame.height = 1;
    disabledFrame.format = prism::core::PixelFormat::RGBA8;
    disabledFrame.pixels = {200, 40, 20, 255};
    fx.enabled = false;
    effect.configure(fx);
    effect.apply(disabledFrame);
    CHECK(disabledFrame.pixels[0] == 200);
    CHECK(disabledFrame.pixels[1] == 40);
}

TEST_CASE("BoundedFrameQueue enforces capacity, bumps generation, and recycles buffers") {
    prism::video::BoundedFrameQueue queue(2);
    const std::uint64_t gen1 = queue.generation();

    prism::core::VideoFrame f1;
    f1.width = 4;
    f1.height = 4;
    f1.ptsSeconds = 0.1;
    f1.pixels.assign(4 * 4 * 4, 11);

    prism::core::VideoFrame f2;
    f2.width = 4;
    f2.height = 4;
    f2.ptsSeconds = 0.2;
    f2.pixels.assign(4 * 4 * 4, 22);

    REQUIRE(queue.push(std::move(f1), gen1));
    REQUIRE(queue.push(std::move(f2), gen1));
    CHECK(queue.size() == 2);

    prism::core::VideoFrame popped;
    REQUIRE(queue.tryPop(popped));
    CHECK(popped.ptsSeconds == doctest::Approx(0.1));
    queue.recycleFrame(std::move(popped));

    auto reused = queue.acquireBuffer();
    CHECK(reused.pixels.capacity() >= 64);

    const std::uint64_t gen2 = queue.flushAndBumpGeneration();
    CHECK(gen2 > gen1);
    CHECK(queue.size() == 0);

    // Push with stale generation must be rejected without blocking
    prism::core::VideoFrame stale;
    stale.pixels.assign(16, 0);
    CHECK_FALSE(queue.push(std::move(stale), gen1));
}

TEST_CASE("VideoDecoder decodes MP4, MOV, WebM across resolutions, FPS, and VFR") {
    const std::string ver = prism::video::VideoDecoder::ffmpegVersionString();
    CHECK_FALSE(ver.empty());
    CHECK(ver != "unknown");

    const auto tempDir = std::filesystem::temp_directory_path();

    // 1. MP4 (640x360 @ 24 fps)
    {
        ScopedTempFile mp4{tempDir / "prism_test_640x360_24fps.mp4"};
        std::vector<std::int64_t> pts(24);
        for (std::size_t i = 0; i < pts.size(); ++i) pts[i] = static_cast<std::int64_t>(i);
        REQUIRE(createSyntheticVideo(mp4.path, AV_CODEC_ID_MPEG4, 640, 360, 24, pts));

        prism::video::VideoDecoder dec;
        auto openRes = dec.open(mp4.path);
        REQUIRE(openRes.hasValue());
        CHECK(openRes.value().width == 640);
        CHECK(openRes.value().height == 360);
        CHECK(openRes.value().fps == doctest::Approx(24.0).epsilon(0.05));
        CHECK_FALSE(openRes.value().codecName.empty());

        prism::core::VideoFrame frame;
        REQUIRE(dec.decodeNextFrame(frame).value());
        CHECK(frame.width == 640);
        CHECK(frame.height == 360);
        CHECK(frame.expectedByteCount() == 640u * 360u * 4u);

        REQUIRE(dec.seekAndDecodeFrame(0.5, frame).value());
        CHECK(frame.ptsSeconds >= 0.45);
    }

    // 2. MOV (1280x720 @ 60 fps)
    {
        ScopedTempFile mov{tempDir / "prism_test_1280x720_60fps.mov"};
        std::vector<std::int64_t> pts(30);
        for (std::size_t i = 0; i < pts.size(); ++i) pts[i] = static_cast<std::int64_t>(i);
        REQUIRE(createSyntheticVideo(mov.path, AV_CODEC_ID_MPEG4, 1280, 720, 60, pts));

        prism::video::VideoDecoder dec;
        auto openRes = dec.open(mov.path);
        REQUIRE(openRes.hasValue());
        CHECK(openRes.value().width == 1280);
        CHECK(openRes.value().height == 720);
        CHECK(openRes.value().fps == doctest::Approx(60.0).epsilon(0.05));
    }

    // 3. WebM (320x240 @ 30 fps, VP8)
    {
        ScopedTempFile webm{tempDir / "prism_test_320x240_30fps.webm"};
        std::vector<std::int64_t> pts(15);
        for (std::size_t i = 0; i < pts.size(); ++i) pts[i] = static_cast<std::int64_t>(i);
        REQUIRE(createSyntheticVideo(webm.path, AV_CODEC_ID_VP8, 320, 240, 30, pts));

        prism::video::VideoDecoder dec;
        auto openRes = dec.open(webm.path);
        REQUIRE(openRes.hasValue());
        CHECK(openRes.value().width == 320);
        CHECK(openRes.value().height == 240);
        CHECK(openRes.value().codecName == "vp8");

        prism::core::VideoFrame frame;
        REQUIRE(dec.decodeNextFrame(frame).value());
        CHECK(frame.width == 320);
        CHECK(frame.height == 240);
    }

    // 4. Variable Frame Rate WebM (non-uniform millisecond timestamps)
    {
        ScopedTempFile vfr{tempDir / "prism_test_vfr.webm"};
        const std::vector<std::int64_t> vfrMs = {0, 16, 95, 112, 240, 260, 410};
        REQUIRE(createSyntheticVideo(vfr.path, AV_CODEC_ID_VP8, 480, 270, 1000, vfrMs));

        prism::video::VideoDecoder dec;
        auto openRes = dec.open(vfr.path);
        REQUIRE(openRes.hasValue());
        CHECK(openRes.value().width == 480);
        CHECK(openRes.value().height == 270);

        std::vector<double> decodedPts;
        prism::core::VideoFrame frame;
        while (true) {
            auto r = dec.decodeNextFrame(frame);
            REQUIRE(r.hasValue());
            if (!r.value()) break;
            decodedPts.push_back(frame.ptsSeconds);
        }
        REQUIRE(decodedPts.size() == vfrMs.size());
        CHECK(decodedPts[2] - decodedPts[1] > (decodedPts[1] - decodedPts[0]) * 2.0);
    }

    // 5. Unsupported / corrupt / missing media error handling
    {
        prism::video::VideoDecoder dec;
        auto missingRes = dec.open("nonexistent_video_file_12345.mp4");
        REQUIRE_FALSE(missingRes.hasValue());
        CHECK(missingRes.error().code == prism::utils::ErrorCode::FileNotFound);

        ScopedTempFile corrupt{tempDir / "prism_test_corrupt.mp4"};
        {
            std::ofstream out(corrupt.path, std::ios::binary);
            out << "NOT_A_VALID_VIDEO_CONTAINER_DATA";
        }
        auto corruptRes = dec.open(corrupt.path);
        REQUIRE_FALSE(corruptRes.hasValue());
        CHECK(corruptRes.error().code == prism::utils::ErrorCode::VideoOpenFailed);
    }
}

TEST_CASE("AsyncVideoPlayer opens, buffers, steps, seeks, and plays without blocking") {
    const auto tempPath = std::filesystem::temp_directory_path() / "prism_async_test.mp4";
    ScopedTempFile guard{tempPath};
    std::vector<std::int64_t> pts(30);
    for (std::size_t i = 0; i < pts.size(); ++i) pts[i] = static_cast<std::int64_t>(i);
    REQUIRE(createSyntheticVideo(tempPath, AV_CODEC_ID_MPEG4, 320, 180, 30, pts));

    prism::video::AsyncVideoPlayer player(4);
    player.setLoopPlayback(false);
    player.openAsync(tempPath.string());

    REQUIRE(waitUntil([&] {
        return player.playbackState() == prism::core::PlaybackState::Loaded;
    }));

    const auto info = player.mediaInfo();
    CHECK(info.loaded);
    CHECK(info.width == 320);
    CHECK(info.height == 180);

    prism::core::VideoFrame displayFrame;
    REQUIRE(waitUntil([&] { return player.pollFrameForDisplay(displayFrame); }));
    CHECK(displayFrame.width == 320);
    CHECK(displayFrame.ptsSeconds == doctest::Approx(0.0).epsilon(0.05));

    // Step forward while paused
    player.stepForward();
    REQUIRE(waitUntil([&] { return player.pollFrameForDisplay(displayFrame); }));
    const double ptsAfterStep = displayFrame.ptsSeconds;
    CHECK(ptsAfterStep > 0.0);

    // Seek to 0.5s
    player.seekSeconds(0.5);
    REQUIRE(waitUntil([&] { return player.pollFrameForDisplay(displayFrame); }));
    CHECK(displayFrame.ptsSeconds >= 0.4);

    // Play and advance frames via timestamp sync
    player.play();
    REQUIRE(player.playbackState() == prism::core::PlaybackState::Playing);
    const bool advanced = waitUntil([&] {
        player.pollFrameForDisplay(displayFrame);
        return player.playbackState() == prism::core::PlaybackState::EndOfFile ||
               displayFrame.ptsSeconds > 0.65;
    });
    CHECK(advanced);

    player.closeAsync();
    CHECK(player.playbackState() == prism::core::PlaybackState::Idle);
}

TEST_CASE("ConfigManager handles missing files, malformed JSON, partial schemas, and file round-trip") {
    const auto tempDir = std::filesystem::temp_directory_path();
    const ScopedTempFile missingFile{tempDir / "prism_missing_cfg_test.json"};
    std::filesystem::remove(missingFile.path);

    auto missingRes = prism::core::ConfigManager::loadFromFile(missingFile.path);
    REQUIRE_FALSE(missingRes.hasValue());
    CHECK(missingRes.error().code == prism::utils::ErrorCode::FileNotFound);

    const ScopedTempFile corruptFile{tempDir / "prism_corrupt_cfg_test.json"};
    {
        std::ofstream out(corruptFile.path, std::ios::binary | std::ios::trunc);
        out << "{ invalid_json: [1, 2, ";
    }
    auto corruptRes = prism::core::ConfigManager::loadFromFile(corruptFile.path);
    REQUIRE_FALSE(corruptRes.hasValue());
    CHECK(corruptRes.error().code == prism::utils::ErrorCode::ParseError);

    // Partial schema + null fields + extreme bounds clamp cleanly without crashing
    auto partialRes = prism::core::ConfigManager::deserializeFromString(
        R"({"window":{"width":120,"height":99999},"ascii":{"density":-10,"characterScale":99.0,"characterSet":"UnknownSet"},"effects":{"gamma":-2.0,"contrast":50.0},"renderer":{"previewQuality":"InvalidTier"}})"
    );
    REQUIRE(partialRes.hasValue());
    CHECK(partialRes.value().window.width == 640);
    CHECK(partialRes.value().window.height == 4320);
    CHECK(partialRes.value().ascii.density == 10);
    CHECK(partialRes.value().ascii.characterScale == doctest::Approx(2.5f));
    CHECK(partialRes.value().ascii.characterSet == "Standard");
    CHECK(partialRes.value().effects.gamma == doctest::Approx(0.3f));
    CHECK(partialRes.value().effects.contrast == doctest::Approx(2.5f));
    CHECK(partialRes.value().renderer.previewQuality == "Balanced");

    // Full saveToFile + loadFromFile round-trip
    const ScopedTempFile savedCfg{tempDir / "prism_saved_cfg_roundtrip.json"};
    prism::core::AppConfig srcCfg = prism::core::ConfigManager::makeDefault();
    srcCfg.window.width = 1600;
    srcCfg.window.height = 960;
    srcCfg.ascii.density = 78;
    srcCfg.ascii.characterSet = "Dense";
    srcCfg.effects.bloom = {true, 0.65f};
    REQUIRE(prism::core::ConfigManager::saveToFile(savedCfg.path, srcCfg).hasValue());

    auto loadedRes = prism::core::ConfigManager::loadFromFile(savedCfg.path);
    REQUIRE(loadedRes.hasValue());
    CHECK(loadedRes.value().window.width == 1600);
    CHECK(loadedRes.value().window.height == 960);
    CHECK(loadedRes.value().ascii.density == 78);
    CHECK(loadedRes.value().ascii.characterSet == "Dense");
    CHECK(loadedRes.value().effects.bloom.enabled == true);
    CHECK(loadedRes.value().effects.bloom.intensity == doctest::Approx(0.65f));
}

TEST_CASE("VideoDecoder handles missing/corrupt media and extracts video/audio stream metadata") {
    prism::video::VideoDecoder dec;
    const auto tempDir = std::filesystem::temp_directory_path();

    // Missing file
    auto missRes = dec.open(tempDir / "prism_nonexistent_video_12345.mp4");
    REQUIRE_FALSE(missRes.hasValue());
    CHECK(missRes.error().code == prism::utils::ErrorCode::FileNotFound);

    // Corrupt non-media bytes
    const ScopedTempFile badMedia{tempDir / "prism_corrupt_media.mp4"};
    {
        std::ofstream out(badMedia.path, std::ios::binary | std::ios::trunc);
        out << "NOT_A_VALID_VIDEO_CONTAINER_BYTES_0123456789";
    }
    auto badRes = dec.open(badMedia.path);
    REQUIRE_FALSE(badRes.hasValue());
    CHECK(badRes.error().code == prism::utils::ErrorCode::VideoOpenFailed);

    // Valid AV MP4 probing
    const ScopedTempFile avClip{tempDir / "prism_unit_probe_av.mp4"};
    REQUIRE(createSyntheticVideoWithAudio(avClip.path, 320, 180, 24, 1.0));
    auto avMeta = dec.open(avClip.path);
    REQUIRE(avMeta.hasValue());
    CHECK(avMeta.value().loaded);
    CHECK(avMeta.value().width == 320);
    CHECK(avMeta.value().height == 180);
    CHECK(avMeta.value().fps == doctest::Approx(24.0).epsilon(0.05));
    CHECK(avMeta.value().hasAudio);
    CHECK(avMeta.value().audioCodecName == "aac");
    CHECK(avMeta.value().audioSampleRate == 44100);
    CHECK(avMeta.value().audioChannels == 2);
    dec.close();

    // Video-only MP4 probing
    const ScopedTempFile silentClip{tempDir / "prism_unit_probe_silent.mp4"};
    REQUIRE(createSyntheticVideo(silentClip.path, AV_CODEC_ID_MPEG4, 320, 180, 30, {0, 1, 2, 3, 4, 5}));
    auto silentMeta = dec.open(silentClip.path);
    REQUIRE(silentMeta.hasValue());
    CHECK_FALSE(silentMeta.value().hasAudio);
    CHECK(silentMeta.value().audioCodecName.empty());
    CHECK(silentMeta.value().audioSampleRate == 0);
    dec.close();
}

TEST_CASE("BoundedFrameQueue handles concurrent threads, close unblocking, and timestamps") {
    prism::video::BoundedFrameQueue queue(4);
    const std::uint64_t gen = queue.generation();
    constexpr int kCount = 120;

    std::atomic<int> consumed{0};
    double lastPts = -1.0;
    bool monotonic = true;

    std::jthread producer([&] {
        for (int i = 0; i < kCount; ++i) {
            auto f = queue.acquireBuffer();
            f.width = 8;
            f.height = 8;
            f.frameIndex = static_cast<std::uint64_t>(i);
            f.ptsSeconds = static_cast<double>(i) / 30.0;
            f.pixels.assign(8 * 8 * 4, static_cast<std::uint8_t>(i & 0xFF));
            if (!queue.push(std::move(f), gen)) {
                break;
            }
        }
        queue.markEndOfStream(gen);
    });

    std::jthread consumer([&] {
        prism::core::VideoFrame out;
        while (queue.popWait(out)) {
            if (out.ptsSeconds <= lastPts) {
                monotonic = false;
            }
            lastPts = out.ptsSeconds;
            consumed.fetch_add(1);
            queue.recycleFrame(std::move(out));
        }
    });

    producer.join();
    consumer.join();
    CHECK(consumed.load() == kCount);
    CHECK(monotonic);

    // Close unblocks a waiting consumer immediately
    queue.reopen();
    std::jthread blockedConsumer([&] {
        prism::core::VideoFrame out;
        CHECK_FALSE(queue.popWait(out));
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    queue.close();
    blockedConsumer.join();
}

TEST_CASE("Export validation guards invalid inputs, formats, and AsciiExporter paths") {
    CHECK(std::string(prism::export_io::exportFormatExtension(prism::export_io::ExportFormat::MP4)) == ".mp4");
    CHECK(std::string(prism::export_io::exportFormatExtension(prism::export_io::ExportFormat::WebM)) == ".webm");
    CHECK(std::string(prism::export_io::exportFormatExtension(prism::export_io::ExportFormat::GIF)) == ".gif");
    CHECK(std::string(prism::export_io::exportFormatExtension(prism::export_io::ExportFormat::PNG)) == ".png");
    CHECK(std::string(prism::export_io::exportFormatExtension(prism::export_io::ExportFormat::PngSequence)) == ".png");

    prism::export_io::ExportManager mgr;
    prism::export_io::ExportJobConfig badJob;

    // Missing source file
    badJob.sourceVideoPath = (std::filesystem::temp_directory_path() / "prism_does_not_exist_999.mp4").string();
    auto r1 = mgr.startExport(badJob);
    REQUIRE_FALSE(r1.hasValue());
    CHECK(r1.error().code == prism::utils::ErrorCode::FileNotFound);

    // Invalid output dimensions
    const ScopedTempFile dummySrc{std::filesystem::temp_directory_path() / "prism_export_val_src.mp4"};
    REQUIRE(createSyntheticVideo(dummySrc.path, AV_CODEC_ID_MPEG4, 160, 120, 24, {0, 1, 2}));
    badJob.sourceVideoPath = dummySrc.path.string();
    badJob.outputWidth = 8;
    badJob.outputHeight = 8;
    auto r2 = mgr.startExport(badJob);
    REQUIRE_FALSE(r2.hasValue());
    CHECK(r2.error().code == prism::utils::ErrorCode::InvalidArgument);

    // Invalid time range (end <= start) for MP4
    badJob.outputWidth = 320;
    badJob.outputHeight = 180;
    badJob.startTimeSeconds = 2.0;
    badJob.endTimeSeconds = 1.0;
    auto r3 = mgr.startExport(badJob);
    REQUIRE_FALSE(r3.hasValue());
    CHECK(r3.error().code == prism::utils::ErrorCode::InvalidArgument);

    // AsciiExporter plain_txt vs ansi_txt output and empty frame guard
    prism::core::AsciiFrame emptyAscii;
    prism::core::ExportConfig expCfg;
    auto emptyRes = prism::export_io::AsciiExporter::writeFrameToFile(
        std::filesystem::temp_directory_path() / "prism_empty_ascii.txt",
        emptyAscii,
        expCfg
    );
    REQUIRE_FALSE(emptyRes.hasValue());
    CHECK(emptyRes.error().code == prism::utils::ErrorCode::ExportError);
}

TEST_SUITE_END();

TEST_SUITE_BEGIN("gpu");

TEST_CASE("GlyphAtlas builds Standard, Extended ASCII, Dense, Geometric, and Minimal sets with valid metrics") {
    prism::rendering::GlyphAtlas atlas;
    REQUIRE(atlas.buildCpuAtlas(32, 48).hasValue());
    CHECK(atlas.isCpuReady());
    CHECK(atlas.atlasWidth() > 0);
    CHECK(atlas.atlasHeight() > 0);
    CHECK(atlas.allGlyphs().size() >= 120);

    for (const auto setName : prism::rendering::GlyphAtlas::availableCharacterSets()) {
        atlas.selectCharacterSet(setName);
        const auto& glyphs = atlas.activeSetGlyphs();
        REQUIRE(glyphs.size() >= 10);

        // First glyph (space) must have near-zero density; last glyph must be 1.0
        CHECK(glyphs.front().visualDensity == doctest::Approx(0.0f));
        CHECK(glyphs.back().visualDensity == doctest::Approx(1.0f));

        for (const auto& g : glyphs) {
            CHECK(g.cellWidth == 32);
            CHECK(g.cellHeight == 48);
            CHECK(g.averageLuminance >= 0.0f);
            CHECK(g.averageLuminance <= 1.0f);
            CHECK(g.inkCoverage >= 0.0f);
            CHECK(g.inkCoverage <= 1.0f);
            CHECK(g.horizontalEdgeStrength >= 0.0f);
            CHECK(g.horizontalEdgeStrength <= 1.0f);
            CHECK(g.verticalEdgeStrength >= 0.0f);
            CHECK(g.verticalEdgeStrength <= 1.0f);
            CHECK(g.diagSlashStrength >= 0.0f);
            CHECK(g.diagSlashStrength <= 1.0f);
            CHECK(g.diagBackslashStrength >= 0.0f);
            CHECK(g.diagBackslashStrength <= 1.0f);
            CHECK(g.uniformity >= 0.0f);
            CHECK(g.uniformity <= 1.0f);
            CHECK(g.spatialSpread >= 0.0f);
            CHECK(g.spatialSpread <= 1.0f);
            CHECK(g.uvMaxX > g.uvMinX);
            CHECK(g.uvMaxY > g.uvMinY);
        }
    }

    // Verify aspect-preserving grid sizing across density, scale, and spacing (never stretched)
    prism::core::AsciiSettingsConfig asciiCfg;
    asciiCfg.density = 60;
    asciiCfg.characterScale = 1.0f;
    for (float sp : {0.8f, 1.0f, 1.3f, 1.6f}) {
        asciiCfg.characterSpacing = sp;
        const auto grid16x9 = prism::rendering::AsciiRenderer::computeGridDimensions(
            1920, 1080, asciiCfg, atlas.cellAspectRatio()
        );
        CHECK(grid16x9.columns > grid16x9.rows);
        const float renderedAspect =
            (static_cast<float>(grid16x9.columns) * atlas.cellAspectRatio()) / static_cast<float>(grid16x9.rows);
        CHECK(renderedAspect == doctest::Approx(16.0f / 9.0f).epsilon(0.05));
    }
}

TEST_CASE("GPU AsciiRenderer reconstructs portrait, landscape, architecture, night, and motion scenes cleanly") {
    if (glfwInit() != GLFW_TRUE) {
        return;
    }
    struct GlfwGuard {
        GLFWwindow* win = nullptr;
        ~GlfwGuard() {
            if (win != nullptr) glfwDestroyWindow(win);
            glfwTerminate();
        }
    } guard;

    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    guard.win = glfwCreateWindow(640, 360, "PRISM_GPU_TEST", nullptr, nullptr);
    REQUIRE(guard.win != nullptr);
    glfwMakeContextCurrent(guard.win);
    REQUIRE(gladLoadGL(glfwGetProcAddress) != 0);

    const auto shaderDir = prism::utils::Paths::resolveAssetPath("shaders");
    prism::rendering::Renderer renderer;
    REQUIRE(renderer.initialize(shaderDir, "Standard").hasValue());

    auto makeSceneFrame = [](int w, int h, auto&& pixelFn) {
        prism::core::VideoFrame f;
        f.width = w;
        f.height = h;
        f.format = prism::core::PixelFormat::RGBA8;
        f.pixels.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const auto rgba = pixelFn(x, y, w, h);
                const std::size_t idx = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                         static_cast<std::size_t>(x)) * 4u;
                f.pixels[idx + 0] = rgba[0];
                f.pixels[idx + 1] = rgba[1];
                f.pixels[idx + 2] = rgba[2];
                f.pixels[idx + 3] = 255;
            }
        }
        return f;
    };

    auto readFboPixels = [&](int w, int h) {
        std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
        glBindTexture(GL_TEXTURE_2D, renderer.viewportTextureId());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        return out;
    };

    prism::core::RendererConfig rCfg;
    rCfg.showAsciiPreview = true;
    rCfg.fitToWindow = true;
    rCfg.clearColor = {0.0f, 0.0f, 0.0f, 1.0f};

    prism::core::AsciiSettingsConfig aCfg;
    aCfg.density = 65;
    aCfg.characterSet = "Dense";
    aCfg.colourMode = "Full RGB";
    aCfg.edgeSensitivity = 1.2f;
    aCfg.temporalStability = 0.75f;

    prism::core::EffectsConfig fxCfg;
    fxCfg.enabled = true;
    fxCfg.detailEnhancement = 0.5f;

    // 1. Portrait-like scene: warm skin tone face with dark background
    const auto portrait = makeSceneFrame(320, 180, [](int x, int y, int w, int h) -> std::array<std::uint8_t, 3> {
        const float dx = (static_cast<float>(x) - w * 0.5f) / (w * 0.18f);
        const float dy = (static_cast<float>(y) - h * 0.5f) / (h * 0.32f);
        if (dx * dx + dy * dy <= 1.0f) {
            return {225, 175, 145};
        }
        return {12, 14, 18};
    });
    renderer.uploadRawOnly(portrait);
    renderer.renderViewport(640, 360, 0.0f, rCfg, aCfg, fxCfg);
    CHECK(glGetError() == GL_NO_ERROR);
    const auto portraitOut = readFboPixels(640, 360);
    double centerR = 0.0, centerB = 0.0;
    for (int y = 160; y < 200; ++y) {
        for (int x = 300; x < 340; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * 640u + static_cast<std::size_t>(x)) * 4u;
            centerR += portraitOut[idx + 0];
            centerB += portraitOut[idx + 2];
        }
    }
    CHECK(centerR > centerB * 1.2);
    CHECK(portraitOut[0] < 10);

    // Temporal stabilization check: tiny 1-LSB shimmer in next sequential frame must remain stable
    const auto portraitShimmer = makeSceneFrame(320, 180, [](int x, int y, int w, int h) -> std::array<std::uint8_t, 3> {
        const float dx = (static_cast<float>(x) - w * 0.5f) / (w * 0.18f);
        const float dy = (static_cast<float>(y) - h * 0.5f) / (h * 0.32f);
        if (dx * dx + dy * dy <= 1.0f) {
            return {226, 174, 146};
        }
        return {13, 14, 19};
    });
    renderer.uploadRawOnly(portraitShimmer);
    renderer.renderViewport(640, 360, 0.016f, rCfg, aCfg, fxCfg);
    const auto portraitStable = readFboPixels(640, 360);
    double diffSum = 0.0;
    for (std::size_t i = 0; i < portraitOut.size(); i += 16) {
        diffSum += std::abs(static_cast<int>(portraitOut[i]) - static_cast<int>(portraitStable[i]));
    }
    const double meanDiff = diffSum / static_cast<double>(portraitOut.size() / 16);
    CHECK(meanDiff < 2.0);

    // 2. Landscape scene: blue sky gradient top + green terrain bottom
    const auto landscape = makeSceneFrame(320, 180, [](int, int y, int, int h) -> std::array<std::uint8_t, 3> {
        if (y < h / 2) {
            return {80, 155, 240};
        }
        return {55, 175, 70};
    });
    aCfg.characterSet = "Standard";
    renderer.resetTemporalHistory();
    renderer.uploadRawOnly(landscape);
    renderer.renderViewport(640, 360, 0.0f, rCfg, aCfg, fxCfg);
    CHECK(glGetError() == GL_NO_ERROR);

    // 3. Architecture scene: crisp vertical & horizontal structural grid lines
    const auto architecture = makeSceneFrame(320, 180, [](int x, int y, int, int) -> std::array<std::uint8_t, 3> {
        if (x % 32 < 3 || y % 24 < 3) {
            return {235, 235, 240};
        }
        return {35, 42, 55};
    });
    aCfg.characterSet = "Extended ASCII";
    renderer.resetTemporalHistory();
    renderer.uploadRawOnly(architecture);
    renderer.renderViewport(640, 360, 0.0f, rCfg, aCfg, fxCfg);
    CHECK(glGetError() == GL_NO_ERROR);

    // 4. Night footage: near-black sky with bright warm streetlights
    const auto night = makeSceneFrame(320, 180, [](int x, int y, int, int) -> std::array<std::uint8_t, 3> {
        const int d1 = (x - 80) * (x - 80) + (y - 60) * (y - 60);
        const int d2 = (x - 240) * (x - 240) + (y - 90) * (y - 90);
        if (d1 < 64 || d2 < 64) {
            return {255, 220, 140};
        }
        return {4, 5, 8};
    });
    aCfg.characterSet = "Geometric";
    aCfg.colourMode = "256-Color";
    renderer.resetTemporalHistory();
    renderer.uploadRawOnly(night);
    renderer.renderViewport(640, 360, 0.0f, rCfg, aCfg, fxCfg);
    CHECK(glGetError() == GL_NO_ERROR);
    const auto nightOut = readFboPixels(640, 360);
    CHECK(nightOut[0] == 0);
    CHECK(nightOut[1] == 0);
    CHECK(nightOut[2] == 0);

    // 5. Grayscale colour mode on fast-moving bar pattern
    const auto motion = makeSceneFrame(320, 180, [](int x, int y, int, int) -> std::array<std::uint8_t, 3> {
        const bool stripe = ((x + y) / 16) % 2 == 0;
        return stripe ? std::array<std::uint8_t, 3>{240, 90, 40} : std::array<std::uint8_t, 3>{20, 30, 60};
    });
    aCfg.colourMode = "Grayscale";
    renderer.resetTemporalHistory();
    renderer.uploadRawOnly(motion);
    renderer.renderViewport(640, 360, 0.0f, rCfg, aCfg, fxCfg);
    const auto grayOut = readFboPixels(640, 360);
    for (std::size_t i = 0; i < grayOut.size(); i += 400) {
        CHECK(grayOut[i + 0] == grayOut[i + 1]);
        CHECK(grayOut[i + 1] == grayOut[i + 2]);
    }

    // 6. All 8 GPU generative post-effects enabled simultaneously
    aCfg.colourMode = "Full RGB";
    fxCfg.bloom = {true, 0.6f};
    fxCfg.glow = {true, 0.5f};
    fxCfg.scanlines = {true, 0.4f};
    fxCfg.chromaticAberration = {true, 0.5f};
    fxCfg.filmGrain = {true, 0.3f};
    fxCfg.glitch = {true, 0.4f};
    fxCfg.waveDistortion = {true, 0.4f};
    fxCfg.colourGradients = {true, 0.5f};
    renderer.renderViewport(640, 360, 1.25f, rCfg, aCfg, fxCfg);
    CHECK(glGetError() == GL_NO_ERROR);
    const auto fxOut = readFboPixels(640, 360);
    CHECK(fxOut != grayOut);

    renderer.shutdown();
}

TEST_CASE("ExportManager exports MP4 with audio, WebM, GIF, PNG, PNG sequence, VFR trim, and cleans up cancellation") {
    if (glfwInit() != GLFW_TRUE) {
        return;
    }
    struct GlfwGuard {
        GLFWwindow* win = nullptr;
        ~GlfwGuard() {
            if (win != nullptr) glfwDestroyWindow(win);
            glfwTerminate();
        }
    } guard;

    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    guard.win = glfwCreateWindow(640, 360, "PRISM_EXPORT_TEST", nullptr, nullptr);
    REQUIRE(guard.win != nullptr);
    glfwMakeContextCurrent(guard.win);
    REQUIRE(gladLoadGL(glfwGetProcAddress) != 0);

    const auto shaderDir = prism::utils::Paths::resolveAssetPath("shaders");
    prism::rendering::Renderer renderer;
    REQUIRE(renderer.initialize(shaderDir, "Standard").hasValue());

    const auto tempDir = std::filesystem::temp_directory_path();
    const ScopedTempDir exportRoot{tempDir / "prism_export_test_out"};
    std::filesystem::create_directories(exportRoot.path);

    const ScopedTempFile srcMp4{tempDir / "prism_export_src_av.mp4"};
    REQUIRE(createSyntheticVideoWithAudio(srcMp4.path, 320, 240, 24, 1.5));

    const ScopedTempFile srcVfrMp4{tempDir / "prism_export_src_vfr.mp4"};
    {
        const std::vector<std::int64_t> vfrPts{0, 2, 6, 12, 18, 25, 31, 38, 45};
        REQUIRE(createSyntheticVideo(srcVfrMp4.path, AV_CODEC_ID_MPEG4, 320, 240, 30, vfrPts));
    }

    auto baseConfig = prism::core::ConfigManager::makeDefault();
    baseConfig.effects.scanlines = {true, 0.35f};

    auto makeJob = [&](const std::filesystem::path& src, prism::export_io::ExportFormat fmt, const std::string& name) {
        prism::export_io::ExportJobConfig job;
        job.sourceVideoPath = src.string();
        job.outputDirectory = exportRoot.path.string();
        job.baseFileName = name;
        job.format = fmt;
        job.outputWidth = 320;
        job.outputHeight = 180;
        job.fps = 20.0;
        job.bitrateKbps = 2500;
        job.qualityPercent = 85;
        job.startTimeSeconds = 0.0;
        job.endTimeSeconds = 0.6;
        job.includeAudio = true;
        job.rendererConfig = baseConfig.renderer;
        job.asciiConfig = baseConfig.ascii;
        job.effectsConfig = baseConfig.effects;
        return job;
    };

    auto runExport = [&](prism::export_io::ExportManager& mgr, const prism::export_io::ExportJobConfig& job) {
        REQUIRE(mgr.startExport(job).hasValue());
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
        while (mgr.isActive()) {
            mgr.stepRenderOnGlThread(renderer);
            REQUIRE(std::chrono::steady_clock::now() < deadline);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return mgr.progress();
    };

    prism::export_io::ExportManager mgr;

    // 1. MP4 with synchronized audio
    {
        auto job = makeJob(srcMp4.path, prism::export_io::ExportFormat::MP4, "out_mp4");
        job.startTimeSeconds = 0.2;
        job.endTimeSeconds = 1.1;
        const auto res = runExport(mgr, job);
        CHECK(res.completed);
        CHECK_FALSE(res.failed);
        CHECK_FALSE(res.cancelled);
        REQUIRE(std::filesystem::exists(res.outputPath));

        prism::video::VideoDecoder dec;
        auto openRes = dec.open(res.outputPath);
        REQUIRE(openRes.hasValue());
        CHECK(openRes.value().width == 320);
        CHECK(openRes.value().height == 180);
        CHECK(openRes.value().hasAudio);
        CHECK(openRes.value().durationSeconds >= 0.65);

        prism::core::VideoFrame decoded;
        REQUIRE(dec.decodeNextFrame(decoded).value());
        CHECK(decoded.width == 320);
        CHECK(decoded.height == 180);
    }

    // 2. WebM with audio
    {
        auto job = makeJob(srcMp4.path, prism::export_io::ExportFormat::WebM, "out_webm");
        job.fps = 15.0;
        job.endTimeSeconds = 0.5;
        const auto res = runExport(mgr, job);
        CHECK(res.completed);
        CHECK_FALSE(res.failed);
        REQUIRE(std::filesystem::exists(res.outputPath));

        prism::video::VideoDecoder dec;
        auto openRes = dec.open(res.outputPath);
        REQUIRE(openRes.hasValue());
        CHECK(openRes.value().width == 320);
        CHECK(openRes.value().height == 180);
        CHECK(openRes.value().hasAudio);
    }

    // 3. Animated GIF
    {
        auto job = makeJob(srcMp4.path, prism::export_io::ExportFormat::GIF, "out_gif");
        job.fps = 10.0;
        job.endTimeSeconds = 0.5;
        const auto res = runExport(mgr, job);
        CHECK(res.completed);
        CHECK_FALSE(res.failed);
        REQUIRE(std::filesystem::exists(res.outputPath));
        CHECK(std::filesystem::file_size(res.outputPath) > 512);

        prism::video::VideoDecoder dec;
        auto openRes = dec.open(res.outputPath);
        REQUIRE(openRes.hasValue());
        CHECK(openRes.value().width == 320);
        CHECK(openRes.value().height == 180);
    }

    // 4. Single PNG frame
    {
        auto job = makeJob(srcMp4.path, prism::export_io::ExportFormat::PNG, "out_single");
        job.startTimeSeconds = 0.35;
        job.endTimeSeconds = 0.45;
        const auto res = runExport(mgr, job);
        CHECK(res.completed);
        CHECK_FALSE(res.failed);
        CHECK(res.framesProcessed == 1);
        REQUIRE(std::filesystem::exists(res.outputPath));

        prism::video::VideoDecoder dec;
        auto openRes = dec.open(res.outputPath);
        REQUIRE(openRes.hasValue());
        CHECK(openRes.value().width == 320);
        CHECK(openRes.value().height == 180);
    }

    // 5. PNG Sequence
    {
        auto job = makeJob(srcMp4.path, prism::export_io::ExportFormat::PngSequence, "out_seq");
        job.fps = 10.0;
        job.startTimeSeconds = 0.0;
        job.endTimeSeconds = 0.35;
        const auto res = runExport(mgr, job);
        CHECK(res.completed);
        CHECK_FALSE(res.failed);
        REQUIRE(std::filesystem::exists(res.outputPath));
        REQUIRE(std::filesystem::is_directory(res.outputPath));

        int pngCount = 0;
        std::filesystem::path firstPng;
        for (const auto& entry : std::filesystem::directory_iterator(res.outputPath)) {
            if (entry.path().extension() == ".png") {
                if (firstPng.empty()) firstPng = entry.path();
                ++pngCount;
            }
        }
        CHECK(pngCount >= 3);
        prism::video::VideoDecoder dec;
        auto openRes = dec.open(firstPng);
        REQUIRE(openRes.hasValue());
        CHECK(openRes.value().width == 320);
        CHECK(openRes.value().height == 180);
    }

    // 6. VFR resampling to CFR MP4
    {
        auto job = makeJob(srcVfrMp4.path, prism::export_io::ExportFormat::MP4, "out_vfr");
        job.fps = 15.0;
        job.startTimeSeconds = 0.1;
        job.endTimeSeconds = 1.0;
        job.includeAudio = false;
        const auto res = runExport(mgr, job);
        CHECK(res.completed);
        CHECK_FALSE(res.failed);
        REQUIRE(std::filesystem::exists(res.outputPath));

        prism::video::VideoDecoder dec;
        auto openRes = dec.open(res.outputPath);
        REQUIRE(openRes.hasValue());
        CHECK(openRes.value().width == 320);
        CHECK(openRes.value().height == 180);
        CHECK(openRes.value().durationSeconds >= 0.65);
    }

    // 7. Cancellation cleans up partial output file
    {
        auto job = makeJob(srcMp4.path, prism::export_io::ExportFormat::MP4, "out_cancelled");
        job.outputWidth = 640;
        job.outputHeight = 360;
        job.fps = 30.0;
        job.startTimeSeconds = 0.0;
        job.endTimeSeconds = 1.5;
        REQUIRE(mgr.startExport(job).hasValue());
        for (int i = 0; i < 4 && mgr.isActive(); ++i) {
            mgr.stepRenderOnGlThread(renderer);
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        mgr.cancelExport();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (mgr.isActive()) {
            mgr.stepRenderOnGlThread(renderer);
            REQUIRE(std::chrono::steady_clock::now() < deadline);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto res = mgr.progress();
        CHECK(res.cancelled);
        CHECK_FALSE(res.completed);
        CHECK_FALSE(std::filesystem::exists(exportRoot.path / "out_cancelled.mp4"));
    }

    if (const char* verifyDir = std::getenv("PRISM_EXPORT_AUDIO_VERIFY_DIR"); verifyDir != nullptr && verifyDir[0] != '\0') {
        std::error_code ec;
        const std::filesystem::path dstDir(verifyDir);
        std::filesystem::create_directories(dstDir, ec);
        for (const auto& entry : std::filesystem::directory_iterator(exportRoot.path, ec)) {
            if (entry.is_regular_file()) {
                std::filesystem::copy_file(
                    entry.path(),
                    dstDir / entry.path().filename(),
                    std::filesystem::copy_options::overwrite_existing,
                    ec
                );
            }
        }
    }

    mgr.shutdown(&renderer);
    renderer.shutdown();
}

TEST_SUITE_END();

TEST_CASE("Release readiness: 1080p/1440p, high density, all effects, quality tiers, long memory bounds, and GPU exhaustion") {
    // 1. Config persistence for preview quality & adaptive resolution
    {
        auto cfg = prism::core::ConfigManager::makeDefault();
        cfg.renderer.previewQuality = "Ultra";
        cfg.renderer.adaptivePreviewResolution = false;
        const std::string json = prism::core::ConfigManager::serializeToString(cfg);
        auto parsed = prism::core::ConfigManager::deserializeFromString(json);
        REQUIRE(parsed.hasValue());
        CHECK(parsed.value().renderer.previewQuality == "Ultra");
        CHECK_FALSE(parsed.value().renderer.adaptivePreviewResolution);

        cfg.renderer.previewQuality = "InvalidTier";
        prism::core::ConfigManager::validateAndClamp(cfg);
        CHECK(cfg.renderer.previewQuality == "Balanced");
    }

    // 2. BoundedFrameQueue memory ceiling under long multi-frame streaming
    {
        constexpr std::size_t kCap = 6;
        constexpr std::size_t kMaxBytes = 20ull * 1024u * 1024u;
        prism::video::BoundedFrameQueue queue(kCap, kMaxBytes);
        const std::uint64_t gen = queue.generation();
        for (int i = 0; i < 60; ++i) {
            prism::core::VideoFrame f = queue.acquireBuffer();
            f.width = 640;
            f.height = 360;
            f.ptsSeconds = static_cast<double>(i) / 30.0;
            f.pixels.assign(640u * 360u * 4u, static_cast<std::uint8_t>(i & 0xFF));
            REQUIRE(queue.push(std::move(f), gen));
            if (queue.size() >= kCap - 1) {
                prism::core::VideoFrame popped;
                REQUIRE(queue.tryPop(popped));
                queue.recycleFrame(std::move(popped));
            }
        }
        CHECK(queue.memoryUsageBytes() <= kMaxBytes);
    }

    // 3. Long-duration (300 frames) decode & seek + 1080p decode
    const auto tempDir = std::filesystem::temp_directory_path();
    const ScopedTempFile src1080p{tempDir / "prism_rel_1080p.mp4"};
    {
        std::vector<std::int64_t> pts1080(6);
        for (std::size_t i = 0; i < pts1080.size(); ++i) pts1080[i] = static_cast<std::int64_t>(i);
        REQUIRE(createSyntheticVideo(src1080p.path, AV_CODEC_ID_MPEG4, 1920, 1080, 30, pts1080));
    }

    const ScopedTempFile srcLong{tempDir / "prism_rel_long300.mp4"};
    {
        std::vector<std::int64_t> ptsLong(300);
        for (std::size_t i = 0; i < ptsLong.size(); ++i) ptsLong[i] = static_cast<std::int64_t>(i);
        REQUIRE(createSyntheticVideo(srcLong.path, AV_CODEC_ID_MPEG4, 320, 180, 30, ptsLong));
    }

    {
        prism::video::VideoDecoder dec;
        REQUIRE(dec.open(srcLong.path).hasValue());
        prism::core::VideoFrame f;
        REQUIRE(dec.seekAndDecodeFrame(8.5, f).value());
        CHECK(f.ptsSeconds >= 8.0);
        CHECK(dec.lastDecodeTimeMs() >= 0.0);
    }

    // 4. OpenGL 4.6 GPU capability detection, high density, 1440p upload, independent export, GPU exhaustion
    if (glfwInit() != GLFW_TRUE) {
        return;
    }
    struct GlfwGuard {
        GLFWwindow* win = nullptr;
        ~GlfwGuard() {
            if (win != nullptr) glfwDestroyWindow(win);
            glfwTerminate();
        }
    } guard;

    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    guard.win = glfwCreateWindow(640, 360, "PRISM_REL_TEST", nullptr, nullptr);
    REQUIRE(guard.win != nullptr);
    glfwMakeContextCurrent(guard.win);
    REQUIRE(gladLoadGL(glfwGetProcAddress) != 0);

    const auto shaderDir = prism::utils::Paths::resolveAssetPath("shaders");
    prism::rendering::Renderer renderer;
    REQUIRE(renderer.initialize(shaderDir, "Dense").hasValue());

    const auto gpu = renderer.gpuInfo();
    CHECK(gpu.glMajor >= 4);
    CHECK(gpu.maxTextureSize >= 4096);
    CHECK(gpu.maxTextureUnits >= 8);

    // Exhaustion check: oversized FBO allocation fails gracefully without crashing
    {
        prism::rendering::Framebuffer oversizedFbo;
        auto res = oversizedFbo.resize(gpu.maxTextureSize + 64, 512);
        CHECK_FALSE(res.hasValue());

        prism::core::VideoFrame tiny;
        tiny.width = 64;
        tiny.height = 64;
        tiny.format = prism::core::PixelFormat::RGBA8;
        tiny.pixels.assign(64u * 64u * 4u, 128);
        prism::core::VideoFrame out;
        auto cfg = prism::core::ConfigManager::makeDefault();
        auto expErr = renderer.renderExportFrame(
            tiny,
            gpu.maxTextureSize + 64,
            512,
            0.0f,
            true,
            cfg.renderer,
            cfg.ascii,
            cfg.effects,
            out
        );
        CHECK_FALSE(expErr.hasValue());
        CHECK(glGetError() == GL_NO_ERROR);
    }

    // 1440p upload + max character density (100%, scale 0.5) + all 8 effects across all 4 preview quality tiers
    prism::core::VideoFrame frame1440p;
    frame1440p.width = 2560;
    frame1440p.height = 1440;
    frame1440p.format = prism::core::PixelFormat::RGBA8;
    frame1440p.pixels.resize(2560u * 1440u * 4u);
    for (std::size_t i = 0; i < frame1440p.pixels.size(); i += 4) {
        frame1440p.pixels[i + 0] = static_cast<std::uint8_t>((i / 4) % 251);
        frame1440p.pixels[i + 1] = 140;
        frame1440p.pixels[i + 2] = 210;
        frame1440p.pixels[i + 3] = 255;
    }
    renderer.uploadRawOnly(frame1440p);

    auto rCfg = prism::core::ConfigManager::makeDefault().renderer;
    auto aCfg = prism::core::ConfigManager::makeDefault().ascii;
    auto fxCfg = prism::core::ConfigManager::makeDefault().effects;
    aCfg.density = 100;
    aCfg.characterSet = "Dense";
    aCfg.characterScale = 0.5f;
    fxCfg.bloom = {true, 0.5f};
    fxCfg.glow = {true, 0.5f};
    fxCfg.scanlines = {true, 0.4f};
    fxCfg.chromaticAberration = {true, 0.4f};
    fxCfg.filmGrain = {true, 0.3f};
    fxCfg.glitch = {true, 0.4f};
    fxCfg.waveDistortion = {true, 0.3f};
    fxCfg.colourGradients = {true, 0.5f};

    rCfg.adaptivePreviewResolution = false;
    rCfg.previewQuality = "Performance";
    renderer.renderViewport(1280, 720, 0.0f, rCfg, aCfg, fxCfg, false);
    CHECK(renderer.renderWidth() < 1280);
    CHECK(glGetError() == GL_NO_ERROR);

    rCfg.previewQuality = "Balanced";
    renderer.renderViewport(1280, 720, 0.0f, rCfg, aCfg, fxCfg, false);
    CHECK(glGetError() == GL_NO_ERROR);

    rCfg.previewQuality = "Quality";
    renderer.renderViewport(1280, 720, 0.0f, rCfg, aCfg, fxCfg, false);
    CHECK(renderer.renderWidth() == 1280);
    CHECK(renderer.renderHeight() == 720);
    CHECK(glGetError() == GL_NO_ERROR);

    rCfg.previewQuality = "Ultra";
    renderer.renderViewport(1280, 720, 0.0f, rCfg, aCfg, fxCfg, false);
    CHECK(renderer.renderWidth() > 1280);
    CHECK(glGetError() == GL_NO_ERROR);

    // Export at 1080p must remain full 1920x1080 even when Preview Quality == Performance
    const ScopedTempDir relExportDir{tempDir / "prism_rel_export"};
    std::filesystem::create_directories(relExportDir.path);
    {
        rCfg.previewQuality = "Performance";
        prism::export_io::ExportJobConfig job;
        job.sourceVideoPath = src1080p.path.string();
        job.outputDirectory = relExportDir.path.string();
        job.baseFileName = "independent_1080p";
        job.format = prism::export_io::ExportFormat::PNG;
        job.outputWidth = 1920;
        job.outputHeight = 1080;
        job.startTimeSeconds = 0.0;
        job.endTimeSeconds = 0.1;
        job.rendererConfig = rCfg;
        job.asciiConfig = aCfg;
        job.effectsConfig = fxCfg;

        prism::export_io::ExportManager mgr;
        REQUIRE(mgr.startExport(job).hasValue());
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (mgr.isActive()) {
            mgr.stepRenderOnGlThread(renderer);
            REQUIRE(std::chrono::steady_clock::now() < deadline);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto prog = mgr.progress();
        CHECK(prog.completed);
        REQUIRE(std::filesystem::exists(prog.outputPath));

        prism::video::VideoDecoder dec;
        auto openRes = dec.open(prog.outputPath);
        REQUIRE(openRes.hasValue());
        CHECK(openRes.value().width == 1920);
        CHECK(openRes.value().height == 1080);
        mgr.shutdown(&renderer);
    }

    renderer.shutdown();
}

namespace {

std::array<std::uint8_t, 3> hsvToRgbBytes(float hDeg, float s, float v) {
    const float c = v * s;
    const float h = std::fmod(std::max(0.0f, hDeg), 360.0f) / 60.0f;
    const float x = c * (1.0f - std::abs(std::fmod(h, 2.0f) - 1.0f));
    float r = 0, g = 0, b = 0;
    if (h < 1.0f) { r = c; g = x; }
    else if (h < 2.0f) { r = x; g = c; }
    else if (h < 3.0f) { g = c; b = x; }
    else if (h < 4.0f) { g = x; b = c; }
    else if (h < 5.0f) { r = x; b = c; }
    else { r = c; b = x; }
    const float m = v - c;
    auto toB = [](float f) -> std::uint8_t {
        return static_cast<std::uint8_t>(std::clamp(std::lround(f * 255.0f), 0l, 255l));
    };
    return {toB(r + m), toB(g + m), toB(b + m)};
}

// Deterministic 1920x1080 pixel synthesizer covering:
// - seg 0 (t=0..8s, key sample 3s): Human Portrait & Faces under split key/fill lighting + shirt fabric
// - seg 1 (t=8..16s, key sample 12s): Landscape mountains + Architectural facade + thin mullions + fine brick
// - seg 2 (t=16..25s, key sample 22s): Night scene + bright lights + smooth colour gradients + fast motion + fine texture
void fillRichRegressionFrame(int frameIdx, int w, int h, double tSec, std::vector<std::uint8_t>& rgbaOut) {
    rgbaOut.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
    const int scene = (tSec < 8.0) ? 0 : ((tSec < 16.0) ? 1 : 2);
    const float motionPhase = static_cast<float>(frameIdx) * 0.14f;

    for (int y = 0; y < h; ++y) {
        const float ny = static_cast<float>(y) / static_cast<float>(h);
        for (int x = 0; x < w; ++x) {
            const float nx = static_cast<float>(x) / static_cast<float>(w);
            float r = 0.0f, g = 0.0f, b = 0.0f;

            if (scene == 0) {
                // Backdrop drapery gradient + subtle horizontal lighting gradient
                r = 0.08f + 0.14f * (1.0f - ny) + 0.04f * std::sin(nx * 18.0f);
                g = 0.10f + 0.16f * (1.0f - ny) + 0.03f * std::sin(nx * 18.0f);
                b = 0.15f + 0.22f * (1.0f - ny);

                // Shoulders & jacket (dark folds in shadows)
                const float shDx = (nx - 0.50f) / 0.30f;
                const float shDy = (ny - 0.96f) / 0.30f;
                if (shDx * shDx + shDy * shDy < 1.0f) {
                    const float weave = ((x / 4 + y / 4) % 2 == 0) ? 0.03f : 0.0f;
                    const float fold = 0.09f + 0.08f * std::max(0.0f, 1.0f - std::abs(nx - 0.50f) * 3.0f) + weave;
                    r = fold * 0.75f;
                    g = fold * 0.82f;
                    b = fold * 1.10f;
                }

                // Hair volume behind head
                const float hairDx = (nx - 0.50f) / 0.195f;
                const float hairDy = (ny - 0.42f) / 0.34f;
                if (hairDx * hairDx + hairDy * hairDy < 1.0f) {
                    const float strand = 0.5f + 0.5f * std::sin(nx * 190.0f + ny * 35.0f);
                    const float shade = 0.07f + 0.06f * strand * (0.4f + 0.6f * (1.0f - nx));
                    r = shade * 1.15f;
                    g = shade * 0.85f;
                    b = shade * 0.60f;
                }

                // Face ellipse with animated subtle head turn and split directional key light
                const float headShift = 0.015f * std::sin(motionPhase * 0.3f);
                const float cx = 0.50f + headShift;
                const float fDx = (nx - cx) / 0.155f;
                const float fDy = (ny - 0.47f) / 0.295f;
                const float fDist2 = fDx * fDx + fDy * fDy;
                if (fDist2 < 1.0f) {
                    const float nz = std::sqrt(std::max(0.0f, 1.0f - fDist2));
                    // Key light from top-left + subtle cool rim right
                    const float key = std::clamp(0.42f + 0.58f * (-0.52f * fDx - 0.40f * fDy + 0.72f * nz), 0.14f, 1.05f);
                    r = 0.90f * key;
                    g = 0.68f * key;
                    b = 0.56f * key + 0.08f * std::max(0.0f, fDx);

                    // Eyebrows
                    const auto eyeFeature = [&](float ex) {
                        const float browDy = (ny - (0.375f - 0.014f * std::cos((nx - ex) * 35.0f))) / 0.011f;
                        const float browDx = (nx - ex) / 0.036f;
                        if (browDx * browDx + browDy * browDy < 1.0f) {
                            r *= 0.28f; g *= 0.24f; b *= 0.22f;
                        }
                        // Eye sclera + iris + pupil + specular catchlight
                        const float eDx = (nx - ex) / 0.028f;
                        const float eDy = (ny - 0.415f) / 0.019f;
                        if (eDx * eDx + eDy * eDy < 1.0f) {
                            r = 0.94f; g = 0.93f; b = 0.92f;
                            const float iDist = std::hypot((nx - ex) / 0.012f, (ny - 0.415f) / 0.018f);
                            if (iDist < 1.0f) {
                                r = 0.22f; g = 0.42f; b = 0.58f;
                                if (iDist < 0.48f) { r = 0.05f; g = 0.05f; b = 0.06f; }
                            }
                            if (std::hypot((nx - (ex - 0.004f)) / 0.0035f, (ny - 0.411f) / 0.005f) < 1.0f) {
                                r = 1.0f; g = 1.0f; b = 1.0f;
                            }
                        }
                    };
                    eyeFeature(cx - 0.056f);
                    eyeFeature(cx + 0.056f);

                    // Nose bridge & nostrils
                    const float nDx = std::abs(nx - cx);
                    if (ny > 0.43f && ny < 0.54f && nDx < 0.016f) {
                        const float bridge = (1.0f - nDx / 0.016f) * 0.12f;
                        r = std::min(1.0f, r + bridge);
                        g = std::min(1.0f, g + bridge * 0.85f);
                        b = std::min(1.0f, b + bridge * 0.70f);
                    }
                    if (ny > 0.535f && ny < 0.555f && std::abs(nx - (cx - 0.014f)) < 0.007f) { r *= 0.45f; g *= 0.42f; b *= 0.40f; }
                    if (ny > 0.535f && ny < 0.555f && std::abs(nx - (cx + 0.014f)) < 0.007f) { r *= 0.45f; g *= 0.42f; b *= 0.40f; }

                    // Mouth / lips
                    const float mDx = (nx - cx) / 0.044f;
                    const float mDy = (ny - 0.605f) / 0.018f;
                    if (mDx * mDx + mDy * mDy < 1.0f) {
                        r = 0.74f * key;
                        g = 0.34f * key;
                        b = 0.34f * key;
                        if (std::abs(ny - 0.605f) < 0.0035f) { r *= 0.40f; g *= 0.35f; b *= 0.35f; }
                    }
                }
            } else if (scene == 1) {
                // Upper 48%: sunlit sky-to-horizon gradient + mountain ridges
                if (ny < 0.48f) {
                    const float skyT = ny / 0.48f;
                    r = 0.16f + 0.68f * skyT;
                    g = 0.38f + 0.44f * skyT;
                    b = 0.85f - 0.22f * skyT;

                    // Bright sun disc in highlights
                    const float sunD = std::hypot((nx - 0.78f) * 1.77f, ny - 0.18f);
                    if (sunD < 0.16f) {
                        const float halo = std::exp(-sunD * 22.0f);
                        r = std::min(1.0f, r + 0.9f * halo);
                        g = std::min(1.0f, g + 0.82f * halo);
                        b = std::min(1.0f, b + 0.55f * halo);
                    }

                    // Mountain ridge silhouette
                    const float ridgeY = 0.36f + 0.08f * std::sin(nx * 11.0f + 0.5f) + 0.03f * std::cos(nx * 29.0f);
                    if (ny > ridgeY) {
                        const float depth = (ny - ridgeY) / 0.12f;
                        r = 0.18f + 0.12f * depth;
                        g = 0.24f + 0.14f * depth;
                        b = 0.34f + 0.12f * depth;
                    }
                } else if (nx < 0.52f) {
                    // Architectural Classical Facade: crisp columns, dark archways, diagonal pediment, 2px mullions
                    r = 0.74f; g = 0.71f; b = 0.66f;
                    // Diagonal pediment roof triangle
                    const float roofY = 0.48f + std::abs(nx - 0.26f) * 0.42f;
                    if (ny < roofY) {
                        r = 0.24f; g = 0.27f; b = 0.33f;
                    } else if (ny < roofY + 0.025f || std::abs(ny - 0.58f) < 0.010f) {
                        r = 0.90f; g = 0.88f; b = 0.84f;
                    } else {
                        // Columns & dark inter-column recesses + fine window mullions
                        const float colPhase = std::fmod(nx * 12.0f, 1.0f);
                        if (colPhase < 0.30f) {
                            // Fluted sunlit pillar
                            const float flute = 0.84f + 0.14f * std::sin(colPhase * 20.0f);
                            r = 0.86f * flute; g = 0.83f * flute; b = 0.78f * flute;
                        } else if (ny > 0.64f && ny < 0.92f) {
                            // Deep archway + fine 2px cross mullions inside window
                            r = 0.08f; g = 0.10f; b = 0.14f;
                            if ((x % 24) < 2 || (y % 22) < 2) {
                                r = 0.52f; g = 0.55f; b = 0.60f;
                            }
                        } else {
                            // Crisp brickwork fine texture on wall
                            const bool mortar = ((y % 12) < 2) || (((x + (y / 12) * 16) % 32) < 2);
                            r = mortar ? 0.55f : 0.68f;
                            g = mortar ? 0.52f : 0.44f;
                            b = mortar ? 0.48f : 0.36f;
                        }
                    }
                } else {
                    // Right half lower: green landscape meadow + shimmering water reflection ripples
                    if (ny < 0.74f) {
                        const float leaf = 0.5f + 0.5f * std::sin(x * 0.35f) * std::cos(y * 0.42f);
                        r = 0.14f + 0.18f * leaf;
                        g = 0.36f + 0.32f * leaf;
                        b = 0.10f + 0.12f * leaf;
                    } else {
                        const float wave = 0.5f + 0.5f * std::sin(nx * 55.0f + ny * 90.0f + motionPhase);
                        r = 0.08f + 0.30f * wave;
                        g = 0.22f + 0.34f * wave;
                        b = 0.42f + 0.36f * wave;
                    }
                }
            } else {
                // Scene 2: Night scene top, smooth gradients bottom-left, fast moving rotor + fine weave bottom-right
                if (ny < 0.50f) {
                    r = 0.02f + 0.03f * ny;
                    g = 0.03f + 0.04f * ny;
                    b = 0.05f + 0.08f * ny;
                    // Subtle stars
                    if (((x * 37 + y * 91) % 997) == 0) {
                        r = 0.92f; g = 0.95f; b = 1.0f;
                    }
                    // Bright warm streetlight orbs
                    for (int li = 0; li < 3; ++li) {
                        const float lx = 0.22f + 0.28f * static_cast<float>(li);
                        const float ly = 0.30f;
                        const float dist = std::hypot((nx - lx) * 1.77f, ny - ly);
                        if (dist < 0.20f) {
                            const float glow = std::exp(-dist * 18.0f);
                            r = std::min(1.0f, r + 1.00f * glow);
                            g = std::min(1.0f, g + 0.78f * glow);
                            b = std::min(1.0f, b + 0.36f * glow);
                        }
                    }
                    // Skyline silhouette + lit tiny windows
                    const float bH = 0.36f + 0.06f * std::sin(std::floor(nx * 16.0f) * 2.3f);
                    if (ny > bH) {
                        r = 0.03f; g = 0.035f; b = 0.05f;
                        if (((x / 10) % 2 == 0) && ((y / 14) % 2 == 0) && (((x / 10) * 13 + (y / 14) * 7) % 5 == 0)) {
                            r = 0.95f; g = 0.85f; b = 0.45f;
                        }
                    }
                } else if (nx < 0.50f) {
                    // Bottom-left: smooth continuous HSV colour & luminance ramp (0% -> 100%)
                    const float localT = nx / 0.50f;
                    const float localY = (ny - 0.50f) / 0.50f;
                    if (localY < 0.5f) {
                        const auto rgbB = hsvToRgbBytes(localT * 360.0f, 0.92f, 0.95f * (0.20f + 0.80f * (localY * 2.0f)));
                        r = rgbB[0] / 255.0f; g = rgbB[1] / 255.0f; b = rgbB[2] / 255.0f;
                    } else {
                        // Pure smooth grayscale tonal ramp from 0.0 to 1.0
                        r = g = b = localT;
                    }
                } else {
                    // Bottom-right: fine 4px crosshatch + fast-moving geometric rotor
                    const bool fineGrid = ((x % 8) < 2) || ((y % 8) < 2);
                    r = fineGrid ? 0.32f : 0.11f;
                    g = fineGrid ? 0.36f : 0.14f;
                    b = fineGrid ? 0.44f : 0.18f;

                    const float rx = (nx - (0.75f + 0.12f * std::sin(motionPhase))) * 1.77f;
                    const float ry = ny - 0.75f;
                    const float rad = std::hypot(rx, ry);
                    const float ang = std::atan2(ry, rx) + motionPhase * 2.5f;
                    if (rad < 0.21f && (rad > 0.16f || std::abs(std::sin(ang * 3.0f)) < 0.25f)) {
                        r = 0.96f; g = 0.48f; b = 0.18f;
                    }
                }
            }

            const std::size_t idx = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                                     static_cast<std::size_t>(x)) * 4u;
            rgbaOut[idx + 0] = static_cast<std::uint8_t>(std::clamp(std::lround(r * 255.0f), 0l, 255l));
            rgbaOut[idx + 1] = static_cast<std::uint8_t>(std::clamp(std::lround(g * 255.0f), 0l, 255l));
            rgbaOut[idx + 2] = static_cast<std::uint8_t>(std::clamp(std::lround(b * 255.0f), 0l, 255l));
            rgbaOut[idx + 3] = 255;
        }
    }
}

bool createRich1080pRegressionVideo(const std::filesystem::path& outPath, int width, int height, int fps, double durationSec) {
    AVFormatContext* rawFmt = nullptr;
    const std::string outStr = outPath.string();
    if (avformat_alloc_output_context2(&rawFmt, nullptr, nullptr, outStr.c_str()) < 0 || rawFmt == nullptr) {
        return false;
    }
    struct FmtGuard {
        AVFormatContext* ctx = nullptr;
        ~FmtGuard() {
            if (ctx != nullptr) {
                if ((ctx->oformat->flags & AVFMT_NOFILE) == 0 && ctx->pb != nullptr) {
                    avio_closep(&ctx->pb);
                }
                avformat_free_context(ctx);
            }
        }
    } fmtGuard{rawFmt};

    const AVCodec* enc = avcodec_find_encoder_by_name("libx264");
    if (enc == nullptr) enc = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
    if (enc == nullptr) return false;

    AVStream* st = avformat_new_stream(rawFmt, nullptr);
    prism::video::AVCodecContextPtr ctx(avcodec_alloc_context3(enc));
    if (!st || !ctx) return false;

    ctx->width = width;
    ctx->height = height;
    ctx->time_base = AVRational{1, fps};
    ctx->framerate = AVRational{fps, 1};
    ctx->pix_fmt = AV_PIX_FMT_YUV420P;
    ctx->gop_size = fps * 2;
    ctx->max_b_frames = 0;
    ctx->thread_count = 0;
    if ((rawFmt->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
        ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    AVDictionary* opts = nullptr;
    if (std::string(enc->name) == "libx264") {
        av_dict_set(&opts, "preset", "ultrafast", 0);
        av_dict_set(&opts, "crf", "16", 0);
    }
    const int openRet = avcodec_open2(ctx.get(), enc, &opts);
    av_dict_free(&opts);
    if (openRet < 0) return false;
    if (avcodec_parameters_from_context(st->codecpar, ctx.get()) < 0) return false;
    st->time_base = ctx->time_base;
    st->avg_frame_rate = ctx->framerate;

    if ((rawFmt->oformat->flags & AVFMT_NOFILE) == 0) {
        if (avio_open(&rawFmt->pb, outStr.c_str(), AVIO_FLAG_WRITE) < 0) return false;
    }
    if (avformat_write_header(rawFmt, nullptr) < 0) return false;

    prism::video::AVFramePtr yuv(av_frame_alloc());
    prism::video::AVPacketPtr pkt(av_packet_alloc());
    if (!yuv || !pkt) return false;
    yuv->format = ctx->pix_fmt;
    yuv->width = width;
    yuv->height = height;
    if (av_frame_get_buffer(yuv.get(), 0) < 0) return false;

    SwsContext* sws = sws_getContext(width, height, AV_PIX_FMT_RGBA, width, height, AV_PIX_FMT_YUV420P, SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws) return false;
    struct SwsGuard { SwsContext* s = nullptr; ~SwsGuard() { if (s) sws_freeContext(s); } } swsGuard{sws};

    auto drain = [&]() -> bool {
        while (true) {
            const int r = avcodec_receive_packet(ctx.get(), pkt.get());
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return true;
            if (r < 0) return false;
            av_packet_rescale_ts(pkt.get(), ctx->time_base, st->time_base);
            pkt->stream_index = st->index;
            if (av_interleaved_write_frame(rawFmt, pkt.get()) < 0) return false;
            av_packet_unref(pkt.get());
        }
    };

    const int totalFrames = static_cast<int>(std::ceil(durationSec * fps));
    std::vector<std::uint8_t> rgba;
    const uint8_t* srcSlice[4] = {nullptr, nullptr, nullptr, nullptr};
    int srcStride[4] = {width * 4, 0, 0, 0};

    for (int f = 0; f < totalFrames; ++f) {
        fillRichRegressionFrame(f, width, height, static_cast<double>(f) / fps, rgba);
        srcSlice[0] = rgba.data();
        if (av_frame_make_writable(yuv.get()) < 0) return false;
        sws_scale(sws, srcSlice, srcStride, 0, height, yuv->data, yuv->linesize);
        yuv->pts = f;
        if (avcodec_send_frame(ctx.get(), yuv.get()) < 0 || !drain()) return false;
    }
    avcodec_send_frame(ctx.get(), nullptr);
    if (!drain()) return false;
    return av_write_trailer(rawFmt) >= 0;
}

void writeTopDownPpm(const std::filesystem::path& path, int w, int h, const std::uint8_t* bottomUpRgba) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "P6\n" << w << " " << h << "\n255\n";
    for (int y = h - 1; y >= 0; --y) {
        const std::uint8_t* row = bottomUpRgba + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4u;
        for (int x = 0; x < w; ++x) {
            out.write(reinterpret_cast<const char*>(row + x * 4), 3);
        }
    }
}

}  // namespace

TEST_CASE("PRISM visual quality & glyph distribution regression benchmark (opt-in via PRISM_VISUAL_BENCH)") {
    const char* benchEnv = std::getenv("PRISM_VISUAL_BENCH");
    if (benchEnv == nullptr || std::string(benchEnv).empty()) {
        return;
    }
    const std::string modeTag(benchEnv);  // e.g. "legacy" or "v11"

    if (glfwInit() != GLFW_TRUE) return;
    struct GlfwGuard {
        GLFWwindow* win = nullptr;
        ~GlfwGuard() { if (win) glfwDestroyWindow(win); glfwTerminate(); }
    } guard;
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    guard.win = glfwCreateWindow(1280, 720, "PRISM_VISUAL_BENCH", nullptr, nullptr);
    REQUIRE(guard.win != nullptr);
    glfwMakeContextCurrent(guard.win);
    REQUIRE(gladLoadGL(glfwGetProcAddress) != 0);

    const auto shaderDir = prism::utils::Paths::resolveAssetPath("shaders");
    prism::rendering::Renderer renderer;
    REQUIRE(renderer.initialize(shaderDir, "Standard").hasValue());

    const auto vidPath = std::filesystem::temp_directory_path() / "prism_v11_regression_1080p30.mp4";
    if (!std::filesystem::exists(vidPath)) {
        REQUIRE(createRich1080pRegressionVideo(vidPath, 1920, 1080, 30, 24.0));
    }

    prism::video::VideoDecoder dec;
    REQUIRE(dec.open(vidPath).hasValue());

    auto rCfg = prism::core::ConfigManager::makeDefault().renderer;
    rCfg.previewQuality = "Quality";
    rCfg.adaptivePreviewResolution = false;
    rCfg.clearColor = {0.055f, 0.063f, 0.078f, 1.0f};
    rCfg.useLegacyRenderer = (modeTag == "legacy");

    auto aCfg = prism::core::ConfigManager::makeDefault().ascii;
    aCfg.density = 65;
    aCfg.characterSet = "Standard";
    aCfg.edgeSensitivity = 1.0f;

    auto fxCfg = prism::core::ConfigManager::makeDefault().effects;
    fxCfg.enabled = true;

    const auto outDir = std::filesystem::path(
        "C:/Users/ASUS/.gemini/antigravity/brain/71033e61-9d47-4e4f-a23b-c17f5af1d6ca/scratch/bench_" + modeTag
    );
    std::filesystem::create_directories(outDir);

    // Log top 20 densest glyphs in active set so we can audit atlas density spacing directly
    {
        const auto& ag = renderer.asciiRenderer().glyphAtlas().activeSetGlyphs();
        std::ostringstream gOss;
        gOss << "Top20 densest glyphs in '" << aCfg.characterSet << "' (" << ag.size() << " total): ";
        const std::size_t startIdx = ag.size() > 20 ? ag.size() - 20 : 0;
        for (std::size_t i = startIdx; i < ag.size(); ++i) {
            const auto& gm = ag[i];
            gOss << (gm.codepoint >= 32 && gm.codepoint <= 126 ? std::string(1, static_cast<char>(gm.codepoint)) : std::to_string(gm.codepoint))
                 << "(vd=" << std::fixed << std::setprecision(3) << gm.visualDensity
                 << ",lum=" << gm.averageLuminance
                 << ",ink=" << gm.inkCoverage << ") ";
        }
        PRISM_LOG_INFO("bench", "{}", gOss.str());
    }

    const std::array<double, 3> sampleTimes{3.0, 12.0, 22.0};
    const std::array<const char*, 3> sampleNames{"t03_portrait", "t12_landscape_arch", "t22_night_grad_motion"};

    for (std::size_t s = 0; s < sampleTimes.size(); ++s) {
        prism::core::VideoFrame frame;
        REQUIRE(dec.seekAndDecodeFrame(sampleTimes[s], frame).value());

        renderer.resetTemporalHistory();
        const auto t0 = std::chrono::steady_clock::now();
        for (int rep = 0; rep < 3; ++rep) {
            renderer.uploadRawOnly(frame);
            renderer.renderViewport(1280, 720, static_cast<float>(sampleTimes[s]), rCfg, aCfg, fxCfg, true);
        }
        glFinish();
        const double avgMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 3.0;

        prism::core::AsciiDiagnosticsSnapshot diag;
        REQUIRE(renderer.computeDiagnosticsSnapshot(diag));

        std::vector<std::uint8_t> fboBytes(1280u * 720u * 4u);
        glBindTexture(GL_TEXTURE_2D, renderer.viewportTextureId());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, fboBytes.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        writeTopDownPpm(outDir / (std::string(sampleNames[s]) + ".ppm"), 1280, 720, fboBytes.data());

        // Print structured audit metrics
        std::ostringstream oss;
        oss << "[BENCH:" << modeTag << "] " << sampleNames[s]
            << " grid=" << diag.columns << "x" << diag.rows
            << " uniqueGlyphs=" << diag.uniqueGlyphsUsed << "/" << diag.availableGlyphs
            << " avgCov=" << std::fixed << std::setprecision(1) << (diag.averageGlyphCoverage * 100.0f) << "%"
            << " topShare=" << diag.topGlyphPercentage << "%"
            << " meanSrcL=" << std::setprecision(3) << diag.meanSourceLuma
            << " meanRenL=" << diag.meanRenderedLuma
            << " lumaMAE=" << diag.lumaMeanAbsError
            << " lumaCorr=" << diag.lumaCorrelation
            << " gpuMs=" << std::setprecision(2) << avgMs
            << " zonesSrc=[" << diag.sourceLumaZones[0] << "," << diag.sourceLumaZones[1] << "," << diag.sourceLumaZones[2]
            << "," << diag.sourceLumaZones[3] << "," << diag.sourceLumaZones[4] << "]"
            << " zonesRen=[" << diag.renderedLumaZones[0] << "," << diag.renderedLumaZones[1] << "," << diag.renderedLumaZones[2]
            << "," << diag.renderedLumaZones[3] << "," << diag.renderedLumaZones[4] << "]"
            << " top5=";
        for (std::size_t k = 0; k < std::min<std::size_t>(5, diag.topGlyphs.size()); ++k) {
            oss << diag.topGlyphs[k].label << ":" << std::setprecision(1) << diag.topGlyphs[k].percentage << "% ";
        }
        PRISM_LOG_INFO("bench", "{}", oss.str());

        // On t22 (v11), also dump diagnostic visualization maps + check fast motion zero-ghosting
        if (modeTag == "v11" && s == 2) {
            const std::array<int, 4> diagModes{3, 4, 5, 6};
            const std::array<const char*, 4> diagNames{"diag_luminance", "diag_edges", "diag_coverage", "diag_luma_compare"};
            for (std::size_t dm = 0; dm < diagModes.size(); ++dm) {
                auto diagRCfg = rCfg;
                diagRCfg.diagnosticViewMode = diagModes[dm];
                renderer.renderViewport(1280, 720, static_cast<float>(sampleTimes[s]), diagRCfg, aCfg, fxCfg, false);
                glBindTexture(GL_TEXTURE_2D, renderer.viewportTextureId());
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, fboBytes.data());
                glBindTexture(GL_TEXTURE_2D, 0);
                writeTopDownPpm(outDir / (std::string(diagNames[dm]) + ".ppm"), 1280, 720, fboBytes.data());
            }
        }
    }

    renderer.shutdown();
}

TEST_CASE("PRISM v1.1 eliminates '@' highlight monopoly, supports diagnostic modes, and avoids motion ghosting") {
    if (glfwInit() != GLFW_TRUE) {
        return;
    }
    struct GlfwGuard {
        GLFWwindow* win = nullptr;
        ~GlfwGuard() { if (win) glfwDestroyWindow(win); glfwTerminate(); }
    } guard;
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    guard.win = glfwCreateWindow(640, 360, "PRISM_V11_VERIFY", nullptr, nullptr);
    REQUIRE(guard.win != nullptr);
    glfwMakeContextCurrent(guard.win);
    REQUIRE(gladLoadGL(glfwGetProcAddress) != 0);

    const auto shaderDir = prism::utils::Paths::resolveAssetPath("shaders");
    prism::rendering::Renderer renderer;
    REQUIRE(renderer.initialize(shaderDir, "Standard").hasValue());

    // 1. Bright ramp [0.55 .. 1.00]: compare Legacy v1.0 '@' share vs PRISM v1.1 '@' share
    prism::core::VideoFrame brightRamp;
    brightRamp.width = 320;
    brightRamp.height = 180;
    brightRamp.format = prism::core::PixelFormat::RGBA8;
    brightRamp.pixels.resize(320u * 180u * 4u);
    for (int y = 0; y < 180; ++y) {
        for (int x = 0; x < 320; ++x) {
            const float t = static_cast<float>(x) / 319.0f;
            const std::uint8_t v = static_cast<std::uint8_t>(std::lround((0.55f + 0.45f * t) * 255.0f));
            const std::size_t idx = (static_cast<std::size_t>(y) * 320u + static_cast<std::size_t>(x)) * 4u;
            brightRamp.pixels[idx + 0] = v;
            brightRamp.pixels[idx + 1] = v;
            brightRamp.pixels[idx + 2] = v;
            brightRamp.pixels[idx + 3] = 255;
        }
    }

    auto rCfg = prism::core::ConfigManager::makeDefault().renderer;
    rCfg.previewQuality = "Quality";
    rCfg.adaptivePreviewResolution = false;
    auto aCfg = prism::core::ConfigManager::makeDefault().ascii;
    aCfg.characterSet = "Standard";
    aCfg.density = 60;
    auto fxCfg = prism::core::ConfigManager::makeDefault().effects;

    auto findAtShare = [](const prism::core::AsciiDiagnosticsSnapshot& d) -> float {
        for (const auto& g : d.topGlyphs) {
            if (g.codepoint == '@') return g.percentage;
        }
        return 0.0f;
    };

    rCfg.useLegacyRenderer = true;
    renderer.resetTemporalHistory();
    renderer.uploadRawOnly(brightRamp);
    renderer.renderViewport(640, 360, 0.0f, rCfg, aCfg, fxCfg);
    prism::core::AsciiDiagnosticsSnapshot legDiag;
    REQUIRE(renderer.computeDiagnosticsSnapshot(legDiag));

    rCfg.useLegacyRenderer = false;
    renderer.resetTemporalHistory();
    renderer.uploadRawOnly(brightRamp);
    renderer.renderViewport(640, 360, 0.0f, rCfg, aCfg, fxCfg);
    prism::core::AsciiDiagnosticsSnapshot v11Diag;
    REQUIRE(renderer.computeDiagnosticsSnapshot(v11Diag));

    const float legAt = findAtShare(legDiag);
    const float v11At = findAtShare(v11Diag);
    PRISM_LOG_INFO("bench", "Bright ramp [0.55..1.00] '@' share: Legacy={:.1f}% vs v1.1={:.1f}%", legAt, v11At);
    CHECK(v11At < legAt);
    CHECK(v11At < 22.0f);
    CHECK(v11Diag.lumaCorrelation > 0.90f);

    // 2. Fast motion check: sudden bright bar jump must update immediately (zero temporal ghosting)
    prism::core::VideoFrame barLeft = brightRamp;
    std::fill(barLeft.pixels.begin(), barLeft.pixels.end(), 12);
    for (int y = 0; y < 180; ++y) {
        for (int x = 20; x < 70; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * 320u + static_cast<std::size_t>(x)) * 4u;
            barLeft.pixels[idx + 0] = barLeft.pixels[idx + 1] = barLeft.pixels[idx + 2] = 240;
            barLeft.pixels[idx + 3] = 255;
        }
    }
    prism::core::VideoFrame barRight = brightRamp;
    std::fill(barRight.pixels.begin(), barRight.pixels.end(), 12);
    for (int y = 0; y < 180; ++y) {
        for (int x = 220; x < 270; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * 320u + static_cast<std::size_t>(x)) * 4u;
            barRight.pixels[idx + 0] = barRight.pixels[idx + 1] = barRight.pixels[idx + 2] = 240;
            barRight.pixels[idx + 3] = 255;
        }
    }

    aCfg.temporalStability = 0.85f;
    renderer.resetTemporalHistory();
    renderer.uploadRawOnly(barLeft);
    renderer.renderViewport(640, 360, 0.0f, rCfg, aCfg, fxCfg, true);
    renderer.uploadRawOnly(barRight);
    renderer.renderViewport(640, 360, 0.033f, rCfg, aCfg, fxCfg, true);
    CHECK(glGetError() == GL_NO_ERROR);

    std::vector<std::uint8_t> motionPixels(640u * 360u * 4u);
    glBindTexture(GL_TEXTURE_2D, renderer.viewportTextureId());
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, motionPixels.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    // Old left bar location (x=50..130) must now be dark background (no ghosting), right bar (x=450..530) must have bright glyph ink
    std::uint8_t oldLeftPeak = 0;
    std::uint8_t newRightPeak = 0;
    double oldLeftMean = 0.0;
    double newRightMean = 0.0;
    int countLeft = 0;
    int countRight = 0;
    for (int y = 120; y < 240; ++y) {
        for (int x = 50; x < 130; ++x) {
            const std::uint8_t r = motionPixels[(static_cast<std::size_t>(y) * 640u + static_cast<std::size_t>(x)) * 4u];
            oldLeftPeak = std::max(oldLeftPeak, r);
            oldLeftMean += r;
            ++countLeft;
        }
        for (int x = 450; x < 530; ++x) {
            const std::uint8_t r = motionPixels[(static_cast<std::size_t>(y) * 640u + static_cast<std::size_t>(x)) * 4u];
            newRightPeak = std::max(newRightPeak, r);
            newRightMean += r;
            ++countRight;
        }
    }
    CHECK(oldLeftPeak < 60);
    CHECK((oldLeftMean / std::max(1, countLeft)) < 25.0);
    CHECK(newRightPeak > 180);
    CHECK((newRightMean / std::max(1, countRight)) > 45.0);

    // 3. All developer diagnostic visualization modes render without GL errors
    for (int dm : {1, 2, 3, 4, 5, 6}) {
        rCfg.diagnosticViewMode = dm;
        renderer.renderViewport(640, 360, 0.0f, rCfg, aCfg, fxCfg, false);
        CHECK(glGetError() == GL_NO_ERROR);
    }

    renderer.shutdown();
}

TEST_CASE("Audio export configuration: detection, MP4 stream copy, WebM Opus transcode, audio removal, trimming, and cancellation") {
    if (glfwInit() != GLFW_TRUE) {
        return;
    }
    struct GlfwGuard {
        GLFWwindow* win = nullptr;
        ~GlfwGuard() {
            if (win != nullptr) glfwDestroyWindow(win);
            glfwTerminate();
        }
    } guard;

    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    guard.win = glfwCreateWindow(640, 360, "PRISM_AUDIO_EXPORT_TEST", nullptr, nullptr);
    REQUIRE(guard.win != nullptr);
    glfwMakeContextCurrent(guard.win);
    REQUIRE(gladLoadGL(glfwGetProcAddress) != 0);

    const auto shaderDir = prism::utils::Paths::resolveAssetPath("shaders");
    prism::rendering::Renderer renderer;
    REQUIRE(renderer.initialize(shaderDir, "Standard").hasValue());

    const auto tempDir = std::filesystem::temp_directory_path();
    const ScopedTempDir exportRoot{tempDir / "prism_audio_export_test"};
    std::filesystem::create_directories(exportRoot.path);

    // 10.0s source MP4 (MPEG4 + AAC 44.1kHz stereo 440Hz tone) for long-duration & trim tests
    const ScopedTempFile srcAv{tempDir / "prism_audio_test_av.mp4"};
    REQUIRE(createSyntheticVideoWithAudio(srcAv.path, 320, 240, 15, 10.0));

    // 1.5s video-only MP4 (no audio stream)
    const ScopedTempFile srcSilent{tempDir / "prism_audio_test_video_only.mp4"};
    {
        std::vector<std::int64_t> ptsTicks;
        for (int i = 0; i < 24; ++i) ptsTicks.push_back(i);
        REQUIRE(createSyntheticVideo(srcSilent.path, AV_CODEC_ID_MPEG4, 320, 240, 15, ptsTicks));
    }

    // 1. Verify audio stream detection metadata
    {
        prism::video::VideoDecoder dec;
        auto avInfo = dec.open(srcAv.path);
        REQUIRE(avInfo.hasValue());
        CHECK(avInfo.value().hasAudio);
        CHECK(avInfo.value().audioCodecName == "aac");
        CHECK(avInfo.value().audioSampleRate == 44100);
        CHECK(avInfo.value().audioChannels == 2);
        dec.close();

        auto silentInfo = dec.open(srcSilent.path);
        REQUIRE(silentInfo.hasValue());
        CHECK_FALSE(silentInfo.value().hasAudio);
        CHECK(silentInfo.value().audioCodecName.empty());
        CHECK(silentInfo.value().audioSampleRate == 0);
        dec.close();
    }

    struct ProbeStats {
        unsigned int numStreams = 0;
        int videoStreams = 0;
        int audioStreams = 0;
        AVCodecID audioCodec = AV_CODEC_ID_NONE;
        double videoDurationSec = 0.0;
        double audioDurationSec = 0.0;
        double audioRms = 0.0;
    };

    auto probeFile = [](const std::filesystem::path& filePath) -> ProbeStats {
        ProbeStats s{};
        AVFormatContext* raw = nullptr;
        if (avformat_open_input(&raw, filePath.string().c_str(), nullptr, nullptr) < 0 || raw == nullptr) {
            return s;
        }
        prism::video::AVFormatContextPtr fmt(raw);
        if (avformat_find_stream_info(fmt.get(), nullptr) < 0) {
            return s;
        }
        s.numStreams = fmt->nb_streams;
        int aIdx = -1;
        for (unsigned int i = 0; i < fmt->nb_streams; ++i) {
            const AVStream* st = fmt->streams[i];
            if (st == nullptr || st->codecpar == nullptr) continue;
            const double dur = (st->duration != AV_NOPTS_VALUE && st->duration > 0)
                ? static_cast<double>(st->duration) * av_q2d(st->time_base)
                : (fmt->duration != AV_NOPTS_VALUE ? static_cast<double>(fmt->duration) / AV_TIME_BASE : 0.0);
            if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                ++s.videoStreams;
                s.videoDurationSec = dur;
            } else if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
                ++s.audioStreams;
                s.audioCodec = st->codecpar->codec_id;
                s.audioDurationSec = dur;
                if (aIdx < 0) aIdx = static_cast<int>(i);
            }
        }
        if (aIdx >= 0) {
            const AVCodec* dec = avcodec_find_decoder(fmt->streams[aIdx]->codecpar->codec_id);
            if (dec != nullptr) {
                prism::video::AVCodecContextPtr ctx(avcodec_alloc_context3(dec));
                if (ctx && avcodec_parameters_to_context(ctx.get(), fmt->streams[aIdx]->codecpar) >= 0 &&
                    avcodec_open2(ctx.get(), dec, nullptr) >= 0) {
                    prism::video::AVPacketPtr pkt(av_packet_alloc());
                    prism::video::AVFramePtr frm(av_frame_alloc());
                    double sumSq = 0.0;
                    std::size_t sampleCount = 0;
                    while (av_read_frame(fmt.get(), pkt.get()) >= 0) {
                        if (pkt->stream_index == aIdx && avcodec_send_packet(ctx.get(), pkt.get()) >= 0) {
                            while (avcodec_receive_frame(ctx.get(), frm.get()) == 0) {
                                if (av_sample_fmt_is_planar(static_cast<AVSampleFormat>(frm->format)) &&
                                    static_cast<AVSampleFormat>(frm->format) == AV_SAMPLE_FMT_FLTP) {
                                    const auto* ch0 = reinterpret_cast<const float*>(frm->data[0]);
                                    for (int k = 0; k < frm->nb_samples; ++k) {
                                        sumSq += static_cast<double>(ch0[k]) * static_cast<double>(ch0[k]);
                                        ++sampleCount;
                                    }
                                }
                                av_frame_unref(frm.get());
                            }
                        }
                        av_packet_unref(pkt.get());
                    }
                    if (sampleCount > 0) {
                        s.audioRms = std::sqrt(sumSq / static_cast<double>(sampleCount));
                    }
                }
            }
        }
        return s;
    };

    const auto baseCfg = prism::core::ConfigManager::makeDefault();
    auto runExport = [&](prism::export_io::ExportManager& mgr, const prism::export_io::ExportJobConfig& job) {
        REQUIRE(mgr.startExport(job).hasValue());
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
        while (mgr.isActive()) {
            mgr.stepRenderOnGlThread(renderer);
            REQUIRE(std::chrono::steady_clock::now() < deadline);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return mgr.progress();
    };

    auto makeJob = [&](const std::filesystem::path& src, prism::export_io::ExportFormat fmt, const std::string& name) {
        prism::export_io::ExportJobConfig job;
        job.sourceVideoPath = src.string();
        job.outputDirectory = exportRoot.path.string();
        job.baseFileName = name;
        job.format = fmt;
        job.outputWidth = 320;
        job.outputHeight = 180;
        job.fps = 15.0;
        job.bitrateKbps = 2000;
        job.qualityPercent = 80;
        job.startTimeSeconds = 0.0;
        job.endTimeSeconds = 1.5;
        job.includeAudio = true;
        job.rendererConfig = baseCfg.renderer;
        job.asciiConfig = baseCfg.ascii;
        job.effectsConfig = baseCfg.effects;
        return job;
    };

    prism::export_io::ExportManager mgr;

    // 2. Long-duration (9.6s) MP4 with AAC audio enabled (compatible stream copy)
    {
        auto job = makeJob(srcAv.path, prism::export_io::ExportFormat::MP4, "mp4_with_audio");
        job.startTimeSeconds = 0.0;
        job.endTimeSeconds = 9.6;
        job.includeAudio = true;
        const auto res = runExport(mgr, job);
        REQUIRE(res.completed);
        const auto p = probeFile(res.outputPath);
        CHECK(p.videoStreams == 1);
        CHECK(p.audioStreams == 1);
        CHECK(p.audioCodec == AV_CODEC_ID_AAC);
        CHECK(p.videoDurationSec >= 9.2);
        CHECK(p.audioDurationSec >= 9.2);
        CHECK(std::abs(p.videoDurationSec - p.audioDurationSec) < 0.25);
        CHECK(p.audioRms > 0.05);
    }

    // 3. MP4 with audio disabled -> strictly 1 video stream, zero audio stream
    {
        auto job = makeJob(srcAv.path, prism::export_io::ExportFormat::MP4, "mp4_audio_disabled");
        job.includeAudio = false;
        const auto res = runExport(mgr, job);
        REQUIRE(res.completed);
        const auto p = probeFile(res.outputPath);
        CHECK(p.numStreams == 1);
        CHECK(p.videoStreams == 1);
        CHECK(p.audioStreams == 0);
    }

    // 4. Video-only MP4 with includeAudio=true -> gracefully produces video only (no silent audio track)
    {
        auto job = makeJob(srcSilent.path, prism::export_io::ExportFormat::MP4, "mp4_source_no_audio");
        job.endTimeSeconds = 1.2;
        job.includeAudio = true;
        const auto res = runExport(mgr, job);
        REQUIRE(res.completed);
        const auto p = probeFile(res.outputPath);
        CHECK(p.numStreams == 1);
        CHECK(p.videoStreams == 1);
        CHECK(p.audioStreams == 0);
    }

    // 5. Trimmed MP4 export with audio enabled -> audio & video durations match trimmed span [1.2, 2.7]
    {
        auto job = makeJob(srcAv.path, prism::export_io::ExportFormat::MP4, "mp4_trimmed_audio");
        job.startTimeSeconds = 1.2;
        job.endTimeSeconds = 2.7;
        job.includeAudio = true;
        const auto res = runExport(mgr, job);
        REQUIRE(res.completed);
        const auto p = probeFile(res.outputPath);
        CHECK(p.videoStreams == 1);
        CHECK(p.audioStreams == 1);
        CHECK(p.videoDurationSec >= 1.35);
        CHECK(p.videoDurationSec <= 1.75);
        CHECK(p.audioDurationSec >= 1.35);
        CHECK(p.audioDurationSec <= 1.75);
        CHECK(std::abs(p.videoDurationSec - p.audioDurationSec) < 0.20);
        CHECK(p.audioRms > 0.05);
    }

    // 6. WebM with audio enabled (transcoded to Opus) & trimmed WebM without audio
    {
        auto job = makeJob(srcAv.path, prism::export_io::ExportFormat::WebM, "webm_with_opus");
        job.startTimeSeconds = 0.5;
        job.endTimeSeconds = 1.7;
        job.includeAudio = true;
        const auto res = runExport(mgr, job);
        REQUIRE(res.completed);
        const auto p = probeFile(res.outputPath);
        CHECK(p.videoStreams == 1);
        CHECK(p.audioStreams == 1);
        CHECK((p.audioCodec == AV_CODEC_ID_OPUS || p.audioCodec == AV_CODEC_ID_VORBIS));
        CHECK(p.audioDurationSec >= 0.95);
        CHECK(p.audioDurationSec <= 1.45);

        auto jobNoAudio = makeJob(srcAv.path, prism::export_io::ExportFormat::WebM, "webm_no_audio");
        jobNoAudio.endTimeSeconds = 0.8;
        jobNoAudio.includeAudio = false;
        const auto resNoAudio = runExport(mgr, jobNoAudio);
        REQUIRE(resNoAudio.completed);
        const auto pNoAudio = probeFile(resNoAudio.outputPath);
        CHECK(pNoAudio.numStreams == 1);
        CHECK(pNoAudio.audioStreams == 0);

        // WebM (Opus) -> MP4 (transcodes Opus audio to AAC cleanly)
        auto jobOpusToMp4 = makeJob(res.outputPath, prism::export_io::ExportFormat::MP4, "opus_to_mp4_aac");
        jobOpusToMp4.endTimeSeconds = 0.9;
        jobOpusToMp4.includeAudio = true;
        const auto resOpusToMp4 = runExport(mgr, jobOpusToMp4);
        REQUIRE(resOpusToMp4.completed);
        const auto pOpusToMp4 = probeFile(resOpusToMp4.outputPath);
        CHECK(pOpusToMp4.videoStreams == 1);
        CHECK(pOpusToMp4.audioStreams == 1);
        CHECK(pOpusToMp4.audioCodec == AV_CODEC_ID_AAC);
        CHECK(pOpusToMp4.audioRms > 0.05);
    }

    // 7. Export cancellation mid-audio export cleans up partial output cleanly
    {
        auto job = makeJob(srcAv.path, prism::export_io::ExportFormat::MP4, "mp4_audio_cancel");
        job.endTimeSeconds = 4.0;
        job.includeAudio = true;
        REQUIRE(mgr.startExport(job).hasValue());
        for (int i = 0; i < 4 && mgr.isActive(); ++i) {
            mgr.stepRenderOnGlThread(renderer);
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        mgr.cancelExport();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (mgr.isActive()) {
            mgr.stepRenderOnGlThread(renderer);
            REQUIRE(std::chrono::steady_clock::now() < deadline);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto res = mgr.progress();
        CHECK(res.cancelled);
        CHECK_FALSE(res.completed);
        CHECK_FALSE(std::filesystem::exists(exportRoot.path / "mp4_audio_cancel.mp4"));
    }

    if (const char* verifyDir = std::getenv("PRISM_EXPORT_AUDIO_VERIFY_DIR"); verifyDir != nullptr && verifyDir[0] != '\0') {
        std::error_code ec;
        const std::filesystem::path dstDir(verifyDir);
        std::filesystem::create_directories(dstDir, ec);
        for (const auto& entry : std::filesystem::directory_iterator(exportRoot.path, ec)) {
            if (entry.is_regular_file()) {
                std::filesystem::copy_file(
                    entry.path(),
                    dstDir / entry.path().filename(),
                    std::filesystem::copy_options::overwrite_existing,
                    ec
                );
            }
        }
    }

    mgr.shutdown(&renderer);
    renderer.shutdown();
}

TEST_SUITE_END();
