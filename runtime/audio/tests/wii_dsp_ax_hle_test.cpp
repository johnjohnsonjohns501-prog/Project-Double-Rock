#include <cstdlib>
#include <vector>
#include "double_rock/wii_dsp_ax_hle.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

using double_rock::audio::WiiDspAxHle;
using double_rock::audio::kDspControlStatus;
using double_rock::audio::kDspInit;
using double_rock::audio::kDspMailboxInHigh;
using double_rock::audio::kDspMailboxInLow;
using double_rock::audio::kDspMailboxOutHigh;
using double_rock::audio::kDspMailboxOutLow;
using double_rock::audio::kDspSync;
using double_rock::audio::kDspTaskToDsp;
using double_rock::audio::kDspYield;
using double_rock::runtime::GuestMemory;
using double_rock::runtime::RegionKind;

namespace {
int failures = 0;

void Check(bool value, const char* name)
{
    if (!value) {
        std::printf("[FAIL] %s\n", name);
        ++failures;
    } else {
        std::printf("[PASS] %s\n", name);
    }
}

void SendMail(GuestMemory& memory, std::uint32_t mail)
{
    (void)memory.Write16(kDspMailboxInHigh, static_cast<std::uint16_t>(mail >> 16u));
    (void)memory.Write16(kDspMailboxInLow, static_cast<std::uint16_t>(mail));
}

std::uint32_t ReadMail(GuestMemory& memory)
{
    std::uint16_t hi = 0u, lo = 0u;
    if (!memory.Read16(kDspMailboxOutHigh, hi) ||
        !memory.Read16(kDspMailboxOutLow, lo))
        return 0u;
    return (static_cast<std::uint32_t>(hi) << 16u) | lo;
}

bool SetupMemory(GuestMemory& memory)
{
    std::string error;
    // Version 5.0: the games keep lists and voices in their BSS sections, which
    // do not end on any round address either.
    return memory.MapRegion(0x80000000u, 0x6A10u, RegionKind::Ram, error) &&
           memory.MapRegion(0x80006A10u, 0x95F0u, RegionKind::Bss, error) &&
           memory.MapRegion(0xCC005000u, 0x200u, RegionKind::Mmio, error);
}

bool WritePbWord(GuestMemory& memory, std::uint32_t base,
                 std::uint32_t word, std::uint16_t value)
{
    return memory.Write16(base + word * 2u, value);
}

bool WritePbLong(GuestMemory& memory, std::uint32_t base,
                 std::uint32_t word, std::uint32_t value)
{
    return WritePbWord(memory, base, word, static_cast<std::uint16_t>(value >> 16u)) &&
           WritePbWord(memory, base, word + 1u, static_cast<std::uint16_t>(value));
}
} // namespace

int main()
{
    GuestMemory memory;
    Check(SetupMemory(memory), "maps guest RAM and DSP register bank");

    WiiDspAxHle hle;
    hle.Reset();
    struct Context { WiiDspAxHle* hle; GuestMemory* memory; } context{&hle, &memory};
    memory.SetWiiDspMailboxCallbacks(
        &context,
        [](void* opaque, std::uint32_t address, std::uint16_t value) noexcept {
            auto* c = static_cast<Context*>(opaque);
            c->hle->OnRegisterWrite(*c->memory, address, value);
        },
        [](void* opaque, std::uint32_t address, std::uint16_t& value) noexcept {
            return static_cast<Context*>(opaque)->hle->ReadRegister(address, value);
        });

    std::uint16_t empty_out_high = 0u;
    Check(!hle.ReadRegister(kDspMailboxOutHigh, empty_out_high) &&
          hle.stats().dsp_out_high_reads == 1u &&
          hle.stats().dsp_out_empty_high_reads == 1u,
          "counts a non-consuming DSP-to-CPU mailbox status poll while empty");

    // MM9's DSP boot-ROM handshake sends this header, then polls bit 15 of
    // DSP_MBOX_IN_H until the DSP consumes it. The HLE callback processes the
    // pair synchronously and must release the mailbox-full status bit.
    Check(memory.Write16(kDspMailboxInHigh, 0x80F3u),
          "accepts the first retail DSP boot-ROM mailbox high word");
    std::uint16_t input_high = 0u;
    Check(memory.Read16(kDspMailboxInHigh, input_high) &&
          (input_high & 0x8000u) != 0u,
          "CPU-to-DSP mailbox reports full before the low word arrives");
    Check(memory.Write16(kDspMailboxInLow, 0xA001u),
          "accepts the first retail DSP boot-ROM mailbox low word");
    Check(memory.Read16(kDspMailboxInHigh, input_high) &&
          input_high == 0x00F3u,
          "DSP HLE clears mailbox-full after consuming 0x80F3A001");
    Check(hle.stats().cpu_mails_received == 1u,
          "first retail DSP boot-ROM header is delivered exactly once");

    Check(memory.Write16(kDspControlStatus, 0x08ADu),
          "DSP reset write reaches the DSP HLE reset path");
    std::uint16_t boot_hi = 0u, boot_lo = 0u;
    Check(memory.Read16(kDspMailboxOutHigh, boot_hi) && boot_hi == 0x8071u &&
          memory.Read16(kDspMailboxOutLow, boot_lo) && boot_lo == 0xFEEDu,
          "existing boot-ROM ready mail remains visible before HLE mails");
    Check(!hle.has_interrupt_pending_mail(),
          "non-interrupting boot-ready mail does not assert DSP PI interrupt");

    // The MM9 WR9E boot image is title-specific. A structurally valid upload
    // must release the initial DSP scheduler even when its hash is not in the
    // small common-AX hash table. This fallback is explicitly opt-in.
    hle.Reset();
    hle.SetAllowUnknownBootMicrocode(true);
    for (std::uint32_t i = 0u; i < 0x20u; ++i)
        (void)memory.Write8(0x80002000u + i,
                            static_cast<std::uint8_t>(0xA5u ^ (i * 13u)));
    SendMail(memory, 0x80F3A001u);
    SendMail(memory, 0x80002000u);
    SendMail(memory, 0x80F3A002u);
    SendMail(memory, 0x00000020u);
    SendMail(memory, 0x80F3B002u);
    SendMail(memory, 0x00000000u);
    SendMail(memory, 0x80F3C002u);
    SendMail(memory, 0x00001000u);
    SendMail(memory, 0x80F3D001u);
    SendMail(memory, 0x00000100u);
    Check(hle.stats().microcode_uploads == 1u &&
          hle.stats().unknown_boot_microcodes_accepted == 1u && hle.ax_active(),
          "MM9 accepts a readable title-specific DSP bootstrap image");
    Check(hle.has_interrupt_pending_mail() && ReadMail(memory) == kDspInit,
          "MM9 title-specific DSP bootstrap posts the scheduler-ready interrupt");

    // Generic profiles retain strict hash rejection; do not silently turn
    // every unknown DSP program into AX.
    hle.Reset();
    hle.SetAllowUnknownBootMicrocode(false);
    SendMail(memory, 0x80F3A001u);
    SendMail(memory, 0x80002000u);
    SendMail(memory, 0x80F3A002u);
    SendMail(memory, 0x00000020u);
    SendMail(memory, 0x80F3B002u);
    SendMail(memory, 0x00000000u);
    SendMail(memory, 0x80F3C002u);
    SendMail(memory, 0x00001000u);
    SendMail(memory, 0x80F3D001u);
    SendMail(memory, 0x00000100u);
    Check(hle.stats().unsupported_microcodes == 1u && !hle.ax_active() &&
          !hle.has_pending_mail(),
          "generic profile continues to reject unknown DSP bootstrap images");

    // Restore MM9 mode for the task-upload and AX command-list tests below.
    hle.Reset();
    hle.SetAllowUnknownBootMicrocode(true);

    // Retail MM9 WR9E starts its DSP task with five 0x80F4 header/value
    // pairs. The HLE must complete the task-init handshake and raise the DSP
    // interrupt consumed by the guest's callback at 0x8010B880.
    for (std::uint32_t i = 0u; i < 0x20u; ++i)
        (void)memory.Write8(0x80002000u + i, static_cast<std::uint8_t>(i * 7u));
    SendMail(memory, 0x80F4A001u);
    SendMail(memory, 0x80002000u);
    SendMail(memory, 0x80F4C002u);
    SendMail(memory, 0x00001000u);
    SendMail(memory, 0x80F4A002u);
    SendMail(memory, 0x00000020u);
    SendMail(memory, 0x80F4B002u);
    SendMail(memory, 0x00000000u);
    Check(!hle.has_interrupt_pending_mail(),
          "MM9 task upload does not signal completion before the start-PC pair");
    SendMail(memory, 0x80F4D001u);
    SendMail(memory, 0x00000100u);
    Check(hle.stats().task_uploads_completed == 1u && hle.ax_active(),
          "MM9 0x80F4 task upload selects the AX task protocol");
    Check(hle.has_interrupt_pending_mail(),
          "MM9 task upload posts interrupting DSP_INIT completion mail");
    Check(ReadMail(memory) == kDspInit && !hle.has_interrupt_pending_mail(),
          "MM9 task-init callback can consume DSP_INIT and release its wait");

    // A malformed task image must not receive a fabricated completion mail.
    hle.Reset();
    SendMail(memory, 0x80F4A001u);
    SendMail(memory, 0x81000000u);
    SendMail(memory, 0x80F4C002u);
    SendMail(memory, 0x00001000u);
    SendMail(memory, 0x80F4A002u);
    SendMail(memory, 0x00000020u);
    SendMail(memory, 0x80F4B002u);
    SendMail(memory, 0x00000000u);
    SendMail(memory, 0x80F4D001u);
    SendMail(memory, 0x00000100u);
    Check(hle.stats().task_uploads_rejected == 1u &&
          !hle.has_interrupt_pending_mail(),
          "invalid MM9 task upload does not receive a false DSP_INIT completion");

    hle.Reset();
    Check(hle.SelectMicrocodeFromHash(0x4E8A8B21u),
          "recognizes a known standard AX microcode hash");
    Check(hle.has_interrupt_pending_mail(),
          "interrupting DSP_INIT mail asserts the DSP interrupt source");
    Check(ReadMail(memory) == kDspInit && !hle.has_interrupt_pending_mail(),
          "consuming DSP_INIT clears its mailbox interrupt source");

    // A PCM16 voice with one main-left and one main-right mixer route.
    constexpr std::uint32_t pb = 0x80004000u;
    constexpr std::uint32_t sample_byte_address = 0x80007000u;
    constexpr std::uint32_t sample_halfword_address = 0x00003800u;
    (void)WritePbLong(memory, pb, 0u, 0u); // end of voice chain
    (void)WritePbWord(memory, pb, 4u, 2u); // no sample-rate converter
    (void)WritePbLong(memory, pb, 6u, 0x0000000Bu); // main L/R/surround
    (void)WritePbWord(memory, pb, 8u, 1u); // running
    (void)WritePbWord(memory, pb, 10u, 0x8000u);
    (void)WritePbWord(memory, pb, 11u, 0u);
    (void)WritePbWord(memory, pb, 12u, 0x8000u);
    (void)WritePbWord(memory, pb, 13u, 0u);
    (void)WritePbWord(memory, pb, 26u, 0x8000u); // main-surround mixer slot 8
    (void)WritePbWord(memory, pb, 27u, 0u);
    (void)WritePbWord(memory, pb, 53u, 0x8000u); // envelope volume
    (void)WritePbWord(memory, pb, 54u, 0u);
    (void)WritePbWord(memory, pb, 55u, 0u); // non-looping
    (void)WritePbWord(memory, pb, 56u, 0x000Au); // PCM16
    // The loop address of a one-shot sound: where its position goes at the end.
    (void)WritePbLong(memory, pb, 57u, 0x00003C00u);
    for (std::uint32_t i = 0u; i < 96u; ++i)
        (void)memory.Write16(0x80007800u + i * 2u, 0x7777u); // must not be played
    (void)WritePbLong(memory, pb, 59u, sample_halfword_address + 3u);
    (void)WritePbLong(memory, pb, 61u, sample_halfword_address);
    (void)WritePbWord(memory, pb, 80u, 0u);
    (void)WritePbWord(memory, pb, 81u, 0u);
    (void)WritePbWord(memory, pb, 82u, 0u);
    (void)WritePbLong(memory, pb, 83u, 0x00010000u);
    (void)WritePbWord(memory, pb, 85u, 0u);
    const std::array<std::uint16_t, 4> pcm_samples{
        0x1000u, 0x2000u, 0x3000u, 0x4000u};
    for (std::size_t i = 0; i < pcm_samples.size(); ++i)
        (void)memory.Write16(sample_byte_address + static_cast<std::uint32_t>(i * 2u),
                             pcm_samples[i]);

    // New-layout AX list: SETUP, PROCESS(PB), OUTPUT(volume + two addresses), END.
    const std::array<std::uint16_t, 13> command_list{
        0x0000u, 0x0000u, 0x0000u,
        0x0004u, 0x8000u, 0x4000u,
        0x000Bu, 0x8000u, 0x8000u, 0x6000u, 0x8000u, 0x5000u,
        0x000Eu
    };
    for (std::size_t i = 0; i < command_list.size(); ++i)
        (void)memory.Write16(0x80002000u + static_cast<std::uint32_t>(i * 2u), command_list[i]);

    SendMail(memory, 0xBABE0000u | static_cast<std::uint32_t>(command_list.size()));
    SendMail(memory, 0x80002000u);
    Check(hle.stats().command_lists_received == 1u &&
          hle.stats().command_lists_accepted == 1u &&
          hle.stats().output_commands == 1u &&
          hle.stats().voices_mixed == 1u &&
          hle.stats().output_blocks_written == 1u &&
          hle.stats().output_samples_written == 96u,
          "AX command-list execution mixes a voice and writes one stereo output block");
    std::uint16_t right_sample = 0u, left_sample = 0u;
    Check(memory.Read16(0x80005000u, right_sample) && right_sample == 0x1000u &&
          memory.Read16(0x80005002u, left_sample) && left_sample == 0x1000u,
          "AX PCM16 voice produces correctly ordered right/left guest output samples");
    std::uint32_t surround_sample = 0u;
    Check(memory.Read32(0x80006000u, surround_sample) &&
          surround_sample == 0x00001000u,
          "AX output writes the main surround bus instead of fabricated silence");
    std::uint16_t voice_running = 1u;
    Check(memory.Read16(pb + 8u * 2u, voice_running) && voice_running == 0u,
          "AX voice state stops at the configured PCM16 end address");
    std::uint16_t position_high = 0u, position_low = 0u, after_end = 1u;
    Check(memory.Read16(pb + 61u * 2u, position_high) &&
          memory.Read16(pb + 62u * 2u, position_low) &&
          position_high == 0u && position_low == 0x3C00u,
          "a one-shot voice that ends moves to its loop address");
    Check(memory.Read16(0x80005000u + 4u * 4u, after_end) && after_end == 0u,
          "and plays nothing from there");
    Check(hle.has_interrupt_pending_mail(),
          "AX DSP_SYNC mail requests a DSP interrupt");
    Check(ReadMail(memory) == kDspSync && hle.has_interrupt_pending_mail(),
          "consuming DSP_SYNC leaves DSP_YIELD interrupt pending");
    Check(ReadMail(memory) == kDspYield && !hle.has_interrupt_pending_mail(),
          "consuming DSP_YIELD clears the final DSP interrupt source");

    SendMail(memory, kDspTaskToDsp | 0u);
    Check(ReadMail(memory) == (double_rock::audio::kDspTaskToCpu | 1u) &&
          hle.stats().task_resumes == 1u,
          "AX resume task mail returns DSP_RESUME");

    (void)memory.Write16(0x80003000u, 0x000Bu); // truncated OUTPUT
    SendMail(memory, 0xBABE0001u);
    SendMail(memory, 0x80003000u);
    Check(hle.stats().command_lists_rejected == 1u,
          "truncated AX command list is rejected without a fake success reply");

    Check(!hle.SelectMicrocodeFromHash(0xDEADBEEFu) &&
          hle.stats().unsupported_microcodes == 1u,
          "unknown microcode is not silently identified as AX");

    // Verify mailbox high-word pending indication and low-word consumption.
    hle.Reset();
    Check(hle.SelectMicrocodeFromHash(0x07F88145u),
          "second known AX ucode variant is recognized");
    std::uint16_t high = 0u, low = 0u;
    Check(memory.Read16(kDspMailboxOutHigh, high) && (high & 0x8000u) != 0u,
          "DSP mailbox OUT_H reports a pending message");
    Check(memory.Read16(kDspMailboxOutLow, low) && low == 0u,
          "reading OUT_L consumes the pending DSP message");
    Check(memory.Read16(kDspMailboxOutHigh, high) && high == 0x0071u,
          "empty DSP mailbox clears the pending bit in the high-word readback");

    {   // DR-151: between two lists the voices go on, for the host only.
        struct Heard { std::vector<std::int16_t> pcm; } heard;
        WiiDspAxHle player;
        memory.SetWiiDspMailboxCallbacks(nullptr, nullptr, nullptr);
        player.SetHostOutput(&heard, [](void* context, const std::int16_t* pcm,
                                        std::size_t frames, std::uint32_t) noexcept {
            auto& out = static_cast<Heard*>(context)->pcm;
            out.insert(out.end(), pcm, pcm + frames * 2u);
        });
        Check(!player.Continue(memory), "nothing to continue before the first list");
        const std::uint32_t voice = 0x80006000u, list = 0x80006800u, wave = 0x80007000u;
        const auto put = [&](std::uint32_t word, std::uint16_t value) {
            (void)memory.Write16(voice + word * 2u, value);
        };
        for (std::uint32_t i = 0u; i < 128u; ++i) put(i, 0u);
        // A looping 200-sample ramp at the output rate, left at half volume,
        // with an envelope that the list itself brings from 0x4000 to 0x4060.
        for (std::uint32_t i = 0u; i < 200u; ++i)
            (void)memory.Write16(wave + i * 2u, static_cast<std::uint16_t>(i * 100u));
        put(4u, 2u);        // no rate conversion
        put(7u, 0x0003u);   // left and right
        put(8u, 1u);        // running
        put(10u, 0x8000u);  // left volume
        put(12u, 0x4000u);  // right volume
        put(53u, 0x4000u);  // envelope
        put(54u, 1u);       // and its change per sample
        put(55u, 1u);       // looping
        put(56u, 0x000Au);  // PCM16
        const std::uint32_t begin = (wave & 0x1FFFFFFFu) / 2u;
        put(57u, begin >> 16u); put(58u, begin & 0xFFFFu);
        put(59u, (begin + 199u) >> 16u); put(60u, (begin + 199u) & 0xFFFFu);
        put(61u, begin >> 16u); put(62u, begin & 0xFFFFu);
        const std::uint16_t commands[] = {
            0x0000u, 0u, 0u, 0x0004u, 0x0000u, 0x6000u,
            0x000Bu, 0x8000u, 0u, 0u, 0x0000u, 0x7800u, 0x000Eu};
        for (std::size_t i = 0u; i < sizeof(commands) / 2u; ++i)
            (void)memory.Write16(list + static_cast<std::uint32_t>(i) * 2u, commands[i]);
        Check(player.SelectMicrocodeFromHash(0x07F88145u), "selects AX");
        const auto mail = [&](std::uint32_t value) {
            player.OnRegisterWrite(memory, kDspMailboxInHigh,
                                   static_cast<std::uint16_t>(value >> 16u));
            player.OnRegisterWrite(memory, kDspMailboxInLow,
                                   static_cast<std::uint16_t>(value));
        };
        mail(0xBABE000Du);
        mail(list);
        Check(player.stats().command_lists_accepted == 1u && heard.pcm.size() == 192u,
              "the list's own block reaches the host");
        const auto mails = player.stats().dsp_mails_posted;
        std::uint16_t guest = 0u;
        (void)memory.Read16(0x80007800u + 95u * 4u, guest);
        Check(player.Continue(memory) && player.Continue(memory) &&
              heard.pcm.size() == 576u, "two more blocks are mixed");
        std::uint16_t envelope = 0u, still = 0u;
        (void)memory.Read16(voice + 53u * 2u, envelope);
        (void)memory.Read16(0x80007800u + 95u * 4u, still);
        Check(envelope == 0x4060u, "a continued voice keeps the volume it had");
        Check(player.stats().dsp_mails_posted == mails && still == guest,
              "the guest gets neither mail nor samples for it");
        bool smooth = true;
        for (std::size_t i = 97u; i < 288u; ++i) { // frames after the first block
            const std::int32_t sample =
                static_cast<std::int32_t>(i % 200u) * 100;
            const std::int32_t left = (sample * 0x4060) >> 15;
            smooth = smooth && std::abs(heard.pcm[i * 2u] - left) <= 1 &&
                     std::abs(heard.pcm[i * 2u + 1u] - left / 2) <= 1;
        }
        Check(smooth, "the waveform goes on without a jump, left before right");
        // An 8-bit loop ends before its end address: 91 samples, as in MM9.
        for (std::uint32_t i = 0u; i < 100u; ++i)
            (void)memory.Write8(wave + i, static_cast<std::uint8_t>(i));
        const std::uint32_t bytes = wave & 0x1FFFFFFFu;
        put(53u, 0x7FFFu); put(56u, 0x0019u);
        put(57u, bytes >> 16u); put(58u, bytes & 0xFFFFu);
        put(59u, (bytes + 91u) >> 16u); put(60u, (bytes + 91u) & 0xFFFFu);
        put(61u, bytes >> 16u); put(62u, bytes & 0xFFFFu);
        heard.pcm.clear();
        bool loops = player.Continue(memory) && player.Continue(memory);
        for (std::size_t i = 0u; loops && i < 192u; ++i)
            loops = std::abs(heard.pcm[i * 2u] - static_cast<std::int32_t>(i % 91u) * 256) <= 2;
        Check(loops, "an 8-bit loop repeats every end - start samples");
    }

    memory.SetWiiDspMailboxCallbacks(nullptr, nullptr, nullptr);
    std::printf("Wii DSP AX HLE tests: %d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
