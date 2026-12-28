#include "double_rock/wii_audio_dma.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

using double_rock::audio::WiiAudioDma;
using double_rock::audio::kAudioFramesPerDmaBlock;
using double_rock::audio::kAudioSampleRate;
using double_rock::audio::kDspAudioDmaBlocksLeft;
using double_rock::audio::kDspAudioDmaControlLength;
using double_rock::audio::kDspAudioDmaStartHigh;
using double_rock::audio::kDspAudioDmaStartLow;
using double_rock::runtime::GuestMemory;
using double_rock::runtime::RegionKind;

namespace {
int failures = 0;
std::size_t sink_calls = 0u;
std::array<std::int16_t, 16> last_pcm{};
std::uint32_t last_rate = 0u;
std::size_t last_frames = 0u;

void Check(bool value, const char* name)
{
    if (!value) {
        std::printf("[FAIL] %s\n", name);
        ++failures;
    } else {
        std::printf("[PASS] %s\n", name);
    }
}

void Sink(void*, const std::int16_t* pcm, std::size_t frames,
          std::uint32_t sample_rate) noexcept
{
    ++sink_calls;
    last_frames = frames;
    last_rate = sample_rate;
    for (std::size_t i = 0; i < last_pcm.size(); ++i)
        last_pcm[i] = pcm[i];
}

void MemoryWriteSink(void* context, std::uint32_t address,
                     std::uint16_t value) noexcept
{
    static_cast<WiiAudioDma*>(context)->OnRegisterWrite(address, value);
}

bool MemoryReadSink(void* context, std::uint32_t address,
                    std::uint16_t& value) noexcept
{
    return static_cast<WiiAudioDma*>(context)->ReadRegister(address, value);
}

bool MakeMemory(GuestMemory& memory)
{
    std::string error;
    if (!memory.MapRegion(0x80000000u, 0x2000u, RegionKind::Ram, error)) {
        std::printf("memory map failed: %s\n", error.c_str());
        return false;
    }
    if (!memory.MapRegion(0xCC005000u, 0x200u, RegionKind::Mmio, error)) {
        std::printf("DSP map failed: %s\n", error.c_str());
        return false;
    }
    return true;
}

void WriteSampleBlock(GuestMemory& memory, std::uint32_t address)
{
    const std::array<std::uint16_t, 16> samples{
        0x1234u, 0xFEDCu, 0x0001u, 0xFFFFu,
        0x7FFFu, 0x8000u, 0x0102u, 0x0304u,
        0x1111u, 0x2222u, 0x3333u, 0x4444u,
        0x5555u, 0x6666u, 0x7777u, 0x8888u
    };
    for (std::size_t i = 0; i < samples.size(); ++i)
        (void)memory.Write16(address + static_cast<std::uint32_t>(i * 2u), samples[i]);
}
} // namespace

int main()
{
    GuestMemory memory;
    Check(MakeMemory(memory), "maps MEM1 sample memory and DSP MMIO bank");
    WriteSampleBlock(memory, 0x80000100u);

    WiiAudioDma dma;
    dma.SetPcmSink(nullptr, &Sink);
    memory.SetWiiDspAudioDmaCallbacks(&dma, &MemoryWriteSink, &MemoryReadSink);
    Check(memory.Write16(kDspAudioDmaStartHigh, 0x0000u) &&
          memory.Write16(kDspAudioDmaStartLow, 0x0107u),
          "GuestMemory routes DSP audio-DMA register writes to the runtime");
    Check(dma.source_address() == 0x00000100u,
          "source address applies the 32-byte low-register alignment mask");

    Check(memory.Write16(kDspAudioDmaControlLength, 0x8002u),
          "GuestMemory accepts the audio-DMA control/length write");
    Check(dma.active() && dma.blocks_remaining() == 2u &&
          dma.blocks_left_register() == 1u,
          "enable latches two DMA blocks and zero-based BLOCKS_LEFT");
    Check(dma.TakeAidInterrupt(), "enabling audio DMA raises the AID request");
    Check(!dma.TakeAidInterrupt(), "AID request is consumed once");

    Check(dma.AdvanceTimebase(memory, 15187u) == 0u,
          "DMA cadence does not emit before half-tick boundary");
    Check(dma.AdvanceTimebase(memory, 1u) == 1u,
          "one 32-byte PCM block is emitted at the 4 kHz DMA cadence");
    Check(sink_calls == 1u && last_frames == kAudioFramesPerDmaBlock &&
          last_rate == kAudioSampleRate,
          "PCM sink receives eight stereo frames at 32 kHz");
    Check(last_pcm[0] == 0x1234 && last_pcm[1] == static_cast<std::int16_t>(0xFEDCu) &&
          last_pcm[4] == 0x7FFF && last_pcm[5] == static_cast<std::int16_t>(0x8000u),
          "DMA converts big-endian guest PCM into signed host samples");
    Check(dma.blocks_remaining() == 1u && dma.blocks_left_register() == 0u,
          "DMA decrements remaining blocks after a sample block");

    Check(dma.AdvanceTimebase(memory, 15188u) == 1u,
          "second block is emitted on the next DMA cadence");
    Check(dma.blocks_remaining() == 2u && dma.current_source_address() == 0x100u,
          "DMA reloads source address and block count at ring completion");
    Check(dma.stats().dma_loop_reloads == 1u && dma.TakeAidInterrupt(),
          "ring completion reloads and raises the next AID request");

    dma.OnRegisterWrite(kDspAudioDmaControlLength, 0x0002u);
    Check(!dma.active() && dma.blocks_remaining() == 0u,
          "clearing ENABLE stops audio DMA");
    Check(dma.AdvanceTimebase(memory, 15188u) == 0u && sink_calls == 2u,
          "stopped DMA does not submit PCM blocks");

    std::uint16_t dynamic_left = 0xFFFFu;
    Check(memory.Read16(kDspAudioDmaBlocksLeft, dynamic_left) && dynamic_left == 0u,
          "GuestMemory returns dynamic BLOCKS_LEFT register state");
    Check(!dma.ReadRegister(kDspAudioDmaStartHigh, dynamic_left),
          "audio DMA read hook leaves ordinary register reads to memory backing");

    WiiAudioDma bad_dma;
    bad_dma.OnRegisterWrite(kDspAudioDmaStartLow, 0x3FE0u);
    bad_dma.OnRegisterWrite(kDspAudioDmaControlLength, 0x8001u);
    Check(bad_dma.AdvanceTimebase(memory, 15188u) == 0u &&
          bad_dma.stats().memory_faults == 1u && !bad_dma.active(),
          "unmapped DMA source fails safely and stops the transfer");

    memory.SetWiiDspAudioDmaCallbacks(nullptr, nullptr, nullptr);
    std::printf("Wii audio DMA tests: %d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
