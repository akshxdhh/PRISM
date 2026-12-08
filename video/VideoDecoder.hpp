#pragma once

#include "core/AppState.hpp"
#include "core/FrameData.hpp"
#include "utils/Error.hpp"
#include "video/FFmpegRAII.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace prism::video {

class VideoDecoder {
public:
    VideoDecoder() = default;
    ~VideoDecoder() = default;

    VideoDecoder(const VideoDecoder&) = delete;
    VideoDecoder& operator=(const VideoDecoder&) = delete;
    VideoDecoder(VideoDecoder&&) noexcept = default;
    VideoDecoder& operator=(VideoDecoder&&) noexcept = default;

    [[nodiscard]] static std::string ffmpegVersionString();
    [[nodiscard]] static utils::Result<core::VideoMediaInfo> probe(const std::filesystem::path& filePath);

    [[nodiscard]] utils::Result<core::VideoMediaInfo> open(const std::filesystem::path& filePath);
    void close() noexcept;

    [[nodiscard]] bool isOpen() const noexcept {
        return formatCtx_ != nullptr && codecCtx_ != nullptr && videoStreamIndex_ >= 0;
    }

    [[nodiscard]] const core::VideoMediaInfo& mediaInfo() const noexcept {
        return mediaInfo_;
    }

    [[nodiscard]] utils::Result<bool> decodeNextFrame(core::VideoFrame& outFrame);
    [[nodiscard]] utils::Result<void> seekToSeconds(double seconds);
    [[nodiscard]] utils::Result<bool> seekAndDecodeFrame(double targetSeconds, core::VideoFrame& outFrame);
    [[nodiscard]] double lastDecodeTimeMs() const noexcept { return lastDecodeTimeMs_; }

private:
    bool convertFrameToRGBA(const AVFrame* srcFrame, core::VideoFrame& dstFrame);

    AVFormatContextPtr formatCtx_;
    AVCodecContextPtr codecCtx_;
    AVFramePtr decodedFrame_;
    AVPacketPtr packet_;
    SwsContextPtr swsCtx_;

    int videoStreamIndex_ = -1;
    bool flushing_ = false;
    double lastValidPtsSeconds_ = -1.0;
    double lastDecodeTimeMs_ = 0.0;
    std::uint64_t frameCounter_ = 0;
    core::VideoMediaInfo mediaInfo_{};
};

}  // namespace prism::video
