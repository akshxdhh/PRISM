#pragma once

#include "core/FrameData.hpp"
#include "export/ExportTypes.hpp"
#include "export/MediaEncoder.hpp"
#include "rendering/Renderer.hpp"
#include "utils/Error.hpp"
#include "video/BoundedFrameQueue.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace prism::export_io {

class ExportManager {
public:
    ExportManager() = default;
    ~ExportManager();

    ExportManager(const ExportManager&) = delete;
    ExportManager& operator=(const ExportManager&) = delete;

    [[nodiscard]] utils::Result<void> startExport(const ExportJobConfig& job);
    void cancelExport();
    void shutdown(rendering::Renderer* renderer = nullptr);

    // Must be called from the OpenGL thread each frame while export is active.
    // Time-sliced to keep UI responsive while driving offline GPU rendering.
    void stepRenderOnGlThread(rendering::Renderer& renderer);

    [[nodiscard]] bool isActive() const noexcept { return active_.load(); }
    [[nodiscard]] ExportProgress progress() const;

private:
    void decodeWorker(std::stop_token stopToken);
    void encodeWorker(std::stop_token stopToken);
    void failJob(const std::string& message);
    void cleanupJobResources(rendering::Renderer* renderer);

    ExportJobConfig job_{};
    video::BoundedFrameQueue decodeQueue_{4};
    video::BoundedFrameQueue encodeQueue_{4};
    MediaEncoder encoder_;

    std::atomic<bool> active_{false};
    std::atomic<bool> cancelRequested_{false};
    std::atomic<bool> decodeFinished_{false};
    std::atomic<bool> renderFinished_{false};
    std::atomic<bool> encodeFinished_{false};
    std::atomic<bool> failed_{false};

    std::atomic<std::uint64_t> framesRendered_{0};
    std::atomic<std::uint64_t> framesEncoded_{0};
    std::atomic<std::uint64_t> totalFramesTarget_{0};
    std::atomic<double> currentExportPts_{0.0};

    // GL-thread VFR resampling state
    bool hasCurrSource_ = false;
    bool hasNextSource_ = false;
    bool firstRenderFrame_ = true;
    core::VideoFrame currSourceFrame_{};
    core::VideoFrame nextSourceFrame_{};
    std::uint64_t nextOutputFrameIndex_ = 0;
    std::chrono::steady_clock::time_point exportStartTime_{};

    mutable std::mutex statusMutex_;
    std::string statusText_;
    std::string errorMessage_;
    std::string outputPath_;
    ExportProgress finalSnapshot_{};
    bool hasFinalSnapshot_ = false;

    std::jthread decodeThread_;
    std::jthread encodeThread_;
};

}  // namespace prism::export_io
