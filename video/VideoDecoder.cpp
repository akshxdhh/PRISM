#include "video/VideoDecoder.hpp"

#include "utils/Log.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace prism::video {

std::string VideoDecoder::ffmpegVersionString() {
    const char* info = av_version_info();
    return info != nullptr ? std::string(info) : std::string("unknown");
}

utils::Result<core::VideoMediaInfo> VideoDecoder::probe(const std::filesystem::path& filePath) {
    VideoDecoder temp;
    return temp.open(filePath);
}

utils::Result<core::VideoMediaInfo> VideoDecoder::open(const std::filesystem::path& filePath) {
    close();

    std::error_code ec;
    if (!std::filesystem::exists(filePath, ec) || !std::filesystem::is_regular_file(filePath, ec)) {
        return utils::Error{
            .code = utils::ErrorCode::FileNotFound,
            .message = "Video file not found: " + filePath.string(),
            .context = "VideoDecoder::open"
        };
    }

    AVFormatContext* rawFormat = nullptr;
    const std::string utf8Path = filePath.string();
    int ret = avformat_open_input(&rawFormat, utf8Path.c_str(), nullptr, nullptr);
    if (ret < 0) {
        return utils::Error{
            .code = utils::ErrorCode::VideoOpenFailed,
            .message = "Unsupported or unreadable media (" + formatFFmpegError(ret) + ")",
            .context = "VideoDecoder::open"
        };
    }
    AVFormatContextPtr fmt(rawFormat);

    ret = avformat_find_stream_info(fmt.get(), nullptr);
    if (ret < 0) {
        return utils::Error{
            .code = utils::ErrorCode::VideoOpenFailed,
            .message = "Could not inspect media streams (" + formatFFmpegError(ret) + ")",
            .context = "VideoDecoder::open"
        };
    }

    const AVCodec* decoder = nullptr;
    const int streamIdx = av_find_best_stream(fmt.get(), AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
    if (streamIdx < 0 || decoder == nullptr) {
        return utils::Error{
            .code = utils::ErrorCode::VideoStreamNotFound,
            .message = "No supported video stream found in file",
            .context = "VideoDecoder::open"
        };
    }

    const AVStream* stream = fmt->streams[streamIdx];
    if (stream->codecpar->width <= 0 || stream->codecpar->height <= 0) {
        return utils::Error{
            .code = utils::ErrorCode::VideoCodecUnsupported,
            .message = "Video stream has invalid dimensions",
            .context = "VideoDecoder::open"
        };
    }

    AVCodecContextPtr codec(avcodec_alloc_context3(decoder));
    if (!codec) {
        return utils::Error{
            .code = utils::ErrorCode::VideoCodecUnsupported,
            .message = "Failed to allocate AVCodecContext",
            .context = "VideoDecoder::open"
        };
    }

    ret = avcodec_parameters_to_context(codec.get(), stream->codecpar);
    if (ret < 0) {
        return utils::Error{
            .code = utils::ErrorCode::VideoCodecUnsupported,
            .message = formatFFmpegError(ret),
            .context = "VideoDecoder::open"
        };
    }

    codec->thread_count = 0;  // Let FFmpeg auto-select worker threads (Ryzen 7)
    ret = avcodec_open2(codec.get(), decoder, nullptr);
    if (ret < 0) {
        return utils::Error{
            .code = utils::ErrorCode::VideoCodecUnsupported,
            .message = "Unsupported video codec (" + formatFFmpegError(ret) + ")",
            .context = "VideoDecoder::open"
        };
    }

    AVFramePtr frame(av_frame_alloc());
    AVPacketPtr pkt(av_packet_alloc());
    if (!frame || !pkt) {
        return utils::Error{
            .code = utils::ErrorCode::VideoDecodeError,
            .message = "Failed to allocate AVFrame or AVPacket",
            .context = "VideoDecoder::open"
        };
    }

    const AVRational avgRate = av_guess_frame_rate(fmt.get(), const_cast<AVStream*>(stream), nullptr);
    const AVRational rRate = stream->r_frame_rate;
    double fps = 0.0;
    if (avgRate.num > 0 && avgRate.den > 0) {
        fps = av_q2d(avgRate);
    } else if (rRate.num > 0 && rRate.den > 0) {
        fps = av_q2d(rRate);
    }

    bool isVfr = false;
    if (stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0 &&
        rRate.num > 0 && rRate.den > 0) {
        const double avgVal = av_q2d(stream->avg_frame_rate);
        const double rVal = av_q2d(rRate);
        if (rVal <= 240.0 && avgVal > 0.0 && std::abs(avgVal - rVal) / std::max(avgVal, rVal) > 0.10) {
            isVfr = true;
        }
    }

    double durationSec = 0.0;
    if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0) {
        durationSec = static_cast<double>(fmt->duration) / static_cast<double>(AV_TIME_BASE);
    } else if (stream->duration != AV_NOPTS_VALUE && stream->duration > 0 &&
               stream->time_base.num > 0 && stream->time_base.den > 0) {
        durationSec = static_cast<double>(stream->duration) * av_q2d(stream->time_base);
    }

    const char* pixFmtName = av_get_pix_fmt_name(codec->pix_fmt);
    const char* fmtName = (fmt->iformat != nullptr && fmt->iformat->name != nullptr)
        ? fmt->iformat->name
        : "unknown";

    core::VideoMediaInfo info;
    info.loaded = true;
    info.filePath = utf8Path;
    info.width = codec->width;
    info.height = codec->height;
    info.fps = fps;
    info.durationSeconds = durationSec;
    info.totalFramesEstimate = stream->nb_frames > 0
        ? stream->nb_frames
        : static_cast<std::int64_t>(durationSec * (fps > 0.0 ? fps : 30.0));
    info.isVariableFrameRate = isVfr;
    const int aIdx = av_find_best_stream(fmt.get(), AVMEDIA_TYPE_AUDIO, -1, streamIdx, nullptr, 0);
    info.hasAudio = (aIdx >= 0);
    if (aIdx >= 0) {
        const AVStream* aStream = fmt->streams[aIdx];
        if (aStream != nullptr && aStream->codecpar != nullptr) {
            const AVCodecDescriptor* aDesc = avcodec_descriptor_get(aStream->codecpar->codec_id);
            info.audioCodecName = (aDesc != nullptr && aDesc->name != nullptr) ? aDesc->name : "unknown";
            info.audioSampleRate = aStream->codecpar->sample_rate;
            info.audioChannels = aStream->codecpar->ch_layout.nb_channels;
        }
    }
    info.codecName = decoder->name != nullptr ? decoder->name : "unknown";
    info.codecLongName = decoder->long_name != nullptr ? decoder->long_name : info.codecName;
    info.containerFormat = fmtName;
    info.pixelFormatName = pixFmtName != nullptr ? pixFmtName : "unknown";

    formatCtx_ = std::move(fmt);
    codecCtx_ = std::move(codec);
    decodedFrame_ = std::move(frame);
    packet_ = std::move(pkt);
    swsCtx_.reset();
    videoStreamIndex_ = streamIdx;
    flushing_ = false;
    lastValidPtsSeconds_ = -1.0;
    frameCounter_ = 0;
    mediaInfo_ = info;

    PRISM_LOG_INFO(
        "video",
        "Opened '{}' ({}x{}, {:.2f} fps{}, codec={}, container={}, pix_fmt={})",
        info.filePath,
        info.width,
        info.height,
        info.fps,
        info.isVariableFrameRate ? " VFR" : "",
        info.codecName,
        info.containerFormat,
        info.pixelFormatName
    );
    return mediaInfo_;
}

void VideoDecoder::close() noexcept {
    swsCtx_.reset();
    packet_.reset();
    decodedFrame_.reset();
    codecCtx_.reset();
    formatCtx_.reset();
    videoStreamIndex_ = -1;
    flushing_ = false;
    lastValidPtsSeconds_ = -1.0;
    frameCounter_ = 0;
    mediaInfo_ = {};
}

utils::Result<bool> VideoDecoder::decodeNextFrame(core::VideoFrame& outFrame) {
    if (!isOpen()) {
        return utils::Error{
            .code = utils::ErrorCode::VideoDecodeError,
            .message = "Decoder is not open",
            .context = "VideoDecoder::decodeNextFrame"
        };
    }

    const auto decodeStart = std::chrono::steady_clock::now();
    const AVStream* stream = formatCtx_->streams[videoStreamIndex_];
    const double timeBaseSec = (stream->time_base.num > 0 && stream->time_base.den > 0)
        ? av_q2d(stream->time_base)
        : 0.0;
    const double nominalFrameDuration = mediaInfo_.fps > 0.1 ? (1.0 / mediaInfo_.fps) : (1.0 / 30.0);

    while (true) {
        const int recvRet = avcodec_receive_frame(codecCtx_.get(), decodedFrame_.get());
        if (recvRet == 0) {
            if (!convertFrameToRGBA(decodedFrame_.get(), outFrame)) {
                av_frame_unref(decodedFrame_.get());
                return utils::Error{
                    .code = utils::ErrorCode::VideoDecodeError,
                    .message = "Failed to convert decoded frame to RGBA8",
                    .context = "VideoDecoder::decodeNextFrame"
                };
            }

            std::int64_t rawPts = decodedFrame_->best_effort_timestamp;
            if (rawPts == AV_NOPTS_VALUE) {
                rawPts = decodedFrame_->pts;
            }
            if (rawPts == AV_NOPTS_VALUE) {
                rawPts = decodedFrame_->pkt_dts;
            }

            double ptsSec = 0.0;
            if (rawPts != AV_NOPTS_VALUE && timeBaseSec > 0.0) {
                ptsSec = std::max(0.0, static_cast<double>(rawPts) * timeBaseSec);
            } else if (lastValidPtsSeconds_ >= 0.0) {
                ptsSec = lastValidPtsSeconds_ + nominalFrameDuration;
            }

            double frameDurSec = nominalFrameDuration;
            if (decodedFrame_->duration > 0 && timeBaseSec > 0.0) {
                frameDurSec = static_cast<double>(decodedFrame_->duration) * timeBaseSec;
            }

            lastValidPtsSeconds_ = ptsSec;
            outFrame.ptsSeconds = ptsSec;
            outFrame.durationSeconds = frameDurSec;
            outFrame.frameIndex = frameCounter_++;

            av_frame_unref(decodedFrame_.get());
            lastDecodeTimeMs_ = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - decodeStart
            ).count();
            return true;
        }

        if (recvRet == AVERROR_EOF) {
            return false;
        }

        if (recvRet != AVERROR(EAGAIN)) {
            return utils::Error{
                .code = utils::ErrorCode::VideoDecodeError,
                .message = formatFFmpegError(recvRet),
                .context = "VideoDecoder::decodeNextFrame(avcodec_receive_frame)"
            };
        }

        if (flushing_) {
            return false;
        }

        const int readRet = av_read_frame(formatCtx_.get(), packet_.get());
        if (readRet == AVERROR_EOF) {
            avcodec_send_packet(codecCtx_.get(), nullptr);
            flushing_ = true;
            continue;
        }
        if (readRet < 0) {
            return utils::Error{
                .code = utils::ErrorCode::VideoDecodeError,
                .message = formatFFmpegError(readRet),
                .context = "VideoDecoder::decodeNextFrame(av_read_frame)"
            };
        }

        if (packet_->stream_index != videoStreamIndex_) {
            av_packet_unref(packet_.get());
            continue;
        }

        const int sendRet = avcodec_send_packet(codecCtx_.get(), packet_.get());
        av_packet_unref(packet_.get());
        if (sendRet < 0 && sendRet != AVERROR(EAGAIN)) {
            return utils::Error{
                .code = utils::ErrorCode::VideoDecodeError,
                .message = formatFFmpegError(sendRet),
                .context = "VideoDecoder::decodeNextFrame(avcodec_send_packet)"
            };
        }
    }
}

utils::Result<void> VideoDecoder::seekToSeconds(double seconds) {
    if (!isOpen()) {
        return utils::Error{
            .code = utils::ErrorCode::VideoDecodeError,
            .message = "Decoder is not open",
            .context = "VideoDecoder::seekToSeconds"
        };
    }

    const AVStream* stream = formatCtx_->streams[videoStreamIndex_];
    const double clampedSeconds = std::max(0.0, seconds);
    const std::int64_t targetPts = static_cast<std::int64_t>(clampedSeconds / av_q2d(stream->time_base));

    const int ret = av_seek_frame(formatCtx_.get(), videoStreamIndex_, targetPts, AVSEEK_FLAG_BACKWARD);
    if (ret < 0) {
        return utils::Error{
            .code = utils::ErrorCode::VideoDecodeError,
            .message = formatFFmpegError(ret),
            .context = "VideoDecoder::seekToSeconds"
        };
    }

    avcodec_flush_buffers(codecCtx_.get());
    flushing_ = false;
    lastValidPtsSeconds_ = -1.0;
    return utils::Result<void>::ok();
}

utils::Result<bool> VideoDecoder::seekAndDecodeFrame(double targetSeconds, core::VideoFrame& outFrame) {
    if (!isOpen()) {
        return utils::Error{
            .code = utils::ErrorCode::VideoDecodeError,
            .message = "Decoder is not open",
            .context = "VideoDecoder::seekAndDecodeFrame"
        };
    }

    const double clampedTarget = std::max(0.0, targetSeconds);
    if (auto seekRes = seekToSeconds(clampedTarget); !seekRes) {
        return seekRes.error();
    }

    const double fps = mediaInfo_.fps > 1.0 ? mediaInfo_.fps : 30.0;
    const double frameStep = 1.0 / fps;
    const double threshold = std::max(0.0, clampedTarget - frameStep * 0.5);

    core::VideoFrame candidate;
    bool gotAny = false;
    constexpr int kMaxSkipFrames = 2400;  // Supports long-duration videos with wide GOP intervals
    for (int i = 0; i < kMaxSkipFrames; ++i) {
        auto res = decodeNextFrame(candidate);
        if (!res) {
            return res.error();
        }
        if (!res.value()) {
            break;
        }
        gotAny = true;
        outFrame = std::move(candidate);
        if (outFrame.ptsSeconds >= threshold) {
            break;
        }
    }

    return gotAny;
}

bool VideoDecoder::convertFrameToRGBA(const AVFrame* srcFrame, core::VideoFrame& dstFrame) {
    if (srcFrame == nullptr || srcFrame->width <= 0 || srcFrame->height <= 0 || srcFrame->format < 0) {
        return false;
    }

    const int w = srcFrame->width;
    const int h = srcFrame->height;
    const auto srcFmt = static_cast<AVPixelFormat>(srcFrame->format);

    swsCtx_.reset(sws_getCachedContext(
        swsCtx_.release(),
        w,
        h,
        srcFmt,
        w,
        h,
        AV_PIX_FMT_RGBA,
        SWS_BILINEAR,
        nullptr,
        nullptr,
        nullptr
    ));
    if (!swsCtx_) {
        return false;
    }

    const std::size_t requiredBytes = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u;
    dstFrame.width = w;
    dstFrame.height = h;
    dstFrame.format = core::PixelFormat::RGBA8;
    if (dstFrame.pixels.size() != requiredBytes) {
        dstFrame.pixels.resize(requiredBytes);
    }

    uint8_t* dstSlice[4] = {dstFrame.pixels.data(), nullptr, nullptr, nullptr};
    int dstStride[4] = {w * 4, 0, 0, 0};

    const int scaledHeight = sws_scale(
        swsCtx_.get(),
        srcFrame->data,
        srcFrame->linesize,
        0,
        h,
        dstSlice,
        dstStride
    );
    return scaledHeight == h;
}

}  // namespace prism::video
