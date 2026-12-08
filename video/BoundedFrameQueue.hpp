#pragma once

#include "core/FrameData.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace prism::video {

class BoundedFrameQueue {
public:
    explicit BoundedFrameQueue(std::size_t capacity = 8, std::size_t maxMemoryBytes = 256ull * 1024u * 1024u)
        : capacity_(std::max<std::size_t>(1, capacity)),
          maxMemoryBytes_(std::max<std::size_t>(16ull * 1024u * 1024u, maxMemoryBytes)) {}

    [[nodiscard]] std::size_t capacity() const noexcept {
        return capacity_;
    }

    [[nodiscard]] std::size_t memoryUsageBytes() const {
        std::scoped_lock lock(mutex_);
        std::size_t total = 0;
        for (const auto& f : queue_) {
            total += f.pixels.capacity();
        }
        for (const auto& f : recyclePool_) {
            total += f.pixels.capacity();
        }
        return total;
    }

    [[nodiscard]] std::size_t size() const {
        std::scoped_lock lock(mutex_);
        return queue_.size();
    }

    [[nodiscard]] std::uint64_t generation() const {
        std::scoped_lock lock(mutex_);
        return generation_;
    }

    [[nodiscard]] bool isEndOfStream() const {
        std::scoped_lock lock(mutex_);
        return eof_ && queue_.empty();
    }

    [[nodiscard]] core::VideoFrame acquireBuffer() {
        std::scoped_lock lock(mutex_);
        if (recyclePool_.empty()) {
            return core::VideoFrame{};
        }
        core::VideoFrame buf = std::move(recyclePool_.back());
        recyclePool_.pop_back();
        return buf;
    }

    void recycleFrame(core::VideoFrame&& frame) {
        if (frame.pixels.empty()) {
            return;
        }
        std::scoped_lock lock(mutex_);
        storeInRecyclePoolLocked(std::move(frame));
    }

    bool push(core::VideoFrame&& frame, std::uint64_t expectedGeneration) {
        const std::size_t frameBytes = frame.pixels.capacity();
        std::unique_lock lock(mutex_);
        notFull_.wait(lock, [this, expectedGeneration, frameBytes] {
            const bool memOk = queue_.empty() || (queuedBytesLocked() + frameBytes <= maxMemoryBytes_);
            return closed_ || generation_ != expectedGeneration || (queue_.size() < capacity_ && memOk);
        });

        if (closed_ || generation_ != expectedGeneration) {
            storeInRecyclePoolLocked(std::move(frame));
            return false;
        }

        frame.generation = expectedGeneration;
        queue_.push_back(std::move(frame));
        eof_ = false;
        notEmpty_.notify_one();
        return true;
    }

    void markEndOfStream(std::uint64_t expectedGeneration) {
        std::scoped_lock lock(mutex_);
        if (!closed_ && generation_ == expectedGeneration) {
            eof_ = true;
            notEmpty_.notify_all();
        }
    }

    bool tryPop(core::VideoFrame& outFrame) {
        std::scoped_lock lock(mutex_);
        if (queue_.empty()) {
            return false;
        }
        if (!outFrame.pixels.empty()) {
            storeInRecyclePoolLocked(std::move(outFrame));
        }
        outFrame = std::move(queue_.front());
        queue_.pop_front();
        notFull_.notify_one();
        return true;
    }

    // Blocking pop for offline consumer threads; returns false when closed or end-of-stream is reached.
    bool popWait(core::VideoFrame& outFrame) {
        std::unique_lock lock(mutex_);
        notEmpty_.wait(lock, [this] {
            return closed_ || !queue_.empty() || eof_;
        });
        if (closed_ || queue_.empty()) {
            return false;
        }
        if (!outFrame.pixels.empty()) {
            storeInRecyclePoolLocked(std::move(outFrame));
        }
        outFrame = std::move(queue_.front());
        queue_.pop_front();
        notFull_.notify_one();
        return true;
    }

    bool tryPeekPts(double& outPts, std::uint64_t& outGeneration) const {
        std::scoped_lock lock(mutex_);
        if (queue_.empty()) {
            return false;
        }
        outPts = queue_.front().ptsSeconds;
        outGeneration = queue_.front().generation;
        return true;
    }

    std::uint64_t flushAndBumpGeneration() {
        std::scoped_lock lock(mutex_);
        while (!queue_.empty()) {
            auto f = std::move(queue_.front());
            queue_.pop_front();
            storeInRecyclePoolLocked(std::move(f));
        }
        eof_ = false;
        ++generation_;
        notFull_.notify_all();
        return generation_;
    }

    void close() {
        std::scoped_lock lock(mutex_);
        closed_ = true;
        queue_.clear();
        recyclePool_.clear();
        notFull_.notify_all();
        notEmpty_.notify_all();
    }

    void reopen() {
        std::scoped_lock lock(mutex_);
        closed_ = false;
        eof_ = false;
    }

private:
    [[nodiscard]] std::size_t queuedBytesLocked() const noexcept {
        std::size_t total = 0;
        for (const auto& f : queue_) {
            total += f.pixels.capacity();
        }
        return total;
    }

    void storeInRecyclePoolLocked(core::VideoFrame&& frame) {
        if (frame.pixels.empty() || recyclePool_.size() >= capacity_ + 3) {
            return;
        }
        std::size_t total = queuedBytesLocked() + frame.pixels.capacity();
        for (const auto& f : recyclePool_) {
            total += f.pixels.capacity();
        }
        while (total > maxMemoryBytes_ && !recyclePool_.empty()) {
            total -= recyclePool_.front().pixels.capacity();
            recyclePool_.erase(recyclePool_.begin());
        }
        if (total <= maxMemoryBytes_) {
            recyclePool_.push_back(std::move(frame));
        }
    }

    const std::size_t capacity_;
    const std::size_t maxMemoryBytes_;
    mutable std::mutex mutex_;
    std::condition_variable notFull_;
    std::condition_variable notEmpty_;
    std::deque<core::VideoFrame> queue_;
    std::vector<core::VideoFrame> recyclePool_;
    std::uint64_t generation_ = 1;
    bool eof_ = false;
    bool closed_ = false;
};

}  // namespace prism::video
