#include "export/MediaEncoder.hpp"

#include "utils/Log.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <unordered_map>

namespace prism::export_io {

namespace {

bool canStreamCopyAudio(ExportFormat format, const AVCodecParameters* par) noexcept {
    if (par == nullptr || par->extradata_size <= 0) {
        return false;
    }
    if (format == ExportFormat::MP4) {
        return par->codec_id == AV_CODEC_ID_AAC;
    }
    if (format == ExportFormat::WebM) {
        return par->codec_id == AV_CODEC_ID_OPUS;
    }
    return false;
}

int mapQualityToX264Crf(int qualityPercent) noexcept {
    const int q = std::clamp(qualityPercent, 10, 100);
    // 100 -> CRF 14 (visually lossless), 85 -> CRF 18, 10 -> CRF 34
    return static_cast<int>(std::lround(34.0 - (static_cast<double>(q - 10) / 90.0) * 20.0));
}

int mapQualityToVpxCrf(int qualityPercent) noexcept {
    const int q = std::clamp(qualityPercent, 10, 100);
    return static_cast<int>(std::lround(44.0 - (static_cast<double>(q - 10) / 90.0) * 26.0));
}

AVSampleFormat pickBestSampleFormat(const AVCodec* codec) noexcept {
    if (codec == nullptr) {
        return AV_SAMPLE_FMT_FLTP;
    }
    const enum AVSampleFormat* fmts = nullptr;
    int numFmts = 0;
    if (avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0,
                                     reinterpret_cast<const void**>(&fmts), &numFmts) >= 0 &&
        fmts != nullptr && numFmts > 0) {
        for (int i = 0; i < numFmts; ++i) {
            if (fmts[i] == AV_SAMPLE_FMT_FLTP) return AV_SAMPLE_FMT_FLTP;
        }
        for (int i = 0; i < numFmts; ++i) {
            if (fmts[i] == AV_SAMPLE_FMT_FLT) return AV_SAMPLE_FMT_FLT;
        }
        for (int i = 0; i < numFmts; ++i) {
            if (fmts[i] == AV_SAMPLE_FMT_S16) return AV_SAMPLE_FMT_S16;
        }
        return fmts[0];
    }
    return AV_SAMPLE_FMT_FLTP;
}

int pickBestSampleRate(const AVCodec* codec, int preferredRate) noexcept {
    if (codec == nullptr) {
        return preferredRate;
    }
    const int* rates = nullptr;
    int numRates = 0;
    if (avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_SAMPLE_RATE, 0,
                                     reinterpret_cast<const void**>(&rates), &numRates) >= 0 &&
        rates != nullptr && numRates > 0) {
        for (int i = 0; i < numRates; ++i) {
            if (rates[i] == preferredRate) return preferredRate;
        }
        for (int i = 0; i < numRates; ++i) {
            if (rates[i] == 48000) return 48000;
        }
        return rates[0];
    }
    return preferredRate;
}

// Fast O(1)-memory adaptive 256-color palette quantization + 2x2 Bayer dithering for GIF AV_PIX_FMT_PAL8
void quantizeRgbaToPal8(
    const core::VideoFrame& rgba,
    int targetW,
    int targetH,
    uint8_t* dstIndices,
    int dstStride,
    uint32_t* dstPalette
) {
    // 1. Sample frame into RGB555 frequency table
    std::array<std::uint32_t, 32768> hist{};
    const int stepX = std::max(1, targetW / 160);
    const int stepY = std::max(1, targetH / 120);
    for (int y = 0; y < targetH; y += stepY) {
        const std::uint8_t* row = rgba.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(rgba.width) * 4u;
        for (int x = 0; x < targetW; x += stepX) {
            const std::uint8_t* p = row + static_cast<std::size_t>(x) * 4u;
            const std::size_t key = ((p[0] >> 3) << 10) | ((p[1] >> 3) << 5) | (p[2] >> 3);
            hist[key] += 1;
        }
    }

    // Extract top 128 most frequent distinct colors + 128 uniform 5x5x5 cube + 3 grays
    struct Bin {
        std::uint32_t count = 0;
        std::uint16_t key = 0;
    };
    std::vector<Bin> bins;
    bins.reserve(1024);
    for (std::size_t k = 0; k < hist.size(); ++k) {
        if (hist[k] > 0) {
            bins.push_back({hist[k], static_cast<std::uint16_t>(k)});
        }
    }
    const std::size_t adaptiveCount = std::min<std::size_t>(128, bins.size());
    if (adaptiveCount > 0) {
        std::partial_sort(bins.begin(), bins.begin() + static_cast<std::ptrdiff_t>(adaptiveCount), bins.end(),
                          [](const Bin& a, const Bin& b) { return a.count > b.count; });
    }

    std::array<std::array<int, 3>, 256> palRgb{};
    std::size_t palIdx = 0;
    for (std::size_t i = 0; i < adaptiveCount; ++i) {
        const std::uint16_t k = bins[i].key;
        const int r = ((k >> 10) & 31) * 255 / 31;
        const int g = ((k >> 5) & 31) * 255 / 31;
        const int b = (k & 31) * 255 / 31;
        palRgb[palIdx++] = {r, g, b};
    }
    // Fill remaining slots with uniform 5x5x5 RGB cube (125 entries) + grayscale steps
    for (int r = 0; r < 5 && palIdx < 256; ++r) {
        for (int g = 0; g < 5 && palIdx < 256; ++g) {
            for (int b = 0; b < 5 && palIdx < 256; ++b) {
                palRgb[palIdx++] = {r * 255 / 4, g * 255 / 4, b * 255 / 4};
            }
        }
    }
    while (palIdx < 256) {
        const int gray = static_cast<int>((palIdx * 255) / 255);
        palRgb[palIdx++] = {gray, gray, gray};
    }

    for (int i = 0; i < 256; ++i) {
        dstPalette[i] = 0xFF000000u |
            (static_cast<std::uint32_t>(palRgb[static_cast<std::size_t>(i)][0]) << 16) |
            (static_cast<std::uint32_t>(palRgb[static_cast<std::size_t>(i)][1]) << 8) |
            static_cast<std::uint32_t>(palRgb[static_cast<std::size_t>(i)][2]);
    }

    // 16-bit RGB555 LUT cache for fast nearest-palette lookup
    std::array<std::uint8_t, 32768> lutCache{};
    std::array<bool, 32768> lutValid{};
    static constexpr int kBayer2x2[2][2] = {{-6, 6}, {3, -3}};

    for (int y = 0; y < targetH; ++y) {
        const std::uint8_t* srcRow = rgba.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(rgba.width) * 4u;
        std::uint8_t* dstRow = dstIndices + static_cast<std::size_t>(y) * static_cast<std::size_t>(dstStride);
        for (int x = 0; x < targetW; ++x) {
            const std::uint8_t* p = srcRow + static_cast<std::size_t>(x) * 4u;
            const int d = kBayer2x2[y & 1][x & 1];
            const int cr = std::clamp(static_cast<int>(p[0]) + d, 0, 255);
            const int cg = std::clamp(static_cast<int>(p[1]) + d, 0, 255);
            const int cb = std::clamp(static_cast<int>(p[2]) + d, 0, 255);
            const std::size_t key = ((cr >> 3) << 10) | ((cg >> 3) << 5) | (cb >> 3);

            if (!lutValid[key]) {
                int bestIdx = 0;
                int bestDist = 0x7FFFFFFF;
                for (int i = 0; i < 256; ++i) {
                    const int dr = cr - palRgb[static_cast<std::size_t>(i)][0];
                    const int dg = cg - palRgb[static_cast<std::size_t>(i)][1];
                    const int db = cb - palRgb[static_cast<std::size_t>(i)][2];
                    const int dist = dr * dr * 3 + dg * dg * 4 + db * db * 2;
                    if (dist < bestDist) {
                        bestDist = dist;
                        bestIdx = i;
                        if (dist == 0) break;
                    }
                }
                lutCache[key] = static_cast<std::uint8_t>(bestIdx);
                lutValid[key] = true;
            }
            dstRow[x] = lutCache[key];
        }
    }
}

}  // namespace

MediaEncoder::~MediaEncoder() {
    if (active_ && !finalized_) {
        abortAndCleanup();
    } else {
        closeAllHandles();
    }
}

utils::Result<void> MediaEncoder::begin(const ExportJobConfig& job) {
    closeAllHandles();
    job_ = job;
    active_ = false;
    finalized_ = false;
    videoFrameIndex_ = 0;
    createdFiles_.clear();

    if (job.outputWidth < 16 || job.outputHeight < 16 || job.fps <= 0.0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Invalid export resolution or frame rate",
            .context = "MediaEncoder::begin"
        };
    }

    std::error_code ec;
    const std::filesystem::path outDir(job.outputDirectory);
    std::filesystem::create_directories(outDir, ec);
    if (ec) {
        return utils::Error{
            .code = utils::ErrorCode::IoError,
            .message = "Failed to create output directory: " + ec.message(),
            .context = "MediaEncoder::begin"
        };
    }

    const std::string safeBase = job.baseFileName.empty() ? "prism_export" : job.baseFileName;
    if (job.format == ExportFormat::PngSequence) {
        primaryOutputPath_ = outDir / safeBase;
        std::filesystem::create_directories(primaryOutputPath_, ec);
        if (ec) {
            return utils::Error{
                .code = utils::ErrorCode::IoError,
                .message = "Failed to create PNG sequence directory: " + ec.message(),
                .context = "MediaEncoder::begin"
            };
        }
    } else {
        primaryOutputPath_ = outDir / (safeBase + exportFormatExtension(job.format));
    }

    encWidth_ = (job.format == ExportFormat::MP4 || job.format == ExportFormat::WebM)
        ? (job.outputWidth & ~1)
        : job.outputWidth;
    encHeight_ = (job.format == ExportFormat::MP4 || job.format == ExportFormat::WebM)
        ? (job.outputHeight & ~1)
        : job.outputHeight;
    encWidth_ = std::max(16, encWidth_);
    encHeight_ = std::max(16, encHeight_);

    utils::Result<void> res = utils::Result<void>::ok();
    if (job.format == ExportFormat::MP4 || job.format == ExportFormat::WebM) {
        res = openContainerVideoAndAudio(job);
    } else if (job.format == ExportFormat::GIF) {
        res = openGifMuxer(job);
    } else {
        res = openPngEncoder(job);
    }

    if (!res) {
        abortAndCleanup();
        return res.error();
    }

    active_ = true;
    return utils::Result<void>::ok();
}

utils::Result<void> MediaEncoder::openContainerVideoAndAudio(const ExportJobConfig& job) {
    const std::string outStr = primaryOutputPath_.string();
    AVFormatContext* rawOut = nullptr;
    if (avformat_alloc_output_context2(&rawOut, nullptr, nullptr, outStr.c_str()) < 0 || rawOut == nullptr) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to allocate output format context for " + outStr,
            .context = "MediaEncoder::openContainerVideoAndAudio"
        };
    }
    outFmtCtx_.reset(rawOut);

    const AVCodec* videoCodec = nullptr;
    if (job.format == ExportFormat::MP4) {
        videoCodec = avcodec_find_encoder_by_name("libx264");
        if (videoCodec == nullptr) {
            videoCodec = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
        }
    } else {
        videoCodec = avcodec_find_encoder_by_name("libvpx-vp9");
        if (videoCodec == nullptr) {
            videoCodec = avcodec_find_encoder_by_name("libvpx");
        }
        if (videoCodec == nullptr) {
            videoCodec = avcodec_find_encoder(AV_CODEC_ID_VP8);
        }
    }

    if (videoCodec == nullptr) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Required FFmpeg video encoder not available",
            .context = "MediaEncoder::openContainerVideoAndAudio"
        };
    }

    videoOutStream_ = avformat_new_stream(outFmtCtx_.get(), nullptr);
    if (videoOutStream_ == nullptr) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to create output video stream",
            .context = "MediaEncoder::openContainerVideoAndAudio"
        };
    }

    videoEncCtx_.reset(avcodec_alloc_context3(videoCodec));
    if (!videoEncCtx_) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to allocate video encoder context",
            .context = "MediaEncoder::openContainerVideoAndAudio"
        };
    }

    const int fpsNum = std::max(1, static_cast<int>(std::lround(job.fps * 1000.0)));
    constexpr int fpsDen = 1000;
    videoTimeBase_ = AVRational{fpsDen, fpsNum};

    videoEncCtx_->width = encWidth_;
    videoEncCtx_->height = encHeight_;
    videoEncCtx_->time_base = videoTimeBase_;
    videoEncCtx_->framerate = AVRational{fpsNum, fpsDen};
    videoEncCtx_->pix_fmt = AV_PIX_FMT_YUV420P;
    videoEncCtx_->gop_size = std::max(12, static_cast<int>(std::lround(job.fps)));
    videoEncCtx_->bit_rate = static_cast<std::int64_t>(std::max(200, job.bitrateKbps)) * 1000LL;
    videoEncCtx_->thread_count = 0;

    if ((outFmtCtx_->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
        videoEncCtx_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    AVDictionary* codecOpts = nullptr;
    if (job.format == ExportFormat::MP4 && std::string(videoCodec->name) == "libx264") {
        av_dict_set(&codecOpts, "preset", "medium", 0);
        av_dict_set(&codecOpts, "crf", std::to_string(mapQualityToX264Crf(job.qualityPercent)).c_str(), 0);
    } else if (job.format == ExportFormat::WebM) {
        av_dict_set(&codecOpts, "crf", std::to_string(mapQualityToVpxCrf(job.qualityPercent)).c_str(), 0);
        if (std::string(videoCodec->name) == "libvpx-vp9") {
            av_dict_set(&codecOpts, "row-mt", "1", 0);
            av_dict_set(&codecOpts, "deadline", "good", 0);
            av_dict_set(&codecOpts, "cpu-used", "2", 0);
        }
    }

    const int openRet = avcodec_open2(videoEncCtx_.get(), videoCodec, &codecOpts);
    av_dict_free(&codecOpts);
    if (openRet < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to open video encoder: " + video::formatFFmpegError(openRet),
            .context = "MediaEncoder::openContainerVideoAndAudio"
        };
    }

    if (avcodec_parameters_from_context(videoOutStream_->codecpar, videoEncCtx_.get()) < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to copy video encoder parameters",
            .context = "MediaEncoder::openContainerVideoAndAudio"
        };
    }
    videoOutStream_->time_base = videoTimeBase_;
    videoOutStream_->avg_frame_rate = videoEncCtx_->framerate;

    // Optional synchronized audio track preservation
    if (job.includeAudio && !job.sourceVideoPath.empty()) {
        auto audioRes = tryInitAudioSync(job);
        if (!audioRes) {
            PRISM_LOG_WARN("export", "Audio preservation skipped: {}", audioRes.error().message);
            hasAudio_ = false;
        }
    }

    if ((outFmtCtx_->oformat->flags & AVFMT_NOFILE) == 0) {
        const int ioRet = avio_open(&outFmtCtx_->pb, outStr.c_str(), AVIO_FLAG_WRITE);
        if (ioRet < 0) {
            return utils::Error{
                .code = utils::ErrorCode::IoError,
                .message = "Unable to open output file: " + video::formatFFmpegError(ioRet),
                .context = "MediaEncoder::openContainerVideoAndAudio"
            };
        }
        createdFiles_.push_back(primaryOutputPath_);
    }

    AVDictionary* muxOpts = nullptr;
    if (job.format == ExportFormat::MP4) {
        av_dict_set(&muxOpts, "movflags", "faststart", 0);
    }
    const int hdrRet = avformat_write_header(outFmtCtx_.get(), &muxOpts);
    av_dict_free(&muxOpts);
    if (hdrRet < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to write container header: " + video::formatFFmpegError(hdrRet),
            .context = "MediaEncoder::openContainerVideoAndAudio"
        };
    }

    encVideoFrame_.reset(av_frame_alloc());
    encPacket_.reset(av_packet_alloc());
    if (!encVideoFrame_ || !encPacket_) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to allocate encoding frame/packet",
            .context = "MediaEncoder::openContainerVideoAndAudio"
        };
    }

    encVideoFrame_->format = videoEncCtx_->pix_fmt;
    encVideoFrame_->width = encWidth_;
    encVideoFrame_->height = encHeight_;
    if (av_frame_get_buffer(encVideoFrame_.get(), 0) < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to allocate encoding pixel buffer",
            .context = "MediaEncoder::openContainerVideoAndAudio"
        };
    }

    PRISM_LOG_INFO(
        "export",
        "Initialized {} encoder ({}x{}, {:.2f} fps, {} kbps, audio={})",
        videoCodec->name,
        encWidth_,
        encHeight_,
        job.fps,
        job.bitrateKbps,
        hasAudio_ ? "yes" : "no"
    );
    return utils::Result<void>::ok();
}

utils::Result<void> MediaEncoder::tryInitAudioSync(const ExportJobConfig& job) {
    AVFormatContext* rawIn = nullptr;
    if (avformat_open_input(&rawIn, job.sourceVideoPath.c_str(), nullptr, nullptr) < 0 || rawIn == nullptr) {
        return utils::Error{utils::ErrorCode::VideoOpenFailed, "Could not open source for audio", "MediaEncoder"};
    }
    video::AVFormatContextPtr inFmt(rawIn);

    if (avformat_find_stream_info(inFmt.get(), nullptr) < 0) {
        return utils::Error{utils::ErrorCode::VideoOpenFailed, "No stream info for audio", "MediaEncoder"};
    }

    const AVCodec* audioDec = nullptr;
    const int aIdx = av_find_best_stream(inFmt.get(), AVMEDIA_TYPE_AUDIO, -1, -1, &audioDec, 0);
    if (aIdx < 0) {
        return utils::Error{utils::ErrorCode::VideoStreamNotFound, "Source has no audio stream", "MediaEncoder"};
    }

    const AVStream* inAudioStream = inFmt->streams[aIdx];
    if (inAudioStream == nullptr || inAudioStream->codecpar == nullptr) {
        return utils::Error{utils::ErrorCode::VideoStreamNotFound, "Invalid source audio stream parameters", "MediaEncoder"};
    }

    audioInStreamIndex_ = aIdx;
    audioInTimeBase_ = (inAudioStream->time_base.num > 0 && inAudioStream->time_base.den > 0)
        ? inAudioStream->time_base
        : AVRational{1, std::max(1, inAudioStream->codecpar->sample_rate)};
    audioCursorSeconds_ = 0.0;
    audioMaxDurationSeconds_ = (job.endTimeSeconds > job.startTimeSeconds)
        ? (job.endTimeSeconds - job.startTimeSeconds)
        : 1e9;
    audioNextPts_ = 0;
    audioDecodingEof_ = false;
    audioStreamCopy_ = false;
    audioCopyAnchored_ = false;
    audioCopyAnchorSec_ = job.startTimeSeconds;
    audioCopyLastDts_ = AV_NOPTS_VALUE;
    firstAudioFrameAligned_ = false;

    // Fast path: direct packet copy when source codec & extradata match target container
    if (canStreamCopyAudio(job.format, inAudioStream->codecpar)) {
        AVStream* outStream = avformat_new_stream(outFmtCtx_.get(), nullptr);
        if (outStream == nullptr) {
            return utils::Error{utils::ErrorCode::ExportError, "Could not allocate audio copy stream", "MediaEncoder"};
        }
        if (avcodec_parameters_copy(outStream->codecpar, inAudioStream->codecpar) < 0) {
            return utils::Error{utils::ErrorCode::ExportError, "Failed to copy audio stream parameters", "MediaEncoder"};
        }
        outStream->codecpar->codec_tag = 0;
        outStream->time_base = audioInTimeBase_;

        if (job.startTimeSeconds > 0.01) {
            const double seekSec = std::max(0.0, job.startTimeSeconds - 0.05);
            const std::int64_t seekTarget = static_cast<std::int64_t>(seekSec / av_q2d(audioInTimeBase_));
            av_seek_frame(inFmt.get(), aIdx, seekTarget, AVSEEK_FLAG_BACKWARD);
        }

        audioInPacket_.reset(av_packet_alloc());
        if (!audioInPacket_) {
            return utils::Error{utils::ErrorCode::ExportError, "Failed to allocate audio packet", "MediaEncoder"};
        }

        audioInFmtCtx_ = std::move(inFmt);
        audioOutStream_ = outStream;
        audioStreamCopy_ = true;
        hasAudio_ = true;
        PRISM_LOG_INFO(
            "export",
            "Preserving audio via compatible stream copy ({} Hz, {} ch)",
            inAudioStream->codecpar->sample_rate,
            inAudioStream->codecpar->ch_layout.nb_channels
        );
        return utils::Result<void>::ok();
    }

    if (audioDec == nullptr) {
        return utils::Error{utils::ErrorCode::VideoCodecUnsupported, "Unsupported source audio codec", "MediaEncoder"};
    }

    video::AVCodecContextPtr decCtx(avcodec_alloc_context3(audioDec));
    if (!decCtx || avcodec_parameters_to_context(decCtx.get(), inAudioStream->codecpar) < 0 ||
        avcodec_open2(decCtx.get(), audioDec, nullptr) < 0) {
        return utils::Error{utils::ErrorCode::VideoCodecUnsupported, "Unsupported source audio codec", "MediaEncoder"};
    }

    const AVCodec* audioEnc = nullptr;
    if (job.format == ExportFormat::MP4) {
        audioEnc = avcodec_find_encoder(AV_CODEC_ID_AAC);
    } else {
        audioEnc = avcodec_find_encoder_by_name("libopus");
        if (audioEnc == nullptr) {
            audioEnc = avcodec_find_encoder(AV_CODEC_ID_OPUS);
        }
        if (audioEnc == nullptr) {
            audioEnc = avcodec_find_encoder_by_name("libvorbis");
        }
    }
    if (audioEnc == nullptr) {
        return utils::Error{utils::ErrorCode::ExportError, "No compatible audio encoder found", "MediaEncoder"};
    }

    AVStream* outStream = avformat_new_stream(outFmtCtx_.get(), nullptr);
    if (outStream == nullptr) {
        return utils::Error{utils::ErrorCode::ExportError, "Could not allocate audio stream", "MediaEncoder"};
    }

    video::AVCodecContextPtr encCtx(avcodec_alloc_context3(audioEnc));
    if (!encCtx) {
        return utils::Error{utils::ErrorCode::ExportError, "Could not allocate audio encoder context", "MediaEncoder"};
    }

    const int preferredRate = (job.format == ExportFormat::WebM)
        ? 48000
        : (decCtx->sample_rate > 0 ? decCtx->sample_rate : 48000);
    const int targetRate = pickBestSampleRate(audioEnc, preferredRate);
    const AVSampleFormat targetFmt = pickBestSampleFormat(audioEnc);

    AVChannelLayout outChLayout{};
    av_channel_layout_default(&outChLayout, std::min(2, std::max(1, decCtx->ch_layout.nb_channels)));

    encCtx->sample_rate = targetRate;
    encCtx->sample_fmt = targetFmt;
    av_channel_layout_copy(&encCtx->ch_layout, &outChLayout);
    encCtx->bit_rate = (job.format == ExportFormat::WebM) ? 128000 : 192000;
    encCtx->time_base = AVRational{1, targetRate};
    if ((outFmtCtx_->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
        encCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    if (avcodec_open2(encCtx.get(), audioEnc, nullptr) < 0) {
        av_channel_layout_uninit(&outChLayout);
        return utils::Error{utils::ErrorCode::ExportError, "Failed to open audio encoder", "MediaEncoder"};
    }
    av_channel_layout_uninit(&outChLayout);

    if (avcodec_parameters_from_context(outStream->codecpar, encCtx.get()) < 0) {
        return utils::Error{utils::ErrorCode::ExportError, "Failed to copy audio parameters", "MediaEncoder"};
    }
    outStream->time_base = encCtx->time_base;

    SwrContext* rawSwr = nullptr;
    AVChannelLayout inChLayout{};
    if (decCtx->ch_layout.nb_channels > 0) {
        av_channel_layout_copy(&inChLayout, &decCtx->ch_layout);
    } else {
        av_channel_layout_default(&inChLayout, 2);
    }
    if (swr_alloc_set_opts2(
            &rawSwr,
            &encCtx->ch_layout,
            encCtx->sample_fmt,
            encCtx->sample_rate,
            &inChLayout,
            decCtx->sample_fmt,
            decCtx->sample_rate > 0 ? decCtx->sample_rate : 48000,
            0,
            nullptr
        ) < 0 || rawSwr == nullptr || swr_init(rawSwr) < 0) {
        av_channel_layout_uninit(&inChLayout);
        if (rawSwr != nullptr) swr_free(&rawSwr);
        return utils::Error{utils::ErrorCode::ExportError, "Failed to initialize audio resampler", "MediaEncoder"};
    }
    av_channel_layout_uninit(&inChLayout);
    video::SwrContextPtr swr(rawSwr);

    const int frameSize = encCtx->frame_size > 0 ? encCtx->frame_size : 1024;
    video::AVAudioFifoPtr fifo(av_audio_fifo_alloc(encCtx->sample_fmt, encCtx->ch_layout.nb_channels, frameSize * 4));
    if (!fifo) {
        return utils::Error{utils::ErrorCode::ExportError, "Failed to allocate audio FIFO", "MediaEncoder"};
    }

    if (job.startTimeSeconds > 0.01) {
        const double seekSec = std::max(0.0, job.startTimeSeconds - 0.05);
        const std::int64_t seekTarget = static_cast<std::int64_t>(seekSec / av_q2d(audioInTimeBase_));
        av_seek_frame(inFmt.get(), aIdx, seekTarget, AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(decCtx.get());
    }

    audioInFmtCtx_ = std::move(inFmt);
    audioDecCtx_ = std::move(decCtx);
    audioEncCtx_ = std::move(encCtx);
    audioOutStream_ = outStream;
    swrCtx_ = std::move(swr);
    audioFifo_ = std::move(fifo);
    audioDecFrame_.reset(av_frame_alloc());
    audioEncFrame_.reset(av_frame_alloc());
    audioInPacket_.reset(av_packet_alloc());
    audioOutPacket_.reset(av_packet_alloc());
    hasAudio_ = (audioDecFrame_ && audioEncFrame_ && audioInPacket_ && audioOutPacket_);
    if (hasAudio_) {
        PRISM_LOG_INFO(
            "export",
            "Preserving audio via {} transcode ({} Hz, {} ch)",
            audioEnc->name,
            audioEncCtx_->sample_rate,
            audioEncCtx_->ch_layout.nb_channels
        );
    }
    return utils::Result<void>::ok();
}

utils::Result<void> MediaEncoder::pumpAudioUpTo(double targetSeconds, bool flush) {
    if (!hasAudio_) {
        return utils::Result<void>::ok();
    }
    if (audioStreamCopy_) {
        return pumpAudioCopyUpTo(targetSeconds, flush);
    }
    return pumpAudioTranscodeUpTo(targetSeconds, flush);
}

utils::Result<void> MediaEncoder::pumpAudioCopyUpTo(double targetSeconds, bool flush) {
    const double inTimeBaseSec = av_q2d(audioInTimeBase_);
    const double limitSec = flush ? audioMaxDurationSeconds_ : std::min(targetSeconds, audioMaxDurationSeconds_);

    while (!audioDecodingEof_ && audioCursorSeconds_ <= limitSec) {
        const int readRet = av_read_frame(audioInFmtCtx_.get(), audioInPacket_.get());
        if (readRet == AVERROR_EOF) {
            audioDecodingEof_ = true;
            break;
        }
        if (readRet < 0) {
            audioDecodingEof_ = true;
            break;
        }

        if (audioInPacket_->stream_index != audioInStreamIndex_) {
            av_packet_unref(audioInPacket_.get());
            continue;
        }

        const std::int64_t rawTs = (audioInPacket_->pts != AV_NOPTS_VALUE)
            ? audioInPacket_->pts
            : audioInPacket_->dts;
        if (rawTs == AV_NOPTS_VALUE) {
            av_packet_unref(audioInPacket_.get());
            continue;
        }

        const double pktPtsSec = static_cast<double>(rawTs) * inTimeBaseSec;
        const double pktDurSec = (audioInPacket_->duration > 0)
            ? static_cast<double>(audioInPacket_->duration) * inTimeBaseSec
            : 0.021333;

        if (pktPtsSec + pktDurSec <= job_.startTimeSeconds + 1e-4) {
            av_packet_unref(audioInPacket_.get());
            continue;
        }

        if (!audioCopyAnchored_) {
            audioCopyAnchorSec_ = (pktPtsSec < job_.startTimeSeconds) ? pktPtsSec : job_.startTimeSeconds;
            audioCopyAnchored_ = true;
        }

        if ((pktPtsSec - job_.startTimeSeconds) >= audioMaxDurationSeconds_ - 1e-4) {
            av_packet_unref(audioInPacket_.get());
            audioDecodingEof_ = true;
            break;
        }

        const std::int64_t shiftedPts = std::max<std::int64_t>(
            0,
            static_cast<std::int64_t>(std::llround((pktPtsSec - audioCopyAnchorSec_) / inTimeBaseSec))
        );
        audioInPacket_->pts = shiftedPts;
        audioInPacket_->dts = shiftedPts;
        audioInPacket_->pos = -1;
        av_packet_rescale_ts(audioInPacket_.get(), audioInTimeBase_, audioOutStream_->time_base);

        if (audioCopyLastDts_ != AV_NOPTS_VALUE && audioInPacket_->dts <= audioCopyLastDts_) {
            audioInPacket_->dts = audioCopyLastDts_ + 1;
        }
        if (audioInPacket_->pts < audioInPacket_->dts) {
            audioInPacket_->pts = audioInPacket_->dts;
        }
        audioCopyLastDts_ = audioInPacket_->dts;
        audioInPacket_->stream_index = audioOutStream_->index;

        audioCursorSeconds_ = (pktPtsSec - audioCopyAnchorSec_) + pktDurSec;

        const int writeRet = av_interleaved_write_frame(outFmtCtx_.get(), audioInPacket_.get());
        av_packet_unref(audioInPacket_.get());
        if (writeRet < 0) {
            return utils::Error{
                .code = utils::ErrorCode::ExportError,
                .message = "Audio stream copy write failed: " + video::formatFFmpegError(writeRet),
                .context = "MediaEncoder::pumpAudioCopyUpTo"
            };
        }
    }

    return utils::Result<void>::ok();
}

utils::Result<void> MediaEncoder::pumpAudioTranscodeUpTo(double targetSeconds, bool flush) {
    const int frameSize = audioEncCtx_->frame_size > 0 ? audioEncCtx_->frame_size : 1024;
    const int sampleRate = std::max(1, audioEncCtx_->sample_rate);
    const double inTimeBase = av_q2d(audioInTimeBase_);
    const std::int64_t targetEndSamples = (audioMaxDurationSeconds_ < 1e8)
        ? static_cast<std::int64_t>(std::llround(audioMaxDurationSeconds_ * static_cast<double>(sampleRate)))
        : std::numeric_limits<std::int64_t>::max();
    const double effectiveTarget = flush ? audioMaxDurationSeconds_ : std::min(targetSeconds, audioMaxDurationSeconds_);

    auto appendSilenceToFifo = [&](int count) {
        if (count <= 0) {
            return;
        }
        uint8_t** silentData = nullptr;
        int silentLinesize = 0;
        if (av_samples_alloc_array_and_samples(
                &silentData,
                &silentLinesize,
                audioEncCtx_->ch_layout.nb_channels,
                count,
                audioEncCtx_->sample_fmt,
                0
            ) >= 0) {
            av_samples_set_silence(silentData, 0, count, audioEncCtx_->ch_layout.nb_channels, audioEncCtx_->sample_fmt);
            if (av_audio_fifo_realloc(audioFifo_.get(), av_audio_fifo_size(audioFifo_.get()) + count) >= 0) {
                av_audio_fifo_write(audioFifo_.get(), reinterpret_cast<void**>(silentData), count);
            }
            av_freep(&silentData[0]);
            av_freep(&silentData);
        }
    };

    while (!audioDecodingEof_ && audioCursorSeconds_ <= effectiveTarget && audioNextPts_ < targetEndSamples) {
        while (av_audio_fifo_size(audioFifo_.get()) < frameSize && !audioDecodingEof_) {
            const int recvRet = avcodec_receive_frame(audioDecCtx_.get(), audioDecFrame_.get());
            if (recvRet == 0) {
                double framePtsSec = 0.0;
                if (audioDecFrame_->best_effort_timestamp != AV_NOPTS_VALUE) {
                    framePtsSec = static_cast<double>(audioDecFrame_->best_effort_timestamp) * inTimeBase;
                }
                const double frameDur = static_cast<double>(audioDecFrame_->nb_samples) /
                    static_cast<double>(std::max(1, audioDecCtx_->sample_rate));

                if (framePtsSec + frameDur <= job_.startTimeSeconds + 1e-4) {
                    av_frame_unref(audioDecFrame_.get());
                    continue;
                }

                if ((framePtsSec - job_.startTimeSeconds) >= audioMaxDurationSeconds_ + 0.05) {
                    av_frame_unref(audioDecFrame_.get());
                    audioDecodingEof_ = true;
                    break;
                }

                const int outSamplesMax = swr_get_out_samples(swrCtx_.get(), audioDecFrame_->nb_samples);
                uint8_t** convertedData = nullptr;
                int convertedLinesize = 0;
                if (av_samples_alloc_array_and_samples(
                        &convertedData,
                        &convertedLinesize,
                        audioEncCtx_->ch_layout.nb_channels,
                        outSamplesMax,
                        audioEncCtx_->sample_fmt,
                        0
                    ) >= 0) {
                    const int convertedCount = swr_convert(
                        swrCtx_.get(),
                        convertedData,
                        outSamplesMax,
                        const_cast<const uint8_t**>(audioDecFrame_->extended_data),
                        audioDecFrame_->nb_samples
                    );
                    if (convertedCount > 0) {
                        int leadTrim = 0;
                        if (!firstAudioFrameAligned_) {
                            firstAudioFrameAligned_ = true;
                            const double offsetSec = framePtsSec - job_.startTimeSeconds;
                            if (offsetSec > 0.005) {
                                const int silenceSamples = static_cast<int>(
                                    std::llround(std::min(offsetSec, 30.0) * static_cast<double>(sampleRate))
                                );
                                appendSilenceToFifo(silenceSamples);
                            } else if (offsetSec < -0.002) {
                                leadTrim = std::min(
                                    convertedCount,
                                    static_cast<int>(std::llround((-offsetSec) * static_cast<double>(sampleRate)))
                                );
                            }
                        }

                        if (av_audio_fifo_realloc(audioFifo_.get(), av_audio_fifo_size(audioFifo_.get()) + convertedCount) >= 0) {
                            av_audio_fifo_write(audioFifo_.get(), reinterpret_cast<void**>(convertedData), convertedCount);
                            if (leadTrim > 0) {
                                av_audio_fifo_drain(audioFifo_.get(), leadTrim);
                            }
                        }
                    }
                    av_freep(&convertedData[0]);
                    av_freep(&convertedData);
                }
                av_frame_unref(audioDecFrame_.get());
                continue;
            }

            if (recvRet == AVERROR_EOF) {
                const int delayed = swr_get_out_samples(swrCtx_.get(), 0);
                if (delayed > 0) {
                    uint8_t** tailData = nullptr;
                    int tailLinesize = 0;
                    if (av_samples_alloc_array_and_samples(
                            &tailData,
                            &tailLinesize,
                            audioEncCtx_->ch_layout.nb_channels,
                            delayed,
                            audioEncCtx_->sample_fmt,
                            0
                        ) >= 0) {
                        const int flushedCount = swr_convert(swrCtx_.get(), tailData, delayed, nullptr, 0);
                        if (flushedCount > 0 &&
                            av_audio_fifo_realloc(audioFifo_.get(), av_audio_fifo_size(audioFifo_.get()) + flushedCount) >= 0) {
                            av_audio_fifo_write(audioFifo_.get(), reinterpret_cast<void**>(tailData), flushedCount);
                        }
                        av_freep(&tailData[0]);
                        av_freep(&tailData);
                    }
                }
                audioDecodingEof_ = true;
                break;
            }
            if (recvRet != AVERROR(EAGAIN)) {
                audioDecodingEof_ = true;
                break;
            }

            const int readRet = av_read_frame(audioInFmtCtx_.get(), audioInPacket_.get());
            if (readRet == AVERROR_EOF) {
                avcodec_send_packet(audioDecCtx_.get(), nullptr);
                continue;
            }
            if (readRet < 0) {
                audioDecodingEof_ = true;
                break;
            }
            if (audioInPacket_->stream_index == audioInStreamIndex_) {
                avcodec_send_packet(audioDecCtx_.get(), audioInPacket_.get());
            }
            av_packet_unref(audioInPacket_.get());
        }

        while (av_audio_fifo_size(audioFifo_.get()) >= frameSize && audioNextPts_ < targetEndSamples) {
            const std::int64_t remainingAllowed = targetEndSamples - audioNextPts_;
            if (remainingAllowed < frameSize) {
                break;  // Remainder handled cleanly on final flush with end trim
            }
            audioEncFrame_->nb_samples = frameSize;
            av_channel_layout_copy(&audioEncFrame_->ch_layout, &audioEncCtx_->ch_layout);
            audioEncFrame_->format = audioEncCtx_->sample_fmt;
            audioEncFrame_->sample_rate = sampleRate;
            if (av_frame_get_buffer(audioEncFrame_.get(), 0) < 0) {
                break;
            }
            if (av_audio_fifo_read(audioFifo_.get(), reinterpret_cast<void**>(audioEncFrame_->data), frameSize) < frameSize) {
                av_frame_unref(audioEncFrame_.get());
                break;
            }

            audioEncFrame_->pts = audioNextPts_;
            audioNextPts_ += frameSize;
            audioCursorSeconds_ = static_cast<double>(audioNextPts_) / static_cast<double>(sampleRate);

            if (avcodec_send_frame(audioEncCtx_.get(), audioEncFrame_.get()) >= 0) {
                auto drainRes = drainEncoderPackets(audioEncCtx_.get(), audioOutStream_, audioOutPacket_.get());
                if (!drainRes) {
                    av_frame_unref(audioEncFrame_.get());
                    return drainRes;
                }
            }
            av_frame_unref(audioEncFrame_.get());
        }

        if (av_audio_fifo_size(audioFifo_.get()) < frameSize && audioDecodingEof_) {
            break;
        }
        if (targetEndSamples - audioNextPts_ < frameSize) {
            break;
        }
    }

    if (flush) {
        const std::int64_t budget = std::max<std::int64_t>(0, targetEndSamples - audioNextPts_);
        const int fifoAvail = av_audio_fifo_size(audioFifo_.get());
        const int toWrite = static_cast<int>(std::min<std::int64_t>(fifoAvail, budget));
        if (toWrite > 0) {
            const bool supportsSmallLast =
                (audioEncCtx_->codec->capabilities & (AV_CODEC_CAP_VARIABLE_FRAME_SIZE | AV_CODEC_CAP_SMALL_LAST_FRAME)) != 0;
            const int frameSamples = supportsSmallLast ? toWrite : frameSize;
            audioEncFrame_->nb_samples = frameSamples;
            av_channel_layout_copy(&audioEncFrame_->ch_layout, &audioEncCtx_->ch_layout);
            audioEncFrame_->format = audioEncCtx_->sample_fmt;
            audioEncFrame_->sample_rate = sampleRate;
            if (av_frame_get_buffer(audioEncFrame_.get(), 0) >= 0) {
                av_samples_set_silence(
                    audioEncFrame_->data,
                    0,
                    frameSamples,
                    audioEncCtx_->ch_layout.nb_channels,
                    audioEncCtx_->sample_fmt
                );
                av_audio_fifo_read(audioFifo_.get(), reinterpret_cast<void**>(audioEncFrame_->data), toWrite);
                audioEncFrame_->pts = audioNextPts_;
                audioNextPts_ += frameSamples;
                if (avcodec_send_frame(audioEncCtx_.get(), audioEncFrame_.get()) >= 0) {
                    (void)drainEncoderPackets(audioEncCtx_.get(), audioOutStream_, audioOutPacket_.get());
                }
                av_frame_unref(audioEncFrame_.get());
            }
        }
        avcodec_send_frame(audioEncCtx_.get(), nullptr);
        (void)drainEncoderPackets(audioEncCtx_.get(), audioOutStream_, audioOutPacket_.get());
    }

    return utils::Result<void>::ok();
}

utils::Result<void> MediaEncoder::openGifMuxer(const ExportJobConfig& job) {
    const std::string outStr = primaryOutputPath_.string();
    AVFormatContext* rawOut = nullptr;
    if (avformat_alloc_output_context2(&rawOut, nullptr, "gif", outStr.c_str()) < 0 || rawOut == nullptr) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to allocate GIF output context",
            .context = "MediaEncoder::openGifMuxer"
        };
    }
    outFmtCtx_.reset(rawOut);

    const AVCodec* gifCodec = avcodec_find_encoder(AV_CODEC_ID_GIF);
    if (gifCodec == nullptr) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "FFmpeg GIF encoder is not available",
            .context = "MediaEncoder::openGifMuxer"
        };
    }

    videoOutStream_ = avformat_new_stream(outFmtCtx_.get(), nullptr);
    videoEncCtx_.reset(avcodec_alloc_context3(gifCodec));
    if (!videoOutStream_ || !videoEncCtx_) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to allocate GIF stream/encoder",
            .context = "MediaEncoder::openGifMuxer"
        };
    }

    const int fpsNum = std::max(1, static_cast<int>(std::lround(job.fps)));
    videoTimeBase_ = AVRational{1, 100};  // GIF container natively uses 1/100s centiseconds

    videoEncCtx_->width = encWidth_;
    videoEncCtx_->height = encHeight_;
    videoEncCtx_->pix_fmt = AV_PIX_FMT_PAL8;
    videoEncCtx_->time_base = AVRational{1, fpsNum};
    videoEncCtx_->framerate = AVRational{fpsNum, 1};

    if (avcodec_open2(videoEncCtx_.get(), gifCodec, nullptr) < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to open GIF encoder",
            .context = "MediaEncoder::openGifMuxer"
        };
    }

    avcodec_parameters_from_context(videoOutStream_->codecpar, videoEncCtx_.get());
    videoOutStream_->time_base = videoTimeBase_;

    if (avio_open(&outFmtCtx_->pb, outStr.c_str(), AVIO_FLAG_WRITE) < 0) {
        return utils::Error{
            .code = utils::ErrorCode::IoError,
            .message = "Unable to open GIF output file: " + outStr,
            .context = "MediaEncoder::openGifMuxer"
        };
    }
    createdFiles_.push_back(primaryOutputPath_);

    if (avformat_write_header(outFmtCtx_.get(), nullptr) < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to write GIF header",
            .context = "MediaEncoder::openGifMuxer"
        };
    }

    encVideoFrame_.reset(av_frame_alloc());
    encPacket_.reset(av_packet_alloc());
    if (!encVideoFrame_ || !encPacket_) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to allocate GIF frame/packet",
            .context = "MediaEncoder::openGifMuxer"
        };
    }
    encVideoFrame_->format = AV_PIX_FMT_PAL8;
    encVideoFrame_->width = encWidth_;
    encVideoFrame_->height = encHeight_;
    if (av_frame_get_buffer(encVideoFrame_.get(), 0) < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to allocate GIF PAL8 buffer",
            .context = "MediaEncoder::openGifMuxer"
        };
    }

    return utils::Result<void>::ok();
}

utils::Result<void> MediaEncoder::openPngEncoder(const ExportJobConfig& job) {
    (void)job;
    const AVCodec* pngCodec = avcodec_find_encoder(AV_CODEC_ID_PNG);
    if (pngCodec == nullptr) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "FFmpeg PNG encoder is not available",
            .context = "MediaEncoder::openPngEncoder"
        };
    }

    pngEncCtx_.reset(avcodec_alloc_context3(pngCodec));
    if (!pngEncCtx_) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to allocate PNG encoder context",
            .context = "MediaEncoder::openPngEncoder"
        };
    }

    pngEncCtx_->width = encWidth_;
    pngEncCtx_->height = encHeight_;
    pngEncCtx_->pix_fmt = AV_PIX_FMT_RGBA;
    pngEncCtx_->time_base = AVRational{1, 1};
    // Map quality [10..100] -> compression_level [9..3] (PNG is lossless, higher quality = faster/standard level)
    pngEncCtx_->compression_level = 6;

    if (avcodec_open2(pngEncCtx_.get(), pngCodec, nullptr) < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to open PNG encoder",
            .context = "MediaEncoder::openPngEncoder"
        };
    }

    pngFrame_.reset(av_frame_alloc());
    pngPacket_.reset(av_packet_alloc());
    if (!pngFrame_ || !pngPacket_) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to allocate PNG frame/packet",
            .context = "MediaEncoder::openPngEncoder"
        };
    }
    pngFrame_->format = AV_PIX_FMT_RGBA;
    pngFrame_->width = encWidth_;
    pngFrame_->height = encHeight_;
    if (av_frame_get_buffer(pngFrame_.get(), 0) < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to allocate PNG buffer",
            .context = "MediaEncoder::openPngEncoder"
        };
    }

    return utils::Result<void>::ok();
}

utils::Result<void> MediaEncoder::writeVideoFrame(const core::VideoFrame& rgbaFrame) {
    if (!active_) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "MediaEncoder is not active",
            .context = "MediaEncoder::writeVideoFrame"
        };
    }
    if (rgbaFrame.empty() || rgbaFrame.format != core::PixelFormat::RGBA8) {
        return utils::Error{
            .code = utils::ErrorCode::InvalidArgument,
            .message = "Expected non-empty RGBA8 frame",
            .context = "MediaEncoder::writeVideoFrame"
        };
    }

    if (job_.format == ExportFormat::MP4 || job_.format == ExportFormat::WebM) {
        return writeVideoContainerFrame(rgbaFrame);
    }
    if (job_.format == ExportFormat::GIF) {
        return writeGifFrame(rgbaFrame);
    }
    if (job_.format == ExportFormat::PNG) {
        return writePngFrame(rgbaFrame, primaryOutputPath_);
    }

    char nameBuf[64]{};
    const std::string safeBase = job_.baseFileName.empty() ? "prism_frame" : job_.baseFileName;
    std::snprintf(nameBuf, sizeof(nameBuf), "%s_%06llu.png", safeBase.c_str(), static_cast<unsigned long long>(videoFrameIndex_ + 1));
    return writePngFrame(rgbaFrame, primaryOutputPath_ / nameBuf);
}

utils::Result<void> MediaEncoder::writeVideoContainerFrame(const core::VideoFrame& rgbaFrame) {
    if (av_frame_make_writable(encVideoFrame_.get()) < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Video encoding frame is not writable",
            .context = "MediaEncoder::writeVideoContainerFrame"
        };
    }

    swsToEnc_.reset(sws_getCachedContext(
        swsToEnc_.release(),
        rgbaFrame.width,
        rgbaFrame.height,
        AV_PIX_FMT_RGBA,
        encWidth_,
        encHeight_,
        videoEncCtx_->pix_fmt,
        SWS_BICUBIC,
        nullptr,
        nullptr,
        nullptr
    ));
    if (!swsToEnc_) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Failed to create RGBA -> YUV420P converter",
            .context = "MediaEncoder::writeVideoContainerFrame"
        };
    }

    const uint8_t* srcSlice[4] = {rgbaFrame.pixels.data(), nullptr, nullptr, nullptr};
    int srcStride[4] = {rgbaFrame.width * 4, 0, 0, 0};
    sws_scale(
        swsToEnc_.get(),
        srcSlice,
        srcStride,
        0,
        rgbaFrame.height,
        encVideoFrame_->data,
        encVideoFrame_->linesize
    );

    encVideoFrame_->pts = static_cast<std::int64_t>(videoFrameIndex_);
    const double videoPtsSec = static_cast<double>(videoFrameIndex_) * av_q2d(videoEncCtx_->time_base);
    ++videoFrameIndex_;

    const int sendRet = avcodec_send_frame(videoEncCtx_.get(), encVideoFrame_.get());
    if (sendRet < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "Video encode error: " + video::formatFFmpegError(sendRet),
            .context = "MediaEncoder::writeVideoContainerFrame"
        };
    }

    if (auto drainRes = drainEncoderPackets(videoEncCtx_.get(), videoOutStream_, encPacket_.get()); !drainRes) {
        return drainRes;
    }

    if (hasAudio_) {
        if (auto audioRes = pumpAudioUpTo(videoPtsSec + 0.05, false); !audioRes) {
            return audioRes;
        }
    }

    return utils::Result<void>::ok();
}

utils::Result<void> MediaEncoder::writeGifFrame(const core::VideoFrame& rgbaFrame) {
    if (av_frame_make_writable(encVideoFrame_.get()) < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "GIF frame is not writable",
            .context = "MediaEncoder::writeGifFrame"
        };
    }

    if (rgbaFrame.width != encWidth_ || rgbaFrame.height != encHeight_) {
        return utils::Error{
            .code = utils::ErrorCode::InvalidArgument,
            .message = "GIF frame dimensions mismatch",
            .context = "MediaEncoder::writeGifFrame"
        };
    }

    quantizeRgbaToPal8(
        rgbaFrame,
        encWidth_,
        encHeight_,
        encVideoFrame_->data[0],
        encVideoFrame_->linesize[0],
        reinterpret_cast<uint32_t*>(encVideoFrame_->data[1])
    );

    encVideoFrame_->pts = static_cast<std::int64_t>(videoFrameIndex_);
    ++videoFrameIndex_;

    const int sendRet = avcodec_send_frame(videoEncCtx_.get(), encVideoFrame_.get());
    if (sendRet < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "GIF encode error: " + video::formatFFmpegError(sendRet),
            .context = "MediaEncoder::writeGifFrame"
        };
    }

    return drainEncoderPackets(videoEncCtx_.get(), videoOutStream_, encPacket_.get());
}

utils::Result<void> MediaEncoder::writePngFrame(
    const core::VideoFrame& rgbaFrame,
    const std::filesystem::path& filePath
) {
    if (av_frame_make_writable(pngFrame_.get()) < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "PNG frame is not writable",
            .context = "MediaEncoder::writePngFrame"
        };
    }

    const int copyW = std::min(rgbaFrame.width, encWidth_);
    const int copyH = std::min(rgbaFrame.height, encHeight_);
    const std::size_t rowBytes = static_cast<std::size_t>(copyW) * 4u;
    for (int y = 0; y < copyH; ++y) {
        const std::uint8_t* srcRow = rgbaFrame.pixels.data() +
            static_cast<std::size_t>(y) * static_cast<std::size_t>(rgbaFrame.width) * 4u;
        std::uint8_t* dstRow = pngFrame_->data[0] + static_cast<std::size_t>(y) * static_cast<std::size_t>(pngFrame_->linesize[0]);
        std::memcpy(dstRow, srcRow, rowBytes);
    }
    pngFrame_->pts = static_cast<std::int64_t>(videoFrameIndex_);
    ++videoFrameIndex_;

    const int sendRet = avcodec_send_frame(pngEncCtx_.get(), pngFrame_.get());
    if (sendRet < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "PNG encode error: " + video::formatFFmpegError(sendRet),
            .context = "MediaEncoder::writePngFrame"
        };
    }

    const int recvRet = avcodec_receive_packet(pngEncCtx_.get(), pngPacket_.get());
    if (recvRet < 0) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "PNG receive error: " + video::formatFFmpegError(recvRet),
            .context = "MediaEncoder::writePngFrame"
        };
    }

    std::ofstream out(filePath, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        av_packet_unref(pngPacket_.get());
        return utils::Error{
            .code = utils::ErrorCode::IoError,
            .message = "Unable to open PNG file for writing: " + filePath.string(),
            .context = "MediaEncoder::writePngFrame"
        };
    }
    out.write(reinterpret_cast<const char*>(pngPacket_->data), static_cast<std::streamsize>(pngPacket_->size));
    const bool ok = out.good();
    av_packet_unref(pngPacket_.get());

    if (!ok) {
        return utils::Error{
            .code = utils::ErrorCode::IoError,
            .message = "Failed while writing PNG file: " + filePath.string(),
            .context = "MediaEncoder::writePngFrame"
        };
    }

    createdFiles_.push_back(filePath);
    return utils::Result<void>::ok();
}

utils::Result<void> MediaEncoder::drainEncoderPackets(
    AVCodecContext* encCtx,
    AVStream* outStream,
    AVPacket* pkt
) {
    while (true) {
        const int recvRet = avcodec_receive_packet(encCtx, pkt);
        if (recvRet == AVERROR(EAGAIN) || recvRet == AVERROR_EOF) {
            return utils::Result<void>::ok();
        }
        if (recvRet < 0) {
            return utils::Error{
                .code = utils::ErrorCode::ExportError,
                .message = "Encoder receive failed: " + video::formatFFmpegError(recvRet),
                .context = "MediaEncoder::drainEncoderPackets"
            };
        }

        av_packet_rescale_ts(pkt, encCtx->time_base, outStream->time_base);
        pkt->stream_index = outStream->index;

        const int writeRet = av_interleaved_write_frame(outFmtCtx_.get(), pkt);
        av_packet_unref(pkt);
        if (writeRet < 0) {
            return utils::Error{
                .code = utils::ErrorCode::ExportError,
                .message = "Muxer write failed: " + video::formatFFmpegError(writeRet),
                .context = "MediaEncoder::drainEncoderPackets"
            };
        }
    }
}

utils::Result<void> MediaEncoder::finish() {
    if (!active_) {
        return utils::Result<void>::ok();
    }

    if (job_.format == ExportFormat::MP4 || job_.format == ExportFormat::WebM || job_.format == ExportFormat::GIF) {
        avcodec_send_frame(videoEncCtx_.get(), nullptr);
        if (auto res = drainEncoderPackets(videoEncCtx_.get(), videoOutStream_, encPacket_.get()); !res) {
            abortAndCleanup();
            return res;
        }
        if (hasAudio_) {
            const double actualVideoDur = (videoEncCtx_ != nullptr && videoFrameIndex_ > 0)
                ? static_cast<double>(videoFrameIndex_) * av_q2d(videoEncCtx_->time_base)
                : audioMaxDurationSeconds_;
            audioMaxDurationSeconds_ = std::min(audioMaxDurationSeconds_, actualVideoDur);
            if (auto aRes = pumpAudioUpTo(audioMaxDurationSeconds_, true); !aRes) {
                abortAndCleanup();
                return aRes;
            }
        }
        if (av_write_trailer(outFmtCtx_.get()) < 0) {
            abortAndCleanup();
            return utils::Error{
                .code = utils::ErrorCode::ExportError,
                .message = "Failed to finalize container trailer",
                .context = "MediaEncoder::finish"
            };
        }
    }

    finalized_ = true;
    active_ = false;
    closeAllHandles();
    PRISM_LOG_INFO("export", "Export finished: '{}' ({} frames)", primaryOutputPath_.string(), videoFrameIndex_);
    return utils::Result<void>::ok();
}

void MediaEncoder::abortAndCleanup() noexcept {
    closeAllHandles();
    std::error_code ec;
    for (const auto& f : createdFiles_) {
        std::filesystem::remove(f, ec);
    }
    if (job_.format == ExportFormat::PngSequence && !primaryOutputPath_.empty()) {
        std::filesystem::remove_all(primaryOutputPath_, ec);
    }
    createdFiles_.clear();
    active_ = false;
    finalized_ = false;
}

void MediaEncoder::closeAllHandles() noexcept {
    audioOutPacket_.reset();
    audioInPacket_.reset();
    audioEncFrame_.reset();
    audioDecFrame_.reset();
    audioFifo_.reset();
    swrCtx_.reset();
    audioEncCtx_.reset();
    audioDecCtx_.reset();
    audioInFmtCtx_.reset();
    audioOutStream_ = nullptr;
    hasAudio_ = false;
    audioStreamCopy_ = false;
    audioCopyAnchored_ = false;
    firstAudioFrameAligned_ = false;
    audioCopyLastDts_ = AV_NOPTS_VALUE;

    pngPacket_.reset();
    pngFrame_.reset();
    pngEncCtx_.reset();

    swsToEnc_.reset();
    encPacket_.reset();
    encVideoFrame_.reset();
    videoEncCtx_.reset();
    videoOutStream_ = nullptr;
    outFmtCtx_.reset();
}

}  // namespace prism::export_io
