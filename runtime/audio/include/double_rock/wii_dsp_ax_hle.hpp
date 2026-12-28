#pragma once

#include "double_rock/guest_memory.hpp"
#include "double_rock/wii_audio_dma.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace double_rock::audio {

constexpr std::uint32_t kDspMailboxInHigh = 0xCC005000u;
constexpr std::uint32_t kDspMailboxInLow  = 0xCC005002u;
constexpr std::uint32_t kDspMailboxOutHigh = 0xCC005004u;
constexpr std::uint32_t kDspMailboxOutLow  = 0xCC005006u;
constexpr std::uint32_t kDspControlStatus = 0xCC00500Au;

constexpr std::uint32_t kDspTaskToCpu = 0xDCD10000u;
constexpr std::uint32_t kDspTaskToDsp = 0xCDD10000u;
constexpr std::uint32_t kDspInit = kDspTaskToCpu | 0u;
constexpr std::uint32_t kDspResume = kDspTaskToCpu | 1u;
constexpr std::uint32_t kDspYield = kDspTaskToCpu | 2u;
constexpr std::uint32_t kDspDone = kDspTaskToCpu | 3u;
constexpr std::uint32_t kDspSync = kDspTaskToCpu | 4u;

struct WiiDspAxStats {
    std::uint64_t cpu_mails_received{};
    std::uint32_t last_cpu_mail{};
    std::uint64_t dsp_mails_posted{};
    std::uint64_t dsp_mails_consumed{};
    std::uint64_t dsp_out_high_reads{};
    std::uint64_t dsp_out_empty_high_reads{};
    std::uint64_t microcode_uploads{};
    std::uint64_t ax_microcodes_selected{};
    std::uint64_t unsupported_microcodes{};
    std::uint64_t unknown_boot_microcodes_accepted{};
    std::uint64_t command_lists_received{};
    std::uint64_t command_lists_accepted{};
    std::uint64_t command_lists_rejected{};
    std::uint64_t commands_scanned{};
    std::uint64_t output_commands{};
    std::uint64_t voices_mixed{};
    std::uint64_t output_blocks_written{};
    std::uint64_t output_samples_written{};
    std::uint64_t process_commands_scanned{};
    std::uint64_t process_commands_executed{};
    std::uint64_t process_commands_null_pb{};
    std::uint64_t parameter_blocks_seen{};
    std::uint64_t parameter_blocks_running{};
    std::uint64_t parameter_blocks_inactive{};
    std::uint64_t parameter_block_read_failures{};
    std::uint64_t parameter_block_chain_limit_hits{};
    std::uint64_t voice_source_nonzero_samples{};
    std::uint64_t output_commands_executed{};
    std::uint64_t output_nonzero_samples{};
    std::uint64_t audio_memory_faults{};
    std::uint32_t last_parameter_block{};
    std::uint16_t last_parameter_running{};
    std::uint16_t last_parameter_source_type{};
    std::uint32_t last_parameter_mix_control{};
    std::uint32_t last_output_lr_address{};
    std::uint32_t last_output_surround_address{};
    std::uint16_t last_output_volume{};
    // Unique guest PB addresses reached by AX PROCESS chains; used to
    // correlate candidate PPC store events with actual PB+0x10 fields.
    std::array<std::uint32_t, 2048> parameter_block_addresses{};
    std::uint32_t parameter_block_address_count{};
    std::uint32_t parameter_block_address_overflow{};
    std::uint64_t task_resumes{};
    std::uint64_t task_resets{};
    std::uint64_t mailbox_overflows{};
    std::uint64_t task_uploads_completed{};
    std::uint64_t task_uploads_rejected{};
};

// Mailbox and AX task-protocol HLE. This models the boot-ROM upload handshake,
// known AX ucode selection, command-list framing, a software PCM voice mixer,
// main stereo/surround buses and task response mails. DSP instruction microcode,
// auxiliary bus effects and polyphase SRC remain outside this HLE subset.
class WiiDspAxHle {
public:
    void Reset() noexcept;

    // MM9 WR9E uses a title-specific DSP bootstrap image before it submits
    // its AX task images. When enabled by the verified MM9 title profile,
    // accept a readable, bounded boot image even if its hash is not one of
    // the common AX microcode hashes; task-level AX handling still validates
    // the subsequent task upload protocol.
    void SetAllowUnknownBootMicrocode(bool allow) noexcept
    {
        allow_unknown_boot_microcode_ = allow;
    }

    // GuestMemory forwards writes to DSP mailbox/control registers here and
    // consults ReadRegister() for DSP->CPU mailbox reads.
    void OnRegisterWrite(runtime::GuestMemory& memory,
                         std::uint32_t address, std::uint16_t value) noexcept;
    bool ReadRegister(std::uint32_t address, std::uint16_t& value) noexcept;

    // Selects a recognized ucode after its uploaded image has been hashed.
    // Public so host tests and alternate boot-ROM paths can exercise selection.
    bool SelectMicrocodeFromHash(std::uint32_t hash) noexcept;

    const WiiDspAxStats& stats() const noexcept { return stats_; }
    // DR-151: receives every mixed block (left, right) as it is made.
    void SetHostOutput(void* context, PcmSink sink) noexcept {
        host_context_ = context;
        host_sink_ = sink;
    }
    // Mixes one more block for the host from the last list's voices, at the
    // volumes that list ended with. The guest gets no output, mail or interrupt.
    bool Continue(runtime::GuestMemory& memory) noexcept;
    std::uint64_t continued_blocks() const noexcept { return continued_blocks_; }
    std::uint32_t microcode_hash() const noexcept { return microcode_hash_; }
    bool ax_active() const noexcept { return ucode_ == UCode::Ax; }
    bool has_pending_mail() const noexcept { return out_count_ != 0u; }
    bool has_interrupt_pending_mail() const noexcept
    {
        return out_count_ != 0u && outgoing_[out_read_].interrupt;
    }
    std::uint32_t last_error() const noexcept { return last_error_; }

private:
    enum class UCode : std::uint8_t { BootRom, Ax, Unsupported };
    enum class MailState : std::uint8_t {
        BootHeader,
        BootValue,
        AxWaitSize,
        AxWaitAddress,
        AxWaitTask
    };
    enum class AxLayout : std::uint8_t { New, NewNoOutputVolume, Old };

    struct MailSlot { std::uint32_t value{}; bool interrupt{}; };
    struct ScanResult {
        std::uint32_t commands{};
        std::uint32_t outputs{};
        std::uint32_t processes{};
        AxLayout layout{AxLayout::New};
    };

    void ProcessCpuMail(runtime::GuestMemory& memory, std::uint32_t mail) noexcept;
    void ProcessTaskUploadValue(runtime::GuestMemory& memory,
                                std::uint32_t value) noexcept;
    void ProcessBootRomMail(runtime::GuestMemory& memory, std::uint32_t mail) noexcept;
    void ProcessAxMail(runtime::GuestMemory& memory, std::uint32_t mail) noexcept;
    void ProcessAxTaskMail(std::uint32_t mail) noexcept;
    bool LoadUploadedMicrocode(runtime::GuestMemory& memory) noexcept;
    bool ScanCommandList(runtime::GuestMemory& memory, std::uint32_t address,
                         std::uint32_t word_count, AxLayout layout,
                         ScanResult& result) const noexcept;
    bool FindCommandListLayout(runtime::GuestMemory& memory, std::uint32_t address,
                               std::uint32_t word_count, ScanResult& result) const noexcept;
    bool ExecuteCommandList(runtime::GuestMemory& memory, std::uint32_t address,
                            std::uint32_t word_count, AxLayout layout) noexcept;
    bool SetupMixBuffers(runtime::GuestMemory& memory, std::uint32_t address) noexcept;
    bool ProcessVoice(runtime::GuestMemory& memory, std::uint32_t parameter_block,
                      AxLayout layout) noexcept;
    bool WriteMainOutput(runtime::GuestMemory& memory, std::uint32_t lr_address,
                         std::uint32_t surround_address, std::uint16_t volume) noexcept;
    bool PushMail(std::uint32_t value, bool interrupt = false) noexcept;
    bool PopMail(std::uint32_t& value) noexcept;
    static std::uint32_t HashEctor(runtime::GuestMemory& memory,
                                   std::uint32_t address, std::uint32_t length,
                                   bool& valid) noexcept;

    UCode ucode_{UCode::BootRom};
    MailState mail_state_{MailState::BootHeader};
    std::uint16_t cpu_mail_high_{};
    std::uint32_t pending_boot_header_{};
    bool task_upload_header_pending_{};
    std::uint32_t pending_task_upload_header_{};
    std::uint32_t task_upload_ram_address_{};
    std::uint32_t task_upload_image_length_{};
    std::uint32_t task_upload_dmem_length_{};
    std::uint32_t task_upload_iram_address_{};
    std::uint32_t task_upload_start_pc_{};
    std::uint32_t task_upload_fields_{};
    std::uint32_t boot_ram_address_{};
    std::uint32_t boot_image_length_{};
    std::uint32_t boot_dmem_length_{};
    std::uint32_t boot_iram_address_{};
    std::uint32_t boot_start_pc_{};
    std::uint32_t microcode_hash_{};
    std::uint32_t command_list_words_{};
    std::uint32_t last_mail_{};
    std::uint32_t last_error_{};
    bool allow_unknown_boot_microcode_{};
    std::array<std::int32_t, 96> main_left_{};
    std::array<std::int32_t, 96> main_right_{};
    std::array<std::int32_t, 96> main_surround_{};
    std::uint16_t last_main_volume_{0x8000u};
    void SendToHost(std::int32_t start_volume, std::int32_t target_volume) noexcept;
    void* host_context_{};
    PcmSink host_sink_{};
    std::array<std::uint32_t, 256> list_voices_{}; // blocks of the last list
    std::uint32_t list_voice_count_{};
    AxLayout list_layout_{AxLayout::New};
    bool list_seen_{};
    bool holding_{}; // Continue(): volumes stay where the list left them
    std::uint64_t continued_blocks_{};
    std::array<MailSlot, 32> outgoing_{};
    std::size_t out_read_{};
    std::size_t out_count_{};
    WiiDspAxStats stats_{};
};

} // namespace double_rock::audio
