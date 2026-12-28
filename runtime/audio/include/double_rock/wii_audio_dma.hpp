#pragma once

#include "double_rock/guest_memory.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace double_rock::audio {

// Broadway DSP audio-DMA registers (16-bit, big-endian) in the DSP block.
constexpr std::uint32_t kDspAudioDmaStartHigh = 0xCC005030u;
constexpr std::uint32_t kDspAudioDmaStartLow = 0xCC005032u;
constexpr std::uint32_t kDspAudioDmaBlocksLength = 0xCC005034u;
constexpr std::uint32_t kDspAudioDmaControlLength = 0xCC005036u;
constexpr std::uint32_t kDspAudioDmaBlocksLeft = 0xCC00503Au;
constexpr std::uint32_t kAudioSampleRate = 32000u;
constexpr std::size_t kAudioFramesPerDmaBlock = 8u;
constexpr std::size_t kAudioBytesPerDmaBlock = 32u;
constexpr std::size_t kAudioSamplesPerDmaBlock = kAudioFramesPerDmaBlock * 2u;

// PCM sink receives interleaved signed 16-bit stereo at 32 kHz. It must not
// block, allocate, or throw: it is called from the emulated guest execution path.
using PcmSink = void (*)(void* context, const std::int16_t* interleaved,
                         std::size_t frames, std::uint32_t sample_rate) noexcept;

struct WiiAudioDmaStats {
    std::uint64_t transfers_started{};
    std::uint64_t pcm_blocks_emitted{};
    std::uint64_t samples_emitted{};
    std::uint64_t dma_loop_reloads{};
    std::uint64_t memory_faults{};
    std::uint64_t aid_interrupts{};
};

// HLE for the Wii DSP's audio DMA channel. The DSP microcode itself is not
// emulated here; this implements the documented RAM -> audio FIFO DMA path
// that feeds the 32 kHz stereo PCM sink.
class WiiAudioDma {
public:
    void Reset() noexcept;
    void SetPcmSink(void* context, PcmSink sink) noexcept;

    // Called by GuestMemory for writes to the documented DSP audio-DMA regs.
    void OnRegisterWrite(std::uint32_t address, std::uint16_t value) noexcept;
    // Returns true only for the dynamic read-only BLOCKS_LEFT register.
    bool ReadRegister(std::uint32_t address, std::uint16_t& value) const noexcept;

    // Advances using the Wii time-base clock (60.75 MHz). The hardware audio
    // DMA consumes one 32-byte block every 250 us, i.e. 4,000 blocks/second.
    // Returns the number of blocks delivered to the PCM sink.
    std::size_t AdvanceTimebase(runtime::GuestMemory& memory,
                                std::uint32_t elapsed_timebase_ticks) noexcept;

    bool active() const noexcept { return active_; }
    std::uint32_t source_address() const noexcept { return source_address_; }
    std::uint32_t current_source_address() const noexcept { return current_source_address_; }
    std::uint16_t blocks_remaining() const noexcept { return blocks_remaining_; }
    std::uint16_t blocks_left_register() const noexcept;
    bool TakeAidInterrupt() noexcept;
    const WiiAudioDmaStats& stats() const noexcept { return stats_; }

private:
    bool ConsumeOneBlock(runtime::GuestMemory& memory,
                         std::array<std::int16_t, kAudioSamplesPerDmaBlock>& pcm) noexcept;

    std::uint32_t source_address_{};
    std::uint32_t current_source_address_{};
    std::uint16_t blocks_length_{};
    std::uint16_t control_length_{};
    std::uint16_t configured_blocks_{};
    std::uint16_t blocks_remaining_{};
    bool active_{};
    bool aid_interrupt_pending_{};
    std::uint32_t timebase_remainder_twice_{};
    void* sink_context_{};
    PcmSink sink_{};
    WiiAudioDmaStats stats_{};
};

} // namespace double_rock::audio
