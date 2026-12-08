#pragma once

#include "core/FrameData.hpp"
#include "export/ExportTypes.hpp"
#include "utils/Error.hpp"
#include "video/FFmpegRAII.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace prism::export_io {

class MediaEncoder {
public:
    MediaEncoder() = default;
    ~MediaEncoder();

    MediaEncoder(const MediaEncoder&) = delete;
    MediaEncoder& operator=(const MediaEncoder&) = delete;

    [[nodiscard]] utils::Result<void> begin(const ExportJobConfig& job);
    [[nodiscard]] utils::Result<void> writeVideoFrame(const core::VideoFrame& rgbaFrame);
    [[nodiscard]] utils::Result<void> finish();
    void abortAndCleanup() noexcept;

    [[nodiscard]] std::string primaryOutputPath() const { return primaryOutputPath_.string(); }
    [[nodiscard]] std::uint64_t writtenVideoFrames() const noexcept { return videoFrameIndex_; }

private:
    [[nodiscard]] utils::Result<void> openContainerVideoAndAudio(const ExportJobConfig& job);
    [[nodiscard]] utils::Result<void> openGifMuxer(const ExportJobConfig& job);
    [[nodiscard]] utils::Result<void> openPngEncoder(const ExportJobConfig& job);

    [[nodiscard]] utils::Result<void> tryInitAudioSync(const ExportJobConfig& job);
    [[nodiscard]] utils::Result<void> pumpAudioUpTo(double targetSeconds, bool flush);
    [[nodiscard]] utils::Result<void> pumpAudioCopyUpTo(double targetSeconds, bool flush);
    [[nodiscard]] utils::Result<void> pumpAudioTranscodeUpTo(double targetSeconds, bool flush);
    [[nodiscard]] utils::Result<void> drainEncoderPackets(
        AVCodecContext* encCtx,
        AVStream* outStream,
        AVPacket* pkt
    );

    [[nodiscard]] utils::Result<void> writeVideoContainerFrame(const core::VideoFrame& rgbaFrame);
    [[nodiscard]] utils::Result<void> writeGifFrame(const core::VideoFrame& rgbaFrame);
    [[nodiscard]] utils::Result<void> writePngFrame(const core::VideoFrame& rgbaFrame, const std::filesystem::path& filePath);

    void closeAllHandles() noexcept;

    ExportJobConfig job_{};
    bool active_ = false;
    bool finalized_ = false;
    std::filesystem::path primaryOutputPath_;
    std::vector<std::filesystem::path> createdFiles_;

    int encWidth_ = 0;
    int encHeight_ = 0;
    std::uint64_t videoFrameIndex_ = 0;
    AVRational videoTimeBase_{1, 30};

    // Muxer & Video Encoder
    video::AVFormatOutputContextPtr outFmtCtx_;
    video::AVCodecContextPtr videoEncCtx_;
    AVStream* videoOutStream_ = nullptr;
    video::AVFramePtr encVideoFrame_;
    video::AVPacketPtr encPacket_;
    video::SwsContextPtr swsToEnc_;

    // PNG-specific encoder
    video::AVCodecContextPtr pngEncCtx_;
    video::AVFramePtr pngFrame_;
    video::AVPacketPtr pngPacket_;

    // Audio Preservation & Sync
    bool hasAudio_ = false;
    bool audioStreamCopy_ = false;
    bool audioCopyAnchored_ = false;
    bool firstAudioFrameAligned_ = false;
    double audioCursorSeconds_ = 0.0;
    double audioMaxDurationSeconds_ = 0.0;
    double audioCopyAnchorSec_ = 0.0;
    std::int64_t audioNextPts_ = 0;
    std::int64_t audioCopyLastDts_ = AV_NOPTS_VALUE;
    int audioInStreamIndex_ = -1;
    AVRational audioInTimeBase_{1, 48000};
    bool audioDecodingEof_ = false;
    video::AVFormatContextPtr audioInFmtCtx_;
    video::AVCodecContextPtr audioDecCtx_;
    video::AVCodecContextPtr audioEncCtx_;
    AVStream* audioOutStream_ = nullptr;
    video::SwrContextPtr swrCtx_;
    video::AVAudioFifoPtr audioFifo_;
    video::AVFramePtr audioDecFrame_;
    video::AVFramePtr audioEncFrame_;
    video::AVPacketPtr audioInPacket_;
    video::AVPacketPtr audioOutPacket_;
};

}  // namespace prism::export_io
