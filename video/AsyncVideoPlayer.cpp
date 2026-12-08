#include "video/AsyncVideoPlayer.hpp"

#include "utils/Log.hpp"

#include <algorithm>
#include <cmath>

namespace prism::video {

AsyncVideoPlayer::AsyncVideoPlayer(std::size_t queueCapacity)
    : frameQueue_(queueCapacity) {
    workerThread_ = std::jthread([this](std::stop_token st) { workerLoop(st); });
}

AsyncVideoPlayer::~AsyncVideoPlayer() {
    shutdown();
}

void AsyncVideoPlayer::shutdown() {
    if (!workerThread_.joinable()) {
        return;
    }
    {
        std::scoped_lock lock(cmdMutex_);
        workerStopRequested_.store(true);
        pendingClose_ = true;
    }
    frameQueue_.close();
    workerThread_.request_stop();
    cmdCv_.notify_all();
    workerThread_.join();
}

void AsyncVideoPlayer::openAsync(const std::string& filePath) {
    if (filePath.empty()) {
        std::scoped_lock lock(stateMutex_);
        lastError_ = "Please provide a video file path.";
        return;
    }

    playing_.store(false);
    clockAnchored_ = false;
    lastDisplayedPts_ = -1.0;
    currentPtsSeconds_.store(0.0);
    currentFrameIndex_.store(0);
    decodeTimeMs_.store(0.0);
    droppedFrames_.store(0);
    awaitingFirstFrameAfterOpenOrSeek_.store(true);

    {
        std::scoped_lock lock(stateMutex_);
        lastError_.clear();
        mediaInfo_ = {};
    }

    {
        std::scoped_lock lock(cmdMutex_);
        pendingSeekSeconds_.reset();
        pendingStepForward_ = 0;
        pendingClose_ = false;
        pendingOpenPath_ = filePath;
        frameQueue_.reopen();
        frameQueue_.flushAndBumpGeneration();
        awaitingFirstFrameAfterOpenOrSeek_.store(true);
        playbackState_.store(core::PlaybackState::Opening);
    }
    cmdCv_.notify_all();
}

void AsyncVideoPlayer::closeAsync() {
    playing_.store(false);
    clockAnchored_ = false;
    lastDisplayedPts_ = -1.0;
    currentPtsSeconds_.store(0.0);
    currentFrameIndex_.store(0);
    decodeTimeMs_.store(0.0);
    droppedFrames_.store(0);
    awaitingFirstFrameAfterOpenOrSeek_.store(false);

    {
        std::scoped_lock lock(stateMutex_);
        mediaInfo_ = {};
        lastError_.clear();
    }

    {
        std::scoped_lock lock(cmdMutex_);
        pendingOpenPath_.reset();
        pendingSeekSeconds_.reset();
        pendingStepForward_ = 0;
        pendingClose_ = true;
        frameQueue_.flushAndBumpGeneration();
        playbackState_.store(core::PlaybackState::Idle);
    }
    cmdCv_.notify_all();
}

void AsyncVideoPlayer::play() {
    const auto state = playbackState_.load();
    if (state == core::PlaybackState::Idle ||
        state == core::PlaybackState::Opening ||
        state == core::PlaybackState::Error) {
        return;
    }

    if (state == core::PlaybackState::EndOfFile) {
        restart();
    }

    clockAnchored_ = false;
    playing_.store(true);
    playbackState_.store(core::PlaybackState::Playing);
    cmdCv_.notify_all();
}

void AsyncVideoPlayer::pause() {
    if (!playing_.load()) {
        return;
    }
    playing_.store(false);
    clockAnchored_ = false;
    if (playbackState_.load() == core::PlaybackState::Playing) {
        playbackState_.store(core::PlaybackState::Paused);
    }
}

void AsyncVideoPlayer::togglePlayPause() {
    if (playing_.load()) {
        pause();
    } else {
        play();
    }
}

void AsyncVideoPlayer::seekSeconds(double seconds) {
    const auto info = mediaInfo();
    if (!info.loaded) {
        return;
    }

    const double maxDur = info.durationSeconds > 0.0 ? info.durationSeconds : seconds;
    const double clamped = std::clamp(seconds, 0.0, std::max(0.0, maxDur));

    clockAnchored_ = false;
    {
        std::scoped_lock lock(cmdMutex_);
        pendingStepForward_ = 0;
        pendingSeekSeconds_ = clamped;
        awaitingFirstFrameAfterOpenOrSeek_.store(true);
        frameQueue_.flushAndBumpGeneration();
        if (playbackState_.load() == core::PlaybackState::EndOfFile) {
            playbackState_.store(playing_.load() ? core::PlaybackState::Playing : core::PlaybackState::Paused);
        }
    }
    cmdCv_.notify_all();
}

void AsyncVideoPlayer::stepForward() {
    const auto info = mediaInfo();
    if (!info.loaded) {
        return;
    }

    pause();
    {
        std::scoped_lock lock(cmdMutex_);
        ++pendingStepForward_;
    }
    cmdCv_.notify_all();
}

void AsyncVideoPlayer::stepBackward() {
    const auto info = mediaInfo();
    if (!info.loaded) {
        return;
    }

    pause();
    const double fps = info.fps > 1.0 ? info.fps : 30.0;
    const double target = std::max(0.0, currentPtsSeconds_.load() - (1.0 / fps));
    seekSeconds(target);
}

void AsyncVideoPlayer::restart() {
    seekSeconds(0.0);
}

void AsyncVideoPlayer::recycleUnusedFrame(core::VideoFrame&& frame) {
    frameQueue_.recycleFrame(std::move(frame));
}

bool AsyncVideoPlayer::pollFrameForDisplay(core::VideoFrame& outFrame) {
    const auto state = playbackState_.load();
    if (state == core::PlaybackState::Idle ||
        state == core::PlaybackState::Opening ||
        state == core::PlaybackState::Error) {
        return false;
    }

    // Immediate display for first frame after Open or Seek
    if (awaitingFirstFrameAfterOpenOrSeek_.load()) {
        core::VideoFrame popped;
        if (frameQueue_.tryPop(popped)) {
            awaitingFirstFrameAfterOpenOrSeek_.store(false);
            lastDisplayedPts_ = popped.ptsSeconds;
            currentPtsSeconds_.store(popped.ptsSeconds);
            currentFrameIndex_.store(popped.frameIndex);
            anchorMediaPts_ = popped.ptsSeconds;
            anchorWallTime_ = std::chrono::steady_clock::now();
            clockAnchored_ = playing_.load();
            if (!outFrame.pixels.empty()) {
                frameQueue_.recycleFrame(std::move(outFrame));
            }
            outFrame = std::move(popped);
            cmdCv_.notify_all();
            return true;
        }
        return false;
    }

    // Immediate single-frame step when paused
    {
        bool doStep = false;
        {
            std::scoped_lock lock(cmdMutex_);
            if (pendingStepForward_ > 0 && !playing_.load()) {
                doStep = true;
            }
        }
        if (doStep) {
            core::VideoFrame stepped;
            if (frameQueue_.tryPop(stepped)) {
                {
                    std::scoped_lock lock(cmdMutex_);
                    if (pendingStepForward_ > 0) {
                        --pendingStepForward_;
                    }
                }
                lastDisplayedPts_ = stepped.ptsSeconds;
                currentPtsSeconds_.store(stepped.ptsSeconds);
                currentFrameIndex_.store(stepped.frameIndex);
                if (!outFrame.pixels.empty()) {
                    frameQueue_.recycleFrame(std::move(outFrame));
                }
                outFrame = std::move(stepped);
                cmdCv_.notify_all();
                return true;
            }
            if (frameQueue_.isEndOfStream()) {
                std::scoped_lock lock(cmdMutex_);
                pendingStepForward_ = 0;
                playbackState_.store(core::PlaybackState::EndOfFile);
            }
            return false;
        }
    }

    if (!playing_.load()) {
        return false;
    }

    const auto now = std::chrono::steady_clock::now();
    if (!clockAnchored_) {
        anchorWallTime_ = now;
        anchorMediaPts_ = lastDisplayedPts_ >= 0.0 ? lastDisplayedPts_ : 0.0;
        clockAnchored_ = true;
    }

    const double speed = std::clamp(playbackSpeed_.load(), 0.1, 4.0);
    const double elapsedWall = std::chrono::duration<double>(now - anchorWallTime_).count();
    double targetPts = anchorMediaPts_ + elapsedWall * speed;

    bool updated = false;
    core::VideoFrame candidate;
    double nextPts = 0.0;
    std::uint64_t nextGen = 0;

    while (frameQueue_.tryPeekPts(nextPts, nextGen)) {
        // Re-anchor if container PTS jumped backward or has a large VFR gap > 1.0s
        if (nextPts + 0.5 < targetPts && lastDisplayedPts_ > nextPts + 0.5) {
            anchorWallTime_ = now;
            anchorMediaPts_ = nextPts;
            targetPts = nextPts;
        } else if (nextPts - targetPts > 1.0) {
            anchorWallTime_ = now;
            anchorMediaPts_ = nextPts;
            targetPts = nextPts;
        }

        if (nextPts <= targetPts + 0.002) {
            core::VideoFrame popped;
            if (!frameQueue_.tryPop(popped)) {
                break;
            }
            if (updated && !candidate.pixels.empty()) {
                frameQueue_.recycleFrame(std::move(candidate));
                droppedFrames_.fetch_add(1, std::memory_order_relaxed);
            }
            candidate = std::move(popped);
            updated = true;
            lastDisplayedPts_ = candidate.ptsSeconds;

            // Avoid spiral of catchup if UI stalled > 0.35s
            if (targetPts - candidate.ptsSeconds > 0.35) {
                anchorWallTime_ = now;
                anchorMediaPts_ = candidate.ptsSeconds;
                break;
            }
        } else {
            break;
        }
    }

    if (updated) {
        currentPtsSeconds_.store(candidate.ptsSeconds);
        currentFrameIndex_.store(candidate.frameIndex);
        if (!outFrame.pixels.empty()) {
            frameQueue_.recycleFrame(std::move(outFrame));
        }
        outFrame = std::move(candidate);
        cmdCv_.notify_all();
        return true;
    }

    if (frameQueue_.isEndOfStream()) {
        if (loopPlayback_.load()) {
            restart();
            playing_.store(true);
            playbackState_.store(core::PlaybackState::Playing);
        } else {
            playing_.store(false);
            clockAnchored_ = false;
            playbackState_.store(core::PlaybackState::EndOfFile);
        }
    }

    return false;
}

core::VideoMediaInfo AsyncVideoPlayer::mediaInfo() const {
    std::scoped_lock lock(stateMutex_);
    return mediaInfo_;
}

std::string AsyncVideoPlayer::lastError() const {
    std::scoped_lock lock(stateMutex_);
    return lastError_;
}

void AsyncVideoPlayer::workerLoop(std::stop_token stopToken) {
    while (!stopToken.stop_requested() && !workerStopRequested_.load()) {
        std::optional<std::string> openReq;
        std::optional<double> seekReq;
        bool closeReq = false;
        std::uint64_t activeGen = 0;

        {
            std::unique_lock lock(cmdMutex_);
            cmdCv_.wait(lock, [this, &stopToken] {
                return stopToken.stop_requested() ||
                       workerStopRequested_.load() ||
                       pendingClose_ ||
                       pendingOpenPath_.has_value() ||
                       pendingSeekSeconds_.has_value() ||
                       (decoder_.isOpen() &&
                        frameQueue_.size() < frameQueue_.capacity() &&
                        !frameQueue_.isEndOfStream());
            });

            if (stopToken.stop_requested() || workerStopRequested_.load()) {
                break;
            }

            if (pendingClose_) {
                closeReq = true;
                pendingClose_ = false;
            }
            if (pendingOpenPath_.has_value()) {
                openReq = std::move(pendingOpenPath_);
                pendingOpenPath_.reset();
            }
            if (pendingSeekSeconds_.has_value()) {
                seekReq = pendingSeekSeconds_;
                pendingSeekSeconds_.reset();
            }
            activeGen = frameQueue_.generation();
        }

        if (closeReq) {
            handleCloseCommand();
        }
        if (openReq.has_value()) {
            handleOpenCommand(*openReq);
            continue;
        }
        if (seekReq.has_value()) {
            handleSeekCommand(*seekReq);
            continue;
        }

        if (!decoder_.isOpen()) {
            continue;
        }

        core::VideoFrame frame = frameQueue_.acquireBuffer();
        auto res = decoder_.decodeNextFrame(frame);

        if (!res) {
            std::scoped_lock lock(stateMutex_);
            lastError_ = res.error().format();
            playbackState_.store(core::PlaybackState::Error);
            PRISM_LOG_ERROR("video", "Async decode error: {}", lastError_);
            continue;
        }

        if (res.value()) {
            const double prevDecMs = decodeTimeMs_.load(std::memory_order_relaxed);
            const double currDecMs = decoder_.lastDecodeTimeMs();
            const double smoothedDecMs = (prevDecMs <= 0.001) ? currDecMs : (prevDecMs * 0.85 + currDecMs * 0.15);
            decodeTimeMs_.store(smoothedDecMs, std::memory_order_relaxed);
            frameQueue_.push(std::move(frame), activeGen);
        } else {
            frameQueue_.markEndOfStream(activeGen);
            // Wait until seek/open/close/stop arrives so we don't busy-spin at EOF
            std::unique_lock lock(cmdMutex_);
            cmdCv_.wait(lock, [this, &stopToken, activeGen] {
                return stopToken.stop_requested() ||
                       workerStopRequested_.load() ||
                       pendingClose_ ||
                       pendingOpenPath_.has_value() ||
                       pendingSeekSeconds_.has_value() ||
                       frameQueue_.generation() != activeGen;
            });
        }
    }

    decoder_.close();
}

void AsyncVideoPlayer::handleCloseCommand() {
    decoder_.close();
}

void AsyncVideoPlayer::handleOpenCommand(const std::string& path) {
    const std::uint64_t gen = frameQueue_.flushAndBumpGeneration();
    auto res = decoder_.open(path);
    if (!res) {
        std::scoped_lock lock(stateMutex_);
        mediaInfo_ = {};
        lastError_ = res.error().format();
        awaitingFirstFrameAfterOpenOrSeek_.store(false);
        playbackState_.store(core::PlaybackState::Error);
        PRISM_LOG_ERROR("video", "{}", lastError_);
        return;
    }

    {
        std::scoped_lock lock(stateMutex_);
        mediaInfo_ = res.value();
        lastError_.clear();
    }

    core::VideoFrame firstFrame = frameQueue_.acquireBuffer();
    auto decodeRes = decoder_.decodeNextFrame(firstFrame);
    if (!decodeRes) {
        std::scoped_lock lock(stateMutex_);
        lastError_ = decodeRes.error().format();
        awaitingFirstFrameAfterOpenOrSeek_.store(false);
        playbackState_.store(core::PlaybackState::Error);
        PRISM_LOG_ERROR("video", "{}", lastError_);
        return;
    }

    if (decodeRes.value()) {
        frameQueue_.push(std::move(firstFrame), gen);
        playbackState_.store(core::PlaybackState::Loaded);
    } else {
        frameQueue_.markEndOfStream(gen);
        awaitingFirstFrameAfterOpenOrSeek_.store(false);
        playbackState_.store(core::PlaybackState::EndOfFile);
    }
}

void AsyncVideoPlayer::handleSeekCommand(double targetSeconds) {
    if (!decoder_.isOpen()) {
        return;
    }

    const std::uint64_t gen = frameQueue_.generation();
    core::VideoFrame targetFrame = frameQueue_.acquireBuffer();
    auto res = decoder_.seekAndDecodeFrame(targetSeconds, targetFrame);
    if (!res) {
        std::scoped_lock lock(stateMutex_);
        lastError_ = res.error().format();
        awaitingFirstFrameAfterOpenOrSeek_.store(false);
        playbackState_.store(core::PlaybackState::Error);
        PRISM_LOG_ERROR("video", "{}", lastError_);
        return;
    }

    if (res.value()) {
        frameQueue_.push(std::move(targetFrame), gen);
    } else {
        frameQueue_.markEndOfStream(gen);
        awaitingFirstFrameAfterOpenOrSeek_.store(false);
        playbackState_.store(core::PlaybackState::EndOfFile);
    }
}

}  // namespace prism::video
