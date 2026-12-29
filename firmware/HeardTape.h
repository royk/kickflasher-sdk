#pragma once
// The peaks of the last 32 s that came out of the pedal: what a freeze can capture. Clear it
// whenever the engine is reset. The engine
// keeps the sound itself; this is only for drawing it.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

class HeardTape {
public:
    // Audio thread, once per block.
    void add(const float* l, const float* r, std::size_t frames) {
        float peak = 0.f;
        for (std::size_t i = 0; i < frames; ++i)
            peak = std::max(peak, std::max(std::fabs(l[i]), std::fabs(r[i])));
        const uint32_t now = now_.load(std::memory_order_relaxed);
        std::atomic<uint8_t>& chunk = chunks_[now / kChunkFrames % kChunks];
        const auto level = static_cast<uint8_t>(std::sqrt(std::min(peak, 1.f)) * 255.f + 0.5f);
        if (now / kChunkFrames != chunk_) {
            chunk_ = now / kChunkFrames;
            chunk.store(level, std::memory_order_relaxed);
        } else if (level > chunk.load(std::memory_order_relaxed)) {
            chunk.store(level, std::memory_order_relaxed);
        }
        now_.store(now + frames, std::memory_order_relaxed);
    }

    // Audio thread.
    void clear() {
        start_.store(now_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        chunk_ = ~0u;  // the next block overwrites what this chunk has
        clears_.store(clears_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    }
    uint32_t clears() const { return clears_.load(std::memory_order_relaxed); }

    uint32_t now() const { return now_.load(std::memory_order_relaxed); }

    // Square root of the peak between two moments, given in frames before `now`.
    float level(uint32_t now, float from, float to) const {
        const float most = std::min(static_cast<float>(now - start_.load(std::memory_order_relaxed)), (kChunks - 2.f) * kChunkFrames);
        if (from <= 0.f || to >= most) return 0.f;
        const uint32_t first = (now - static_cast<uint32_t>(std::min(from, most))) / kChunkFrames;
        const uint32_t last = (now - static_cast<uint32_t>(std::max(to, 1.f))) / kChunkFrames;
        uint8_t top = 0;
        for (uint32_t i = first; i == first || i < last; ++i)
            top = std::max(top, chunks_[i % kChunks].load(std::memory_order_relaxed));
        return top / 255.f;
    }

private:
    static constexpr uint32_t kChunkFrames = 256;
    // A power of two, so that the numbering survives the overflow of the frame counter.
    static constexpr uint32_t kChunks = 8192;
    std::atomic<uint8_t> chunks_[kChunks] = {};
    std::atomic<uint32_t> now_{0}, start_{0}, clears_{0};
    uint32_t chunk_ = ~0u;
};
