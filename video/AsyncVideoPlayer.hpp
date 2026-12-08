#pragma once

#include "core/AppState.hpp"
#include "core/FrameData.hpp"
#include "video/BoundedFrameQueue.hpp"
#include "video/VideoDecoder.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace prism::video {

class AsyncVideoPlayer {
public:
    explicit AsyncVideoPlayer(std::size_t queueCapacity = 8);
    ~AsyncVideoPlayer();

    AsyncVideoPlayer(const AsyncVideoPlayer&) = delete;
    AsyncVideoPlayer& operator=(const AsyncVideoPlayer&) = delete;

    void openAsync(const std::string& filePath);
    void closeAsync();
    void shutdown();

    void play();
    void pause();
    void togglePlayPause();
    void seekSeconds(double seconds);
    void stepForward();
    void stepBackward();
    void restart();

    void setLoopPlayback(bool loop) noexcept { loopPlayback_.store(loop); }
    void setPlaybackSpeed(double speed) noexcept { playbackSpeed_.store(speed); }

    // Non-blocking poll called from the render/UI loop.
    // Returns true if outFrame was updated with a new frame to display.
    bool pollFrameForDisplay(core::VideoFrame& outFrame);

    void recycleUnusedFrame(core::VideoFrame&& frame);

    [[nodiscard]] core::PlaybackState playbackState() const noexcept {
        return playbackState_.load();
    }
    [[nodiscard]] core::VideoMediaInfo mediaInfo() const;
    [[nodiscard]] std::string lastError() const;
    [[nodiscard]] double currentPtsSeconds() const noexcept { return currentPtsSeconds_.load(); }
    [[nodiscard]] std::uint64_t currentFrameIndex() const noexcept { return currentFrameIndex_.load(); }
    [[nodiscard]] double decodeTimeMs() const noexcept { return decodeTimeMs_.load(); }
    [[nodiscard]] std::uint64_t droppedFrames() const noexcept { return droppedFrames_.load(); }
    [[nodiscard]] std::size_t bufferedFrameCount() const { return frameQueue_.size(); }
    [[nodiscard]] std::size_t queueCapacity() const noexcept { return frameQueue_.capacity(); }
    [[nodiscard]] std::size_t queueMemoryBytes() const { return frameQueue_.memoryUsageBytes(); }

private:
    void workerLoop(std::stop_token stopToken);
    void handleOpenCommand(const std::string& path);
    void handleSeekCommand(double targetSeconds);
    void handleCloseCommand();

    BoundedFrameQueue frameQueue_;
    VideoDecoder decoder_;

    mutable std::mutex stateMutex_;
    core::VideoMediaInfo mediaInfo_{};
    std::string lastError_;

    std::mutex cmdMutex_;
    std::condition_variable cmdCv_;
    std::optional<std::string> pendingOpenPath_;
    std::optional<double> pendingSeekSeconds_;
    bool pendingClose_ = false;
    int pendingStepForward_ = 0;

    std::atomic<core::PlaybackState> playbackState_{core::PlaybackState::Idle};
    std::atomic<bool> playing_{false};
    std::atomic<bool> loopPlayback_{true};
    std::atomic<double> playbackSpeed_{1.0};
    std::atomic<double> currentPtsSeconds_{0.0};
    std::atomic<std::uint64_t> currentFrameIndex_{0};
    std::atomic<double> decodeTimeMs_{0.0};
    std::atomic<std::uint64_t> droppedFrames_{0};
    std::atomic<bool> awaitingFirstFrameAfterOpenOrSeek_{false};
    std::atomic<bool> workerStopRequested_{false};

    // Consumer-thread synchronization clock (non-blocking)
    bool clockAnchored_ = false;
    std::chrono::steady_clock::time_point anchorWallTime_{};
    double anchorMediaPts_ = 0.0;
    double lastDisplayedPts_ = -1.0;

    std::jthread workerThread_;
};

}  // namespace prism::video
