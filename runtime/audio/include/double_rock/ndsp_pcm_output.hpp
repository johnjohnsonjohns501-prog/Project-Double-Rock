#pragma once

#include "double_rock/wii_audio_dma.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace double_rock::audio {

// Single-producer/single-consumer stereo PCM FIFO. The producer is the Wii
// audio-DMA callback; the consumer is the foreground NDSP pump. Capacity is
// expressed in stereo frames, not individual channel samples.
class PcmFrameQueue {
public:
    static constexpr std::size_t kCapacityFrames = 4096u;

    std::size_t Push(const std::int16_t* interleaved,
                     std::size_t frames) noexcept;
    std::size_t Pop(std::int16_t* interleaved,
                    std::size_t frames) noexcept;
    void Reset() noexcept;

    std::uint64_t frames_pushed() const noexcept {
        return frames_pushed_.load(std::memory_order_relaxed);
    }
    std::uint64_t frames_popped() const noexcept {
        return frames_popped_.load(std::memory_order_relaxed);
    }
    std::uint64_t frames_dropped() const noexcept {
        return frames_dropped_.load(std::memory_order_relaxed);
    }
    std::size_t available_frames() const noexcept;

private:
    std::array<std::int16_t, kCapacityFrames * 2u> samples_{};
    alignas(64) std::atomic<std::uint32_t> write_frame_{0u};
    alignas(64) std::atomic<std::uint32_t> read_frame_{0u};
    std::atomic<std::uint32_t> frames_pushed_{0u};
    std::atomic<std::uint32_t> frames_popped_{0u};
    std::atomic<std::uint32_t> frames_dropped_{0u};
};

struct NdspAudioStats {
    std::uint64_t frames_submitted{};
    std::uint64_t buffers_queued{};
    std::uint64_t silent_frames_inserted{};
    std::uint64_t queue_dropped_frames{};
    // DR-151: times the chip ran out of samples while sound was playing, and
    // the time between submissions in system ticks.
    std::uint64_t underruns{};
    std::uint64_t submissions{};
    std::uint64_t submit_interval_total{};
    std::uint64_t submit_interval_worst{};
};

// New 3DS NDSP playback adapter. PcmSinkThunk is safe for the Wii audio-DMA
// callback: it only copies into a fixed SPSC queue and never allocates, blocks,
// or calls NDSP. Pump() is called by the application foreground loop.
class NdspPcmOutput {
public:
    static constexpr int kChannel = 0;
    // DR-151: 48 ms. Mixing shares the game's CPU core, and this has to last
    // through whatever the game does between two calls of Pump().
    static constexpr std::size_t kWaveBufferCount = 6u;
    static constexpr std::size_t kWaveBufferFrames = 256u;

    NdspPcmOutput() noexcept = default;
    ~NdspPcmOutput();
    NdspPcmOutput(const NdspPcmOutput&) = delete;
    NdspPcmOutput& operator=(const NdspPcmOutput&) = delete;

    bool Initialize() noexcept;
    void Shutdown() noexcept;
    bool initialized() const noexcept { return initialized_; }

    void PushPcm(const std::int16_t* interleaved, std::size_t frames,
                 std::uint32_t sample_rate) noexcept;
    static void PcmSinkThunk(void* context, const std::int16_t* interleaved,
                             std::size_t frames,
                             std::uint32_t sample_rate) noexcept;

    // Queue completed NDSP wave buffers. Safe to call once per application
    // frame. Returns the number of hardware buffers submitted.
    std::size_t Pump() noexcept;

    // Version 7: true when samples have been waiting for a second and the chip has
    // not taken any. Restart sets the channel up again and keeps the samples.
    // Both belong to the thread that calls Pump.
    bool Stalled() const noexcept;
    // Why Initialize failed, for the screen; nullptr otherwise.
    const char* problem() const noexcept { return problem_; }
    void Restart() noexcept;

    const PcmFrameQueue& queue() const noexcept { return queue_; }
    std::size_t ready_buffers() const noexcept;
    // Frames not yet played: in the queue and handed to the chip.
    std::size_t buffered_frames() const noexcept;
    static constexpr std::size_t kTargetFrames = kWaveBufferCount * kWaveBufferFrames;
    NdspAudioStats stats() const noexcept;

private:
    const char* problem_{};
    void SetUpChannel() noexcept;
    PcmFrameQueue queue_{};
    std::atomic<std::uint32_t> frames_submitted_{0u};
    std::atomic<std::uint32_t> buffers_queued_{0u};
    std::atomic<std::uint32_t> silent_frames_inserted_{0u};
    std::uint32_t underruns_{};
    std::uint32_t submissions_{};
    std::uint64_t last_submit_{};
    std::uint64_t submit_interval_total_{};
    std::uint64_t submit_interval_worst_{};
    bool initialized_{};
#ifdef __3DS__
    struct HardwareState;
    HardwareState* hardware_{};
#endif
};

} // namespace double_rock::audio
