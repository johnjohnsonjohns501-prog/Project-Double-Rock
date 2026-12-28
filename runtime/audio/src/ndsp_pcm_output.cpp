#include "double_rock/ndsp_pcm_output.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <new>

#ifdef __3DS__
#include <3ds.h>
#endif

namespace double_rock::audio {

std::size_t PcmFrameQueue::Push(const std::int16_t* interleaved,
                                std::size_t frames) noexcept
{
    if (interleaved == nullptr || frames == 0u)
        return 0u;

    const std::uint32_t write = write_frame_.load(std::memory_order_relaxed);
    const std::uint32_t read = read_frame_.load(std::memory_order_acquire);
    const std::uint32_t used = write - read;
    const std::size_t free_frames = used < kCapacityFrames
        ? kCapacityFrames - used : 0u;
    const std::size_t accepted = std::min(frames, free_frames);

    for (std::size_t i = 0; i < accepted; ++i) {
        const std::size_t slot =
            (static_cast<std::size_t>(write) + i) % kCapacityFrames;
        samples_[slot * 2u] = interleaved[i * 2u];
        samples_[slot * 2u + 1u] = interleaved[i * 2u + 1u];
    }

    write_frame_.store(write + static_cast<std::uint32_t>(accepted),
                       std::memory_order_release);
    frames_pushed_.fetch_add(accepted, std::memory_order_relaxed);
    frames_dropped_.fetch_add(frames - accepted, std::memory_order_relaxed);
    return accepted;
}

std::size_t PcmFrameQueue::Pop(std::int16_t* interleaved,
                               std::size_t frames) noexcept
{
    if (interleaved == nullptr || frames == 0u)
        return 0u;

    const std::uint32_t read = read_frame_.load(std::memory_order_relaxed);
    const std::uint32_t write = write_frame_.load(std::memory_order_acquire);
    const std::uint32_t available = write - read;
    const std::size_t count = std::min<std::size_t>(frames, available);

    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t slot =
            (static_cast<std::size_t>(read) + i) % kCapacityFrames;
        interleaved[i * 2u] = samples_[slot * 2u];
        interleaved[i * 2u + 1u] = samples_[slot * 2u + 1u];
    }

    read_frame_.store(read + static_cast<std::uint32_t>(count),
                      std::memory_order_release);
    frames_popped_.fetch_add(count, std::memory_order_relaxed);
    return count;
}

void PcmFrameQueue::Reset() noexcept
{
    // Reset is only valid while producer and consumer are stopped.
    read_frame_.store(0u, std::memory_order_relaxed);
    write_frame_.store(0u, std::memory_order_relaxed);
    frames_pushed_.store(0u, std::memory_order_relaxed);
    frames_popped_.store(0u, std::memory_order_relaxed);
    frames_dropped_.store(0u, std::memory_order_relaxed);
    samples_.fill(0);
}

std::size_t PcmFrameQueue::available_frames() const noexcept
{
    const std::uint32_t write = write_frame_.load(std::memory_order_acquire);
    const std::uint32_t read = read_frame_.load(std::memory_order_acquire);
    const std::uint32_t count = write - read;
    return std::min<std::size_t>(count, kCapacityFrames);
}

#ifdef __3DS__
struct NdspPcmOutput::HardwareState {
    std::array<ndspWaveBuf, kWaveBufferCount> waves{};
    std::array<std::int16_t*, kWaveBufferCount> buffers{};
    bool owns_ndsp{};
};
#endif

NdspPcmOutput::~NdspPcmOutput()
{
    Shutdown();
}

bool NdspPcmOutput::Initialize() noexcept
{
    if (initialized_)
        return true;
#ifdef __3DS__
    problem_ = nullptr;
    if (R_FAILED(ndspInit())) {
        problem_ = "NDSP OR DSPFIRM.CDC";
        return false;
    }

    hardware_ = new (std::nothrow) HardwareState{};
    if (hardware_ == nullptr) {
        ndspExit();
        return false;
    }
    hardware_->owns_ndsp = true;

    SetUpChannel();

    constexpr std::size_t bytes = kWaveBufferFrames * 2u * sizeof(std::int16_t);
    for (std::size_t i = 0; i < kWaveBufferCount; ++i) {
        hardware_->buffers[i] = static_cast<std::int16_t*>(linearAlloc(bytes));
        if (hardware_->buffers[i] == nullptr) {
            Shutdown();
            return false;
        }
        std::memset(hardware_->buffers[i], 0, bytes);
        hardware_->waves[i] = ndspWaveBuf{};
        hardware_->waves[i].data_pcm16 = hardware_->buffers[i];
        hardware_->waves[i].nsamples = static_cast<u32>(kWaveBufferFrames);
        hardware_->waves[i].looping = false;
    }
    queue_.Reset();
    initialized_ = true;
    return true;
#else
    return false;
#endif
}

void NdspPcmOutput::SetUpChannel() noexcept
{
#ifdef __3DS__
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspSetMasterVol(1.0f);
    ndspChnReset(kChannel);
    ndspChnSetInterp(kChannel, NDSP_INTERP_LINEAR);
    ndspChnSetRate(kChannel, static_cast<float>(kAudioSampleRate));
    ndspChnSetFormat(kChannel, NDSP_FORMAT_STEREO_PCM16);
    float mix[12]{};
    mix[0] = 1.0f;
    mix[1] = 1.0f;
    ndspChnSetMix(kChannel, mix);
#endif
}

bool NdspPcmOutput::Stalled() const noexcept
{
#ifdef __3DS__
    return initialized_ && last_submit_ != 0u &&
           queue_.available_frames() >= kWaveBufferFrames &&
           svcGetSystemTick() - last_submit_ > SYSCLOCK_ARM11;
#else
    return false;
#endif
}

void NdspPcmOutput::Restart() noexcept
{
#ifdef __3DS__
    if (!initialized_ || hardware_ == nullptr) return;
    ndspChnWaveBufClear(kChannel);
    SetUpChannel();
    for (ndspWaveBuf& wave : hardware_->waves) wave.status = NDSP_WBUF_FREE;
    last_submit_ = svcGetSystemTick();
#endif
}

void NdspPcmOutput::Shutdown() noexcept
{
#ifdef __3DS__
    if (hardware_ != nullptr) {
        ndspChnReset(kChannel);
        for (std::size_t i = 0; i < kWaveBufferCount; ++i) {
            if (hardware_->buffers[i] != nullptr) {
                linearFree(hardware_->buffers[i]);
                hardware_->buffers[i] = nullptr;
            }
        }
        const bool owns_ndsp = hardware_->owns_ndsp;
        delete hardware_;
        hardware_ = nullptr;
        if (owns_ndsp)
            ndspExit();
    }
#endif
    initialized_ = false;
    queue_.Reset();
    frames_submitted_.store(0u, std::memory_order_relaxed);
    buffers_queued_.store(0u, std::memory_order_relaxed);
    silent_frames_inserted_.store(0u, std::memory_order_relaxed);
}

void NdspPcmOutput::PushPcm(const std::int16_t* interleaved,
                            std::size_t frames,
                            std::uint32_t sample_rate) noexcept
{
    if (sample_rate != kAudioSampleRate || interleaved == nullptr || frames == 0u)
        return;
    (void)queue_.Push(interleaved, frames);
}

void NdspPcmOutput::PcmSinkThunk(void* context,
                                const std::int16_t* interleaved,
                                std::size_t frames,
                                std::uint32_t sample_rate) noexcept
{
    if (context == nullptr)
        return;
    static_cast<NdspPcmOutput*>(context)->PushPcm(interleaved, frames, sample_rate);
}

std::size_t NdspPcmOutput::ready_buffers() const noexcept
{
    return std::min(queue_.available_frames() / kWaveBufferFrames,
                    kWaveBufferCount);
}

std::size_t NdspPcmOutput::buffered_frames() const noexcept
{
    std::size_t frames = queue_.available_frames();
#ifdef __3DS__
    if (hardware_ != nullptr)
        for (const ndspWaveBuf& wave : hardware_->waves)
            if (wave.status == NDSP_WBUF_QUEUED || wave.status == NDSP_WBUF_PLAYING)
                frames += kWaveBufferFrames;
#endif
    return frames;
}

std::size_t NdspPcmOutput::Pump() noexcept
{
#ifdef __3DS__
    if (!initialized_ || hardware_ == nullptr)
        return 0u;

    constexpr std::size_t sample_count = kWaveBufferFrames * 2u;
    constexpr std::size_t bytes = sample_count * sizeof(std::int16_t);
    std::size_t queued = 0u;
    bool playing = false;
    for (const ndspWaveBuf& wave : hardware_->waves)
        playing = playing || wave.status == NDSP_WBUF_QUEUED ||
                  wave.status == NDSP_WBUF_PLAYING;
    for (std::size_t i = 0; i < kWaveBufferCount; ++i) {
        ndspWaveBuf& wave = hardware_->waves[i];
        if (wave.status != NDSP_WBUF_FREE && wave.status != NDSP_WBUF_DONE)
            continue;

        // Do not turn a short producer burst into a mostly-silent hardware
        // buffer. Keep partial frames in the SPSC queue until a full wave is
        // ready; this avoids injecting regular 7.75 ms silence gaps when the
        // Wii DMA callback has delivered only one or two 8-frame bursts.
        if (queue_.available_frames() < kWaveBufferFrames)
            break;
        const std::size_t frames = queue_.Pop(hardware_->buffers[i], kWaveBufferFrames);
        if (frames != kWaveBufferFrames)
            break;

        DSP_FlushDataCache(hardware_->buffers[i], static_cast<u32>(bytes));
        wave.data_pcm16 = hardware_->buffers[i];
        wave.nsamples = static_cast<u32>(kWaveBufferFrames);
        wave.looping = false;
        ndspChnWaveBufAdd(kChannel, &wave);
        frames_submitted_.fetch_add(kWaveBufferFrames, std::memory_order_relaxed);
        buffers_queued_.fetch_add(1u, std::memory_order_relaxed);
        ++queued;
    }
    if (queued != 0u) {
        const std::uint64_t now = svcGetSystemTick();
        if (last_submit_ != 0u) {
            const std::uint64_t interval = now - last_submit_;
            submit_interval_total_ += interval;
            submit_interval_worst_ = std::max(submit_interval_worst_, interval);
            if (!playing) ++underruns_;
        }
        last_submit_ = now;
        ++submissions_;
    }
    return queued;
#else
    return 0u;
#endif
}

NdspAudioStats NdspPcmOutput::stats() const noexcept
{
    NdspAudioStats result{};
    result.frames_submitted = static_cast<std::uint64_t>(frames_submitted_.load(std::memory_order_relaxed));
    result.buffers_queued = static_cast<std::uint64_t>(buffers_queued_.load(std::memory_order_relaxed));
    result.silent_frames_inserted = static_cast<std::uint64_t>(silent_frames_inserted_.load(std::memory_order_relaxed));
    result.queue_dropped_frames = queue_.frames_dropped();
    result.underruns = underruns_;
    result.submissions = submissions_;
    result.submit_interval_total = submit_interval_total_;
    result.submit_interval_worst = submit_interval_worst_;
    return result;
}

} // namespace double_rock::audio
