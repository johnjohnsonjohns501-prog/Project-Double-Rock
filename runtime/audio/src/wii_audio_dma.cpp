#include "double_rock/wii_audio_dma.hpp"

#include <limits>

namespace double_rock::audio {
namespace {
constexpr std::uint16_t kAudioDmaEnable = 0x8000u;
constexpr std::uint16_t kAudioDmaBlockCountMask = 0x7FFFu;
constexpr std::uint16_t kAudioDmaStartHighMask = 0x1FFFu; // Wii: 29-bit main-memory address
constexpr std::uint16_t kAudioDmaStartLowMask = 0xFFE0u;  // source is 32-byte aligned
// 60.75 MHz timebase / 4 kHz DMA cadence = 15,187.5 ticks per block.
// Doubling elapsed ticks makes the cadence exact without floating point.
constexpr std::uint32_t kTimebaseUnitsPerBlockTwice = 30375u;
constexpr std::uint64_t kMaxBlocksPerAdvance = 256u;
} // namespace

void WiiAudioDma::Reset() noexcept
{
    source_address_ = 0u;
    current_source_address_ = 0u;
    blocks_length_ = 0u;
    control_length_ = 0u;
    configured_blocks_ = 0u;
    blocks_remaining_ = 0u;
    active_ = false;
    aid_interrupt_pending_ = false;
    timebase_remainder_twice_ = 0u;
    sink_context_ = nullptr;
    sink_ = nullptr;
    stats_ = WiiAudioDmaStats{};
}

void WiiAudioDma::SetPcmSink(void* context, PcmSink sink) noexcept
{
    sink_context_ = context;
    sink_ = sink;
}

void WiiAudioDma::OnRegisterWrite(std::uint32_t address,
                                  std::uint16_t value) noexcept
{
    switch (address) {
    case kDspAudioDmaStartHigh:
        source_address_ =
            (source_address_ & 0x0000FFFFu) |
            (static_cast<std::uint32_t>(value & kAudioDmaStartHighMask) << 16u);
        break;
    case kDspAudioDmaStartLow:
        source_address_ =
            (source_address_ & 0xFFFF0000u) |
            static_cast<std::uint32_t>(value & kAudioDmaStartLowMask);
        break;
    case kDspAudioDmaBlocksLength:
        blocks_length_ = value;
        break;
    case kDspAudioDmaControlLength: {
        const bool was_enabled = (control_length_ & kAudioDmaEnable) != 0u;
        control_length_ = value;
        const bool now_enabled = (value & kAudioDmaEnable) != 0u;
        const std::uint16_t count = value & kAudioDmaBlockCountMask;
        if (!now_enabled) {
            active_ = false;
            blocks_remaining_ = 0u;
        } else if (!was_enabled && count != 0u) {
            configured_blocks_ = count;
            current_source_address_ = source_address_;
            blocks_remaining_ = count;
            active_ = true;
            ++stats_.transfers_started;
            // Dolphin schedules the AID request when audio DMA is enabled;
            // guest interrupt delivery is handled by a later DSP/IRQ layer.
            aid_interrupt_pending_ = true;
        }
        break;
    }
    default:
        break;
    }
}

bool WiiAudioDma::ReadRegister(std::uint32_t address,
                               std::uint16_t& value) const noexcept
{
    if (address != kDspAudioDmaBlocksLeft)
        return false;
    value = blocks_left_register();
    return true;
}

std::uint16_t WiiAudioDma::blocks_left_register() const noexcept
{
    // The hardware register returns a zero-based remaining-block count.
    return blocks_remaining_ > 0u
        ? static_cast<std::uint16_t>(blocks_remaining_ - 1u)
        : 0u;
}

bool WiiAudioDma::TakeAidInterrupt() noexcept
{
    const bool pending = aid_interrupt_pending_;
    aid_interrupt_pending_ = false;
    if (pending)
        ++stats_.aid_interrupts;
    return pending;
}

bool WiiAudioDma::ConsumeOneBlock(
    runtime::GuestMemory& memory,
    std::array<std::int16_t, kAudioSamplesPerDmaBlock>& pcm) noexcept
{
    if (!active_ || blocks_remaining_ == 0u)
        return false;
    if (current_source_address_ >
        std::numeric_limits<std::uint32_t>::max() - kAudioBytesPerDmaBlock) {
        ++stats_.memory_faults;
        active_ = false;
        blocks_remaining_ = 0u;
        return false;
    }

    std::array<std::uint8_t, kAudioBytesPerDmaBlock> bytes{};
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (!memory.Read8(current_source_address_ + static_cast<std::uint32_t>(i), bytes[i])) {
            ++stats_.memory_faults;
            active_ = false;
            blocks_remaining_ = 0u;
            return false;
        }
    }
    for (std::size_t i = 0; i < pcm.size(); ++i) {
        const std::uint16_t raw =
            static_cast<std::uint16_t>(bytes[i * 2u] << 8u) |
            static_cast<std::uint16_t>(bytes[i * 2u + 1u]);
        const std::int32_t signed_sample = raw < 0x8000u
            ? static_cast<std::int32_t>(raw)
            : static_cast<std::int32_t>(raw) - 0x10000;
        pcm[i] = static_cast<std::int16_t>(signed_sample);
    }

    current_source_address_ += static_cast<std::uint32_t>(kAudioBytesPerDmaBlock);
    --blocks_remaining_;
    if (blocks_remaining_ == 0u) {
        // Audio DMA is circular. Registers rewritten during the active transfer
        // become the next buffer/count at the wrap boundary.
        current_source_address_ = source_address_;
        configured_blocks_ = control_length_ & kAudioDmaBlockCountMask;
        blocks_remaining_ = configured_blocks_;
        ++stats_.dma_loop_reloads;
        aid_interrupt_pending_ = true;
        if ((control_length_ & kAudioDmaEnable) == 0u || configured_blocks_ == 0u)
            active_ = false;
    }
    return true;
}

std::size_t WiiAudioDma::AdvanceTimebase(
    runtime::GuestMemory& memory, std::uint32_t elapsed_timebase_ticks) noexcept
{
    const std::uint64_t accumulated =
        static_cast<std::uint64_t>(timebase_remainder_twice_) +
        static_cast<std::uint64_t>(elapsed_timebase_ticks) * 2u;
    if (accumulated < kTimebaseUnitsPerBlockTwice) {
        timebase_remainder_twice_ = static_cast<std::uint32_t>(accumulated);
        return 0u; // DR-143: no 64-bit division when no block is due
    }
    std::uint64_t due = accumulated / kTimebaseUnitsPerBlockTwice;
    timebase_remainder_twice_ = static_cast<std::uint32_t>(
        accumulated % kTimebaseUnitsPerBlockTwice);
    // Bound work if a debugger or a long guest pause advances the clock in
    // one large step. The unprocessed duration is intentionally discarded;
    // real-time output cannot catch up by replaying an unbounded backlog.
    if (due > kMaxBlocksPerAdvance)
        due = kMaxBlocksPerAdvance;

    std::size_t emitted = 0u;
    std::array<std::int16_t, kAudioSamplesPerDmaBlock> pcm{};
    for (std::uint64_t i = 0; i < due; ++i) {
        if (!ConsumeOneBlock(memory, pcm))
            break;
        ++stats_.pcm_blocks_emitted;
        stats_.samples_emitted += kAudioSamplesPerDmaBlock;
        ++emitted;
        if (sink_ != nullptr)
            sink_(sink_context_, pcm.data(), kAudioFramesPerDmaBlock, kAudioSampleRate);
    }
    return emitted;
}

} // namespace double_rock::audio
