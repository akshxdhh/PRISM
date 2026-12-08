#include "export/ExportManager.hpp"

#include "utils/Log.hpp"
#include "video/VideoDecoder.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace prism::export_io {

ExportManager::~ExportManager() {
    shutdown(nullptr);
}

utils::Result<void> ExportManager::startExport(const ExportJobConfig& job) {
    if (active_.load()) {
        return utils::Error{
            .code = utils::ErrorCode::ExportError,
            .message = "An export job is already running",
            .context = "ExportManager::startExport"
        };
    }

    if (job.sourceVideoPath.empty() || !std::filesystem::exists(job.sourceVideoPath)) {
        return utils::Error{
            .code = utils::ErrorCode::FileNotFound,
            .message = "Source video file does not exist",
            .context = "ExportManager::startExport"
        };
    }
    if (job.outputWidth < 16 || job.outputHeight < 16) {
        return utils::Error{
            .code = utils::ErrorCode::InvalidArgument,
            .message = "Output resolution must be at least 16x16",
            .context = "ExportManager::startExport"
        };
    }
    if (job.format != ExportFormat::PNG && job.endTimeSeconds <= job.startTimeSeconds) {
        return utils::Error{
            .code = utils::ErrorCode::InvalidArgument,
            .message = "Export end time must be greater than start time",
            .context = "ExportManager::startExport"
        };
    }

    // Ensure previous threads are fully joined
    if (decodeThread_.joinable()) decodeThread_.join();
    if (encodeThread_.joinable()) encodeThread_.join();

    job_ = job;
    job_.fps = std::clamp(job.fps, 1.0, 120.0);
    job_.qualityPercent = std::clamp(job.qualityPercent, 10, 100);
    job_.bitrateKbps = std::clamp(job.bitrateKbps, 200, 100000);

    std::uint64_t estFrames = 1;
    if (job_.format != ExportFormat::PNG) {
        const double span = std::max(0.01, job_.endTimeSeconds - job_.startTimeSeconds);
        estFrames = std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::ceil(span * job_.fps)));
    }

    decodeQueue_.reopen();
    decodeQueue_.flushAndBumpGeneration();
    encodeQueue_.reopen();
    encodeQueue_.flushAndBumpGeneration();

    if (auto encRes = encoder_.begin(job_); !encRes) {
        return encRes.error();
    }

    active_.store(true);
    cancelRequested_.store(false);
    decodeFinished_.store(false);
    renderFinished_.store(false);
    encodeFinished_.store(false);
    failed_.store(false);

    framesRendered_.store(0);
    framesEncoded_.store(0);
    totalFramesTarget_.store(estFrames);
    currentExportPts_.store(job_.startTimeSeconds);

    hasCurrSource_ = false;
    hasNextSource_ = false;
    firstRenderFrame_ = true;
    currSourceFrame_ = {};
    nextSourceFrame_ = {};
    nextOutputFrameIndex_ = 0;
    exportStartTime_ = std::chrono::steady_clock::now();

    {
        std::scoped_lock lock(statusMutex_);
        hasFinalSnapshot_ = false;
        errorMessage_.clear();
        outputPath_ = encoder_.primaryOutputPath();
        statusText_ = "Decoding and rendering frames...";
    }

    decodeThread_ = std::jthread([this](std::stop_token st) { decodeWorker(st); });
    encodeThread_ = std::jthread([this](std::stop_token st) { encodeWorker(st); });

    PRISM_LOG_INFO(
        "export",
        "Started {} export to '{}' ({}x{}, {:.2f} fps, {} frames est.)",
        exportFormatLabel(job_.format),
        encoder_.primaryOutputPath(),
        job_.outputWidth,
        job_.outputHeight,
        job_.fps,
        estFrames
    );
    return utils::Result<void>::ok();
}

void ExportManager::cancelExport() {
    if (!active_.load()) {
        return;
    }
    cancelRequested_.store(true);
    {
        std::scoped_lock lock(statusMutex_);
        statusText_ = "Cancelling export...";
    }
    decodeQueue_.close();
    encodeQueue_.close();
}

void ExportManager::shutdown(rendering::Renderer* renderer) {
    if (active_.load()) {
        cancelExport();
    }
    if (decodeThread_.joinable()) {
        decodeThread_.request_stop();
        decodeQueue_.close();
        decodeThread_.join();
    }
    if (encodeThread_.joinable()) {
        encodeThread_.request_stop();
        encodeQueue_.close();
        encodeThread_.join();
    }
    cleanupJobResources(renderer);
}

void ExportManager::failJob(const std::string& message) {
    failed_.store(true);
    {
        std::scoped_lock lock(statusMutex_);
        if (errorMessage_.empty()) {
            errorMessage_ = message;
        }
        statusText_ = "Export failed";
    }
    decodeQueue_.close();
    encodeQueue_.close();
}

void ExportManager::decodeWorker(std::stop_token stopToken) {
    video::VideoDecoder decoder;
    auto openRes = decoder.open(job_.sourceVideoPath);
    if (!openRes) {
        failJob(openRes.error().format());
        decodeFinished_.store(true);
        decodeQueue_.markEndOfStream(decodeQueue_.generation());
        return;
    }

    const std::uint64_t gen = decodeQueue_.generation();
    core::VideoFrame frame = decodeQueue_.acquireBuffer();

    if (job_.startTimeSeconds > 0.01) {
        auto seekRes = decoder.seekAndDecodeFrame(job_.startTimeSeconds, frame);
        if (!seekRes) {
            failJob(seekRes.error().format());
            decodeFinished_.store(true);
            decodeQueue_.markEndOfStream(gen);
            return;
        }
        if (seekRes.value()) {
            if (!decodeQueue_.push(std::move(frame), gen)) {
                decodeFinished_.store(true);
                return;
            }
            if (job_.format == ExportFormat::PNG) {
                decoder.close();
                decodeQueue_.markEndOfStream(gen);
                decodeFinished_.store(true);
                return;
            }
        }
    }

    while (!stopToken.stop_requested() && !cancelRequested_.load() && !failed_.load()) {
        frame = decodeQueue_.acquireBuffer();
        auto decRes = decoder.decodeNextFrame(frame);
        if (!decRes) {
            failJob(decRes.error().format());
            break;
        }
        if (!decRes.value()) {
            break;
        }

        const double pts = frame.ptsSeconds;
        if (job_.format == ExportFormat::PNG) {
            // Single frame export only needs the first frame at or after startTimeSeconds
            decodeQueue_.push(std::move(frame), gen);
            break;
        }

        if (!decodeQueue_.push(std::move(frame), gen)) {
            break;
        }

        if (pts > job_.endTimeSeconds + (1.0 / std::max(1.0, job_.fps))) {
            break;
        }
    }

    decoder.close();
    decodeQueue_.markEndOfStream(gen);
    decodeFinished_.store(true);
}

void ExportManager::encodeWorker(std::stop_token stopToken) {
    while (!stopToken.stop_requested() && !cancelRequested_.load() && !failed_.load()) {
        core::VideoFrame frame;
        if (!encodeQueue_.popWait(frame)) {
            break;
        }
        auto writeRes = encoder_.writeVideoFrame(frame);
        encodeQueue_.recycleFrame(std::move(frame));
        if (!writeRes) {
            failJob(writeRes.error().format());
            break;
        }
        framesEncoded_.fetch_add(1);
    }

    if (cancelRequested_.load() || failed_.load()) {
        encoder_.abortAndCleanup();
    } else {
        auto finRes = encoder_.finish();
        if (!finRes) {
            failJob(finRes.error().format());
        }
    }

    encodeFinished_.store(true);
}

void ExportManager::stepRenderOnGlThread(rendering::Renderer& renderer) {
    if (!active_.load()) {
        return;
    }

    if (encodeFinished_.load()) {
        cleanupJobResources(&renderer);
        return;
    }

    if (cancelRequested_.load() || failed_.load() || renderFinished_.load()) {
        return;
    }

    const auto tickStart = std::chrono::steady_clock::now();
    constexpr double kMaxSliceMs = 12.0;

    while (!cancelRequested_.load() && !failed_.load()) {
        if (encodeQueue_.size() >= encodeQueue_.capacity()) {
            break;  // Never block the UI thread when encoder queue is full
        }

        const std::uint64_t totalTarget = totalFramesTarget_.load();
        if (nextOutputFrameIndex_ >= totalTarget) {
            renderFinished_.store(true);
            encodeQueue_.markEndOfStream(encodeQueue_.generation());
            {
                std::scoped_lock lock(statusMutex_);
                statusText_ = "Finalizing file and audio muxing...";
            }
            break;
        }

        const double targetPts = (job_.format == ExportFormat::PNG)
            ? job_.startTimeSeconds
            : (job_.startTimeSeconds + static_cast<double>(nextOutputFrameIndex_) / job_.fps);

        // Prime currSourceFrame_ if not yet loaded
        if (!hasCurrSource_) {
            if (decodeQueue_.tryPop(currSourceFrame_)) {
                hasCurrSource_ = true;
            } else if (decodeQueue_.isEndOfStream() || decodeFinished_.load()) {
                renderFinished_.store(true);
                encodeQueue_.markEndOfStream(encodeQueue_.generation());
                break;
            } else {
                break;  // Wait for decode thread without blocking UI
            }
        }

        // Advance VFR source frames so currSourceFrame_ is the latest frame at or before targetPts
        while (!cancelRequested_.load() && !failed_.load()) {
            if (!hasNextSource_) {
                if (decodeQueue_.tryPop(nextSourceFrame_)) {
                    hasNextSource_ = true;
                } else {
                    break;
                }
            }
            if (hasNextSource_ && nextSourceFrame_.ptsSeconds <= targetPts + 0.0005) {
                decodeQueue_.recycleFrame(std::move(currSourceFrame_));
                currSourceFrame_ = std::move(nextSourceFrame_);
                hasNextSource_ = false;
            } else {
                break;
            }
        }

        // Wait if next frame might still arrive from decoder unless decoder finished or queue already covers targetPts
        if (!hasNextSource_ && !decodeFinished_.load() && !decodeQueue_.isEndOfStream() &&
            currSourceFrame_.ptsSeconds < targetPts - 0.0005 && job_.format != ExportFormat::PNG) {
            break;
        }

        core::VideoFrame rendered = encodeQueue_.acquireBuffer();
        const float relTimeSec = static_cast<float>(std::max(0.0, targetPts - job_.startTimeSeconds));
        auto renRes = renderer.renderExportFrame(
            currSourceFrame_,
            job_.outputWidth,
            job_.outputHeight,
            relTimeSec,
            firstRenderFrame_,
            job_.rendererConfig,
            job_.asciiConfig,
            job_.effectsConfig,
            rendered
        );
        firstRenderFrame_ = false;

        if (!renRes) {
            failJob(renRes.error().format());
            break;
        }

        if (!encodeQueue_.push(std::move(rendered), encodeQueue_.generation())) {
            break;
        }

        ++nextOutputFrameIndex_;
        framesRendered_.store(nextOutputFrameIndex_);
        currentExportPts_.store(targetPts);

        const double elapsedMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - tickStart
        ).count();
        if (elapsedMs >= kMaxSliceMs) {
            break;
        }
    }
}

void ExportManager::cleanupJobResources(rendering::Renderer* renderer) {
    if (decodeThread_.joinable()) {
        decodeQueue_.close();
        decodeThread_.join();
    }
    if (encodeThread_.joinable()) {
        encodeQueue_.close();
        encodeThread_.join();
    }

    currSourceFrame_ = {};
    nextSourceFrame_ = {};
    hasCurrSource_ = false;
    hasNextSource_ = false;
    decodeQueue_.close();
    encodeQueue_.close();

    if (renderer != nullptr) {
        renderer->releaseExportResources();
    }

    if (active_.exchange(false)) {
        const double elapsed = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - exportStartTime_
        ).count();
        std::scoped_lock lock(statusMutex_);
        finalSnapshot_.active = false;
        finalSnapshot_.cancelled = cancelRequested_.load();
        finalSnapshot_.failed = failed_.load();
        finalSnapshot_.completed = !finalSnapshot_.cancelled && !finalSnapshot_.failed;
        finalSnapshot_.framesProcessed = framesEncoded_.load();
        finalSnapshot_.totalFramesEstimated = totalFramesTarget_.load();
        finalSnapshot_.currentTimeSeconds = currentExportPts_.load();
        finalSnapshot_.elapsedSeconds = elapsed;
        finalSnapshot_.outputPath = outputPath_;
        finalSnapshot_.errorMessage = errorMessage_;
        if (finalSnapshot_.completed) {
            finalSnapshot_.fraction = 1.0;
            finalSnapshot_.statusText = "Export complete";
        } else if (finalSnapshot_.cancelled) {
            finalSnapshot_.fraction = 0.0;
            finalSnapshot_.statusText = "Export cancelled (cleaned up)";
        } else {
            finalSnapshot_.statusText = "Export failed";
        }
        hasFinalSnapshot_ = true;
    }
}

ExportProgress ExportManager::progress() const {
    std::scoped_lock lock(statusMutex_);
    if (!active_.load() && hasFinalSnapshot_) {
        return finalSnapshot_;
    }

    ExportProgress p;
    p.active = active_.load();
    p.cancelled = cancelRequested_.load();
    p.failed = failed_.load();
    p.framesProcessed = framesEncoded_.load();
    p.totalFramesEstimated = totalFramesTarget_.load();
    if (p.totalFramesEstimated > 0) {
        const double combined = (0.5 * static_cast<double>(framesRendered_.load()) +
                                 0.5 * static_cast<double>(framesEncoded_.load())) /
                                static_cast<double>(p.totalFramesEstimated);
        p.fraction = std::clamp(combined, 0.0, 0.99);
    }
    p.currentTimeSeconds = currentExportPts_.load();
    if (p.active) {
        p.elapsedSeconds = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - exportStartTime_
        ).count();
    }
    p.statusText = statusText_;
    p.outputPath = outputPath_;
    p.errorMessage = errorMessage_;
    return p;
}

}  // namespace prism::export_io
