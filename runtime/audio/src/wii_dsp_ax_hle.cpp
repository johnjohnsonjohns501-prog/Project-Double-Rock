#include "double_rock/wii_dsp_ax_hle.hpp"

#include <limits>

#include <algorithm>
#include <cstdio>

namespace double_rock::audio {
namespace {
constexpr std::uint32_t kBootHeaderPrefix = 0x80F30000u;
constexpr std::uint32_t kBootHeaderMask = 0xFFFF0000u;
// MM9 WR9E's DSP task manager sends a second, task-level upload protocol
// after the DSP boot ROM is ready. These are the exact headers emitted by
// the retail helper at 0x8010E660.
constexpr std::uint32_t kTaskUploadHeaderPrefix = 0x80F40000u;
constexpr std::uint32_t kTaskUploadHeaderMask = 0xFFFF0000u;
constexpr std::uint32_t kTaskUploadRamAddress = 0x80F4A001u;
constexpr std::uint32_t kTaskUploadIramAddress = 0x80F4C002u;
constexpr std::uint32_t kTaskUploadImageLength = 0x80F4A002u;
constexpr std::uint32_t kTaskUploadDmemLength = 0x80F4B002u;
constexpr std::uint32_t kTaskUploadStartPc = 0x80F4D001u;
constexpr std::uint32_t kTaskUploadAllFields = 0x1Fu;
constexpr std::uint32_t kAxCommandListPrefix = 0xBABE0000u;
constexpr std::uint32_t kAxCommandListMask = 0xFFFF0000u;
constexpr std::uint32_t kMailResume = kDspTaskToDsp | 0u;
constexpr std::uint32_t kMailNewUCode = kDspTaskToDsp | 1u;
constexpr std::uint32_t kMailReset = kDspTaskToDsp | 2u;
constexpr std::uint32_t kMailContinue = kDspTaskToDsp | 3u;
constexpr std::uint32_t kMaxMicrocodeBytes = 0x10000u;
constexpr std::uint32_t kMaxCommandListWords = 0x2000u;
constexpr std::uint32_t kMaxCommands = 0x400u;
constexpr std::size_t kMailboxCapacity = 32u;
constexpr std::uint32_t kAxSamplesPerTask = 96u;
constexpr std::uint32_t kAxMaxVoiceChain = 256u;

constexpr std::uint32_t kPbNext = 0u;
constexpr std::uint32_t kPbSrcType = 4u;
constexpr std::uint32_t kPbMixControl = 6u;
constexpr std::uint32_t kPbRunning = 8u;
constexpr std::uint32_t kPbMixer = 10u;
constexpr std::uint32_t kPbVolNew = 53u;
constexpr std::uint32_t kPbVolOld = 58u;

std::uint32_t CanonicalAxAddress(std::uint32_t address) noexcept
{
    return (address & 0x1FFFFFFFu) | 0x80000000u;
}

std::int16_t ClampAxSample(std::int64_t value) noexcept
{
    if (value < -32768) return -32768;
    if (value > 32767) return 32767;
    return static_cast<std::int16_t>(value);
}

// Voices read the same few lines of memory over and over. Version 5.0: found
// through a table of the mixer's own, so that mixing can interrupt the game.
struct SoundPages {
    static constexpr std::uint32_t kPage = runtime::GuestMemory::kSoundPage;
    static constexpr std::uint32_t kSlots = 64u;
    std::uint32_t tags[kSlots];
    const std::uint8_t* pages[kSlots];
    void Forget() noexcept { std::fill_n(tags, kSlots, 1u); }
    const std::uint8_t* At(const runtime::GuestMemory& memory,
                           std::uint32_t address) noexcept {
        const std::uint32_t tag = address & ~(kPage - 1u);
        const std::uint32_t slot = (address / kPage) & (kSlots - 1u);
        if (tags[slot] != tag) {
            const std::uint8_t* page = memory.SoundPage(address);
            if (page == nullptr) return nullptr;
            pages[slot] = page;
            tags[slot] = tag;
        }
        return pages[slot] + (address - tag);
    }
};
// One mixer runs at a time. Emptied before each block of sound: what backs a
// page may have changed since.
SoundPages g_sound_pages;

bool ReadAx16(runtime::GuestMemory& memory, std::uint32_t address,
              std::uint16_t& value) noexcept
{
    if ((address & 1u) == 0u)
        if (const std::uint8_t* p = g_sound_pages.At(memory, address)) {
            value = static_cast<std::uint16_t>((p[0] << 8u) | p[1]);
            return true;
        }
    std::uint8_t bytes[2]{};
    if (!memory.ReadSoundBytes(address, bytes, 2u)) return false;
    value = static_cast<std::uint16_t>((bytes[0] << 8u) | bytes[1]);
    return true;
}

bool ReadAx8(runtime::GuestMemory& memory, std::uint32_t address,
             std::uint8_t& value) noexcept
{
    if (const std::uint8_t* p = g_sound_pages.At(memory, address)) {
        value = *p;
        return true;
    }
    return memory.ReadSoundBytes(address, &value, 1u);
}

bool ReadAxWord(runtime::GuestMemory& memory, std::uint32_t base,
                std::uint32_t word, std::uint16_t& value) noexcept
{
    if (word > (std::numeric_limits<std::uint32_t>::max() - base) / 2u)
        return false;
    return ReadAx16(memory, CanonicalAxAddress(base + word * 2u), value);
}

bool WriteAxWord(runtime::GuestMemory& memory, std::uint32_t base,
                 std::uint32_t word, std::uint16_t value) noexcept
{
    if (word > (std::numeric_limits<std::uint32_t>::max() - base) / 2u)
        return false;
    const std::uint8_t bytes[2] = {static_cast<std::uint8_t>(value >> 8u),
                                   static_cast<std::uint8_t>(value)};
    return memory.WriteBytesForGx(CanonicalAxAddress(base + word * 2u), bytes, 2u);
}

bool ReadAxLong(runtime::GuestMemory& memory, std::uint32_t base,
                std::uint32_t word, std::uint32_t& value) noexcept
{
    std::uint16_t hi = 0u, lo = 0u;
    return ReadAxWord(memory, base, word, hi) &&
           ReadAxWord(memory, base, word + 1u, lo) &&
           ((value = (static_cast<std::uint32_t>(hi) << 16u) | lo), true);
}

bool WriteAxLong(runtime::GuestMemory& memory, std::uint32_t base,
                 std::uint32_t word, std::uint32_t value) noexcept
{
    return WriteAxWord(memory, base, word, static_cast<std::uint16_t>(value >> 16u)) &&
           WriteAxWord(memory, base, word + 1u, static_cast<std::uint16_t>(value));
}

constexpr std::uint16_t kCmdSetup = 0x00u;
constexpr std::uint16_t kCmdAddToLr = 0x01u;
constexpr std::uint16_t kCmdSubToLr = 0x02u;
constexpr std::uint16_t kCmdAddSubToLr = 0x03u;
constexpr std::uint16_t kCmdProcess = 0x04u;
constexpr std::uint16_t kCmdMixAuxA = 0x05u;
constexpr std::uint16_t kCmdMixAuxB = 0x06u;
constexpr std::uint16_t kCmdMixAuxC = 0x07u;
constexpr std::uint16_t kCmdUploadAuxAMixLrsc = 0x08u;
constexpr std::uint16_t kCmdUploadAuxBMixLrsc = 0x09u;
constexpr std::uint16_t kCmdCompressor = 0x0Au;
constexpr std::uint16_t kCmdOutput = 0x0Bu;
constexpr std::uint16_t kCmdOutputDpl2 = 0x0Cu;
constexpr std::uint16_t kCmdWmOutput = 0x0Du;
constexpr std::uint16_t kCmdEnd = 0x0Eu;

bool IsAxHash(std::uint32_t hash) noexcept
{
    // Known standard AX ucode hashes used by retail GameCube/Wii titles.
    return hash == 0x4E8A8B21u || hash == 0x07F88145u ||
           hash == 0xE2136399u || hash == 0x3AD3B7ACu ||
           hash == 0x3DAF59B9u;
}

std::uint16_t DecodeOldCommand(std::uint16_t raw, bool& sets_pb) noexcept
{
    sets_pb = raw == kCmdProcess;
    if (sets_pb)
        return kCmdSetup;
    return raw > kCmdProcess ? static_cast<std::uint16_t>(raw - 1u) : raw;
}
} // namespace

void WiiDspAxHle::Reset() noexcept
{
    ucode_ = UCode::BootRom;
    mail_state_ = MailState::BootHeader;
    cpu_mail_high_ = 0u;
    pending_boot_header_ = 0u;
    task_upload_header_pending_ = false;
    pending_task_upload_header_ = 0u;
    task_upload_ram_address_ = 0u;
    task_upload_image_length_ = 0u;
    task_upload_dmem_length_ = 0u;
    task_upload_iram_address_ = 0u;
    task_upload_start_pc_ = 0u;
    task_upload_fields_ = 0u;
    boot_ram_address_ = 0u;
    boot_image_length_ = 0u;
    boot_dmem_length_ = 0u;
    boot_iram_address_ = 0u;
    boot_start_pc_ = 0u;
    microcode_hash_ = 0u;
    command_list_words_ = 0u;
    last_mail_ = 0u;
    last_error_ = 0u;
    outgoing_.fill(MailSlot{});
    out_read_ = 0u;
    out_count_ = 0u;
    stats_ = WiiDspAxStats{};
    main_left_.fill(0);
    main_right_.fill(0);
    main_surround_.fill(0);
    last_main_volume_ = 0x8000u;
    list_voice_count_ = 0u;
    list_seen_ = false;
}

void WiiDspAxHle::OnRegisterWrite(runtime::GuestMemory& memory,
                                  std::uint32_t address,
                                  std::uint16_t value) noexcept
{
    if (address == kDspControlStatus) {
        // GuestMemory only forwards reset/unhalt transitions, not every control
        // register write. The boot ROM begins a fresh mailbox session here.
        Reset();
        return;
    }
    if (address == kDspMailboxInHigh) {
        cpu_mail_high_ = value;
        return;
    }
    if (address == kDspMailboxInLow) {
        const std::uint32_t mail =
            (static_cast<std::uint32_t>(cpu_mail_high_) << 16u) | value;
        ++stats_.cpu_mails_received;
        stats_.last_cpu_mail = mail;
        if (stats_.cpu_mails_received <= 64u) {
            std::fprintf(stderr,
                         "MM9_DSP_CPU_MAIL n=%llu value=%08X ucode=%u state=%u "
                         "task_header_pending=%u task_header=%08X fields=%02X\n",
                         static_cast<unsigned long long>(stats_.cpu_mails_received),
                         static_cast<unsigned>(mail),
                         static_cast<unsigned>(ucode_),
                         static_cast<unsigned>(mail_state_),
                         task_upload_header_pending_ ? 1u : 0u,
                         static_cast<unsigned>(pending_task_upload_header_),
                         static_cast<unsigned>(task_upload_fields_));
        }
        ProcessCpuMail(memory, mail);

        // The DSP consumes a CPU->DSP mailbox message as soon as the low
        // half arrives. On Wii, bit 15 of DSP_MBOX_IN_H is the mailbox-full
        // status, not part of the payload once the DSP has accepted the mail.
        // The guest polls this bit after sending its boot-ROM header (MM9
        // waits here before sending the header's value word). Clear only that
        // status bit and preserve the remaining high-word payload. Write16
        // routes the update back through this observer; the high-half case
        // only refreshes cpu_mail_high_ and does not recurse into mail parsing.
        (void)memory.Write16(kDspMailboxInHigh,
            static_cast<std::uint16_t>(cpu_mail_high_ & 0x7FFFu));
    }
}

bool WiiDspAxHle::ReadRegister(std::uint32_t address,
                               std::uint16_t& value) noexcept
{
    if (address == kDspMailboxOutHigh) {
        ++stats_.dsp_out_high_reads;
        if (out_count_ == 0u) {
            ++stats_.dsp_out_empty_high_reads;
            if (stats_.dsp_out_high_reads <= 64u) {
                std::fprintf(stderr,
                             "MM9_DSP_OUT_HIGH n=%llu pending=0 value=0000\n",
                             static_cast<unsigned long long>(stats_.dsp_out_high_reads));
            }
            return false;
        }
        const std::uint32_t mail = outgoing_[out_read_].value;
        value = static_cast<std::uint16_t>((mail >> 16u) | 0x8000u);
        if (stats_.dsp_out_high_reads <= 64u) {
            std::fprintf(stderr,
                         "MM9_DSP_OUT_HIGH n=%llu pending=1 value=%04X queue=%zu\n",
                         static_cast<unsigned long long>(stats_.dsp_out_high_reads),
                         static_cast<unsigned>(value), out_count_);
        }
        return true;
    }
    if (address == kDspMailboxOutLow) {
        std::uint32_t mail = 0u;
        if (!PopMail(mail))
            return false;
        value = static_cast<std::uint16_t>(mail);
        return true;
    }
    return false;
}

bool WiiDspAxHle::SelectMicrocodeFromHash(std::uint32_t hash) noexcept
{
    microcode_hash_ = hash;
    if (!IsAxHash(hash)) {
        ucode_ = UCode::Unsupported;
        mail_state_ = MailState::BootHeader;
        ++stats_.unsupported_microcodes;
        last_error_ = hash;
        return false;
    }
    ucode_ = UCode::Ax;
    mail_state_ = MailState::AxWaitSize;
    ++stats_.ax_microcodes_selected;
    return PushMail(kDspInit, true);
}

void WiiDspAxHle::ProcessCpuMail(runtime::GuestMemory& memory,
                                std::uint32_t mail) noexcept
{
    // The retail WR9E task manager uses 0x80F4 header/value pairs to load and
    // start the current DSP task. This protocol is distinct from the boot-ROM
    // 0x80F3 upload handled below. It must be recognized before UCode routing:
    // the AX HLE is responsible for completing this task-start handshake even
    // when the uploaded task image itself is title-specific.
    if (task_upload_header_pending_) {
        ProcessTaskUploadValue(memory, mail);
        return;
    }
    if ((mail & kTaskUploadHeaderMask) == kTaskUploadHeaderPrefix) {
        if (mail == kTaskUploadRamAddress) {
            // A new task upload always starts with its source-address pair;
            // do not combine a partial prior transfer with this one.
            task_upload_fields_ = 0u;
            task_upload_ram_address_ = 0u;
            task_upload_image_length_ = 0u;
            task_upload_dmem_length_ = 0u;
            task_upload_iram_address_ = 0u;
            task_upload_start_pc_ = 0u;
        }
        pending_task_upload_header_ = mail;
        task_upload_header_pending_ = true;
        return;
    }

    if (ucode_ == UCode::BootRom) {
        ProcessBootRomMail(memory, mail);
    } else if (ucode_ == UCode::Ax) {
        ProcessAxMail(memory, mail);
    } else {
        // Unknown microcode is intentionally not acknowledged as AX. A later
        // reset/new-ucode sequence can return the DSP to its boot ROM state.
        if (mail == kMailReset || mail == kMailNewUCode) {
            ProcessAxTaskMail(mail);
        }
    }
}

void WiiDspAxHle::ProcessTaskUploadValue(runtime::GuestMemory& memory,
                                        std::uint32_t value) noexcept
{
    const std::uint32_t header = pending_task_upload_header_;
    pending_task_upload_header_ = 0u;
    task_upload_header_pending_ = false;

    switch (header) {
    case kTaskUploadRamAddress:
        task_upload_ram_address_ = value;
        task_upload_fields_ |= 1u << 0u;
        break;
    case kTaskUploadIramAddress:
        task_upload_iram_address_ = value & 0xFFFFu;
        task_upload_fields_ |= 1u << 1u;
        break;
    case kTaskUploadImageLength:
        task_upload_image_length_ = value;
        task_upload_fields_ |= 1u << 2u;
        break;
    case kTaskUploadDmemLength:
        task_upload_dmem_length_ = value & 0xFFFFu;
        task_upload_fields_ |= 1u << 3u;
        break;
    case kTaskUploadStartPc:
        task_upload_start_pc_ = value & 0xFFFFu;
        task_upload_fields_ |= 1u << 4u;
        break;
    default:
        ++stats_.task_uploads_rejected;
        last_error_ = header;
        task_upload_fields_ = 0u;
        return;
    }

    if (header != kTaskUploadStartPc)
        return;

    // The five pairs above are the exact parameter order emitted by
    // fn_8010E660: source, IRAM destination, image length, DMEM length,
    // and entry PC. Validate the source span before acknowledging task start.
    bool image_readable = false;
    const std::uint32_t image_hash = HashEctor(
        memory, task_upload_ram_address_, task_upload_image_length_,
        image_readable);
    const bool valid = task_upload_fields_ == kTaskUploadAllFields &&
        task_upload_ram_address_ != 0u && image_readable &&
        task_upload_image_length_ != 0u &&
        task_upload_image_length_ <= kMaxMicrocodeBytes &&
        task_upload_image_length_ <= 0x10000u - task_upload_iram_address_;

    task_upload_fields_ = 0u;
    if (!valid) {
        ++stats_.task_uploads_rejected;
        last_error_ = task_upload_ram_address_;
        return;
    }

    // The uploaded task is driven through the AX task/mail protocol implemented
    // below. The DSP core itself is not executed; the HLE announces task-ready
    // using the same interrupting DSP_INIT mail the retail task manager waits
    // for at fn_8010B8F4's completion callback.
    microcode_hash_ = image_hash;
    ucode_ = UCode::Ax;
    mail_state_ = MailState::AxWaitSize;
    last_error_ = 0u;
    ++stats_.task_uploads_completed;
    (void)PushMail(kDspInit, true);
}

void WiiDspAxHle::ProcessBootRomMail(runtime::GuestMemory& memory,
                                    std::uint32_t mail) noexcept
{
    if (mail_state_ == MailState::BootHeader) {
        if ((mail & kBootHeaderMask) == kBootHeaderPrefix) {
            pending_boot_header_ = mail;
            mail_state_ = MailState::BootValue;
        } else {
            (void)PushMail(0xFEEE0000u | (mail & 0xFFFFu));
            last_error_ = mail;
        }
        return;
    }

    const std::uint32_t header = pending_boot_header_;
    pending_boot_header_ = 0u;
    mail_state_ = MailState::BootHeader;
    switch (header) {
    case 0x80F3A001u: boot_ram_address_ = mail; break;
    case 0x80F3A002u: boot_image_length_ = mail & 0xFFFFu; break;
    case 0x80F3B002u: boot_dmem_length_ = mail & 0xFFFFu; break;
    case 0x80F3C002u: boot_iram_address_ = mail & 0xFFFFu; break;
    case 0x80F3D001u:
        boot_start_pc_ = mail & 0xFFFFu;
        (void)LoadUploadedMicrocode(memory);
        break;
    default:
        last_error_ = header;
        break;
    }
}

bool WiiDspAxHle::LoadUploadedMicrocode(runtime::GuestMemory& memory) noexcept
{
    ++stats_.microcode_uploads;
    bool valid = false;
    microcode_hash_ = HashEctor(memory, boot_ram_address_, boot_image_length_, valid);
    if (!valid || boot_image_length_ == 0u ||
        boot_image_length_ > kMaxMicrocodeBytes) {
        ++stats_.unsupported_microcodes;
        last_error_ = boot_ram_address_;
        ucode_ = UCode::Unsupported;
        return false;
    }
    if (!IsAxHash(microcode_hash_) && allow_unknown_boot_microcode_) {
        // WR9E first uploads a title-specific DSP bootstrap image. The HLE
        // does not execute its instructions; it models the standard AX task
        // mailbox contract used by the subsequent 0x80F4 task upload. Rejecting
        // this valid image solely because its hash is not in the common AX list
        // leaves the retail DSP scheduler's initial task permanently queued.
        ucode_ = UCode::Ax;
        mail_state_ = MailState::AxWaitSize;
        last_error_ = 0u;
        ++stats_.ax_microcodes_selected;
        ++stats_.unknown_boot_microcodes_accepted;
        return PushMail(kDspInit, true);
    }
    return SelectMicrocodeFromHash(microcode_hash_);
}

void WiiDspAxHle::ProcessAxMail(runtime::GuestMemory& memory,
                               std::uint32_t mail) noexcept
{
    switch (mail_state_) {
    case MailState::AxWaitSize:
        if ((mail & kAxCommandListMask) == kAxCommandListPrefix) {
            command_list_words_ = mail & 0xFFFFu;
            if (command_list_words_ == 0u ||
                command_list_words_ > kMaxCommandListWords) {
                ++stats_.command_lists_rejected;
                last_error_ = command_list_words_;
                mail_state_ = MailState::AxWaitTask;
                return;
            }
            mail_state_ = MailState::AxWaitAddress;
        } else {
            ProcessAxTaskMail(mail);
        }
        break;
    case MailState::AxWaitAddress: {
        ++stats_.command_lists_received;
        ScanResult scan{};
        g_sound_pages.Forget();
        if (!FindCommandListLayout(memory, mail, command_list_words_, scan)) {
            ++stats_.command_lists_rejected;
            last_error_ = mail;
            mail_state_ = MailState::AxWaitTask;
            return;
        }
        ++stats_.command_lists_accepted;
        stats_.commands_scanned += scan.commands;
        stats_.output_commands += scan.outputs;
        stats_.process_commands_scanned += scan.processes;
        // Consume the command-list address before publishing responses. If the
        // fixed mailbox fills, do not reinterpret the next task mail as an address.
        mail_state_ = MailState::AxWaitTask;
        const std::uint32_t words = command_list_words_;
        command_list_words_ = 0u;
        if (!ExecuteCommandList(memory, mail, words, scan.layout)) {
            ++stats_.command_lists_rejected;
            last_error_ = mail;
            return;
        }
        (void)PushMail(kDspYield, true);
        break;
    }
    case MailState::AxWaitTask:
        ProcessAxTaskMail(mail);
        break;
    default:
        mail_state_ = MailState::AxWaitSize;
        break;
    }
}

void WiiDspAxHle::ProcessAxTaskMail(std::uint32_t mail) noexcept
{
    switch (mail) {
    case kMailResume:
        ++stats_.task_resumes;
        (void)PushMail(kDspResume, true);
        mail_state_ = MailState::AxWaitSize;
        break;
    case kMailNewUCode:
        ucode_ = UCode::BootRom;
        mail_state_ = MailState::BootHeader;
        pending_boot_header_ = 0u;
        break;
    case kMailReset:
        ++stats_.task_resets;
        (void)PushMail(kDspDone, true);
        ucode_ = UCode::BootRom;
        mail_state_ = MailState::BootHeader;
        pending_boot_header_ = 0u;
        break;
    case kMailContinue:
        mail_state_ = MailState::AxWaitSize;
        break;
    default:
        last_error_ = mail;
        break;
    }
}

bool WiiDspAxHle::SetupMixBuffers(runtime::GuestMemory& memory,
                                      std::uint32_t address) noexcept
{
    main_left_.fill(0);
    main_right_.fill(0);
    main_surround_.fill(0);
    if (address == 0u)
        return true;
    const std::uint32_t base = CanonicalAxAddress(address);
    for (std::uint32_t bus = 0u; bus < 3u; ++bus) {
        std::uint16_t hi = 0u, lo = 0u, delta_word = 0u;
        const std::uint32_t at = base + bus * 6u;
        if (!memory.Read16(at, hi) || !memory.Read16(at + 2u, lo) ||
            !memory.Read16(at + 4u, delta_word)) {
            ++stats_.audio_memory_faults;
            return false;
        }
        const std::int32_t initial = static_cast<std::int32_t>(
            (static_cast<std::uint32_t>(hi) << 16u) | lo);
        const std::int32_t delta = static_cast<std::int16_t>(delta_word);
        std::array<std::int32_t, kAxSamplesPerTask>& buffer =
            bus == 0u ? main_left_ : (bus == 1u ? main_right_ : main_surround_);
        for (std::uint32_t i = 0u; i < kAxSamplesPerTask; ++i)
            buffer[i] = initial + static_cast<std::int32_t>(i) * delta;
    }
    return true;
}

bool WiiDspAxHle::ProcessVoice(runtime::GuestMemory& memory,
                               std::uint32_t parameter_block,
                               AxLayout layout) noexcept
{
    if (parameter_block == 0u || (parameter_block & 1u) != 0u)
        return false;
    const std::uint32_t pb = CanonicalAxAddress(parameter_block);
    ++stats_.parameter_blocks_seen;
    stats_.last_parameter_block = pb;
    bool known_parameter_block = false;
    for (std::uint32_t i = 0u; i < stats_.parameter_block_address_count; ++i) {
        if (stats_.parameter_block_addresses[i] == pb) {
            known_parameter_block = true;
            break;
        }
    }
    if (!known_parameter_block) {
        if (stats_.parameter_block_address_count <
            stats_.parameter_block_addresses.size()) {
            stats_.parameter_block_addresses[stats_.parameter_block_address_count++] = pb;
        } else {
            ++stats_.parameter_block_address_overflow;
        }
    }
    // The older microcode inserts a five-word updates block before the
    // envelope; new AX keeps the envelope at word 53.
    const std::uint32_t vol_offset = layout == AxLayout::Old
        ? kPbVolOld : kPbVolNew;
    std::uint16_t running = 0u, source_type = 0u, format = 0u;
    std::uint16_t volume = 0u, volume_delta_word = 0u;
    std::uint16_t looping = 0u, pred_scale = 0u;
    std::uint32_t start = 0u, end = 0u, current = 0u, ratio = 0u;
    std::uint16_t fraction = 0u;
    if (!ReadAxWord(memory, pb, kPbRunning, running)) {
        ++stats_.parameter_block_read_failures;
        return false;
    }
    stats_.last_parameter_running = running;
    if (running != 1u) {
        ++stats_.parameter_blocks_inactive;
        return true;
    }
    ++stats_.parameter_blocks_running;
    if (!ReadAxWord(memory, pb, kPbSrcType, source_type) ||
        !ReadAxWord(memory, pb, vol_offset + 3u, format) ||
        !ReadAxWord(memory, pb, vol_offset, volume) ||
        !ReadAxWord(memory, pb, vol_offset + 1u, volume_delta_word) ||
        !ReadAxWord(memory, pb, vol_offset + 2u, looping) ||
        !ReadAxLong(memory, pb, vol_offset + 4u, start) ||
        !ReadAxLong(memory, pb, vol_offset + 6u, end) ||
        !ReadAxLong(memory, pb, vol_offset + 8u, current) ||
        !ReadAxWord(memory, pb, vol_offset + 27u, pred_scale) ||
        !ReadAxLong(memory, pb, vol_offset + 30u, ratio) ||
        !ReadAxWord(memory, pb, vol_offset + 32u, fraction)) {
        ++stats_.parameter_block_read_failures;
        ++stats_.audio_memory_faults;
        return false;
    }
    stats_.last_parameter_source_type = source_type;

    std::array<std::int16_t, 16> coefficients{};
    for (std::uint32_t i = 0u; i < coefficients.size(); ++i) {
        std::uint16_t value = 0u;
        if (!ReadAxWord(memory, pb, vol_offset + 10u + i, value)) {
            ++stats_.audio_memory_faults;
            return false;
        }
        coefficients[i] = static_cast<std::int16_t>(value);
    }

    std::int16_t yn1 = 0, yn2 = 0;
    std::uint16_t temp = 0u;
    if (!ReadAxWord(memory, pb, vol_offset + 28u, temp)) return false;
    yn1 = static_cast<std::int16_t>(temp);
    if (!ReadAxWord(memory, pb, vol_offset + 29u, temp)) return false;
    yn2 = static_cast<std::int16_t>(temp);

    bool sample_fault = false;
    // DR-151: the sample at `stop` is not played. Reading one or two too many
    // made MM9's 91-sample loops 93 long: flat, with a step in every cycle.
    const std::uint32_t stop = end + (format == 0x0019u ? 0u : 1u);
    // 6.0: a one-shot sound that ends stops, and its position moves to the loop
    // address, as the sound chip's own address counter does. The games point
    // that address at a silent buffer and call a sound finished only when the
    // position is in there; left at the end, MM10's shop waited for its opening
    // sound for ever.
    auto finish_voice = [&]() noexcept {
        (void)WriteAxWord(memory, pb, kPbRunning, 0u);
        running = 0u;
        current = start;
    };
    auto read_sample = [&]() noexcept -> std::int16_t {
        if (running == 0u) return 0;
        if (current >= stop && end != 0u) {
            if (looping != 0u) {
                current = start;
                if (!ReadAxWord(memory, pb, vol_offset + 37u, pred_scale)) {
                    sample_fault = true;
                    return 0;
                }
                std::uint16_t stream = 0u;
                if (!ReadAxWord(memory, pb, 9u, stream)) {
                    sample_fault = true;
                    return 0;
                }
                if (stream != 1u) {
                    std::uint16_t a = 0u, b = 0u;
                    if (!ReadAxWord(memory, pb, vol_offset + 38u, a) ||
                        !ReadAxWord(memory, pb, vol_offset + 39u, b)) {
                        sample_fault = true;
                        return 0;
                    }
                    yn1 = static_cast<std::int16_t>(a);
                    yn2 = static_cast<std::int16_t>(b);
                }
            } else {
                finish_voice();
                return 0;
            }
        }

        std::int16_t decoded = 0;
        if (format == 0x000Au) { // PCM16, current is a sample index.
            std::uint16_t raw = 0u;
            const std::uint64_t byte_address = static_cast<std::uint64_t>(current) * 2u;
            if (byte_address > 0x1FFFFFFFu ||
                !ReadAx16(memory, CanonicalAxAddress(static_cast<std::uint32_t>(byte_address)), raw)) {
                sample_fault = true;
                return 0;
            }
            decoded = static_cast<std::int16_t>(raw);
            ++current;
        } else if (format == 0x0019u) { // PCM8, signed high byte.
            std::uint8_t raw = 0u;
            if (current > 0x1FFFFFFFu ||
                !ReadAx8(memory, CanonicalAxAddress(current), raw)) {
                sample_fault = true;
                return 0;
            }
            decoded = static_cast<std::int16_t>(static_cast<std::int8_t>(raw)) * 256;
            ++current;
        } else if (format == 0x0000u) { // Nintendo DSP ADPCM.
            if ((current & 15u) == 0u) {
                std::uint8_t header = 0u;
                const std::uint32_t header_address = current >> 1u;
                if (!ReadAx8(memory, CanonicalAxAddress(header_address), header)) {
                    sample_fault = true;
                    return 0;
                }
                pred_scale = header;
                current += 2u;
            }
            std::uint8_t packed = 0u;
            if (!ReadAx8(memory, CanonicalAxAddress(current >> 1u), packed)) {
                sample_fault = true;
                return 0;
            }
            std::int32_t nibble = (current & 1u) != 0u
                ? static_cast<std::int32_t>(packed & 0x0Fu)
                : static_cast<std::int32_t>(packed >> 4u);
            if (nibble >= 8) nibble -= 16;
            const std::uint32_t coefficient_index = (pred_scale >> 4u) & 7u;
            const std::int32_t scale = 1 << (pred_scale & 0x0Fu);
            const std::int32_t c1 = coefficients[coefficient_index * 2u];
            const std::int32_t c2 = coefficients[coefficient_index * 2u + 1u];
            const std::int32_t predictor = (0x400 + c1 * yn1 + c2 * yn2) >> 11;
            decoded = ClampAxSample(static_cast<std::int64_t>(scale) * nibble + predictor);
            yn2 = yn1;
            yn1 = decoded;
            ++current;
        } else {
            // Unsupported sample encodings do not fabricate PCM or invalidate
            // the remainder of the command list.
            return 0;
        }

        if (end != 0u && current >= stop && looping == 0u) {
            finish_voice();
        }
        return decoded;
    };

    std::array<std::int16_t, kAxSamplesPerTask> samples{};
    std::array<std::int16_t, 4> last_samples{};
    for (std::uint32_t i = 0u; i < last_samples.size(); ++i) {
        std::uint16_t value = 0u;
        if (!ReadAxWord(memory, pb, vol_offset + 33u + i, value)) {
            ++stats_.audio_memory_faults;
            return false;
        }
        last_samples[i] = static_cast<std::int16_t>(value);
    }

    std::uint32_t phase = fraction;
    if (source_type == 2u) {
        for (std::uint32_t i = 0u; i < kAxSamplesPerTask; ++i) {
            samples[i] = read_sample();
            if (samples[i] != 0) ++stats_.voice_source_nonzero_samples;
        }
        for (std::uint32_t i = 0u; i < last_samples.size(); ++i)
            last_samples[i] = samples[kAxSamplesPerTask - last_samples.size() + i];
    } else {
        std::array<std::int16_t, 4> history = last_samples;
        std::uint32_t history_index = 0u;
        for (std::uint32_t i = 0u; i < kAxSamplesPerTask; ++i) {
            const std::uint64_t accumulated = static_cast<std::uint64_t>(phase) + ratio;
            std::uint32_t advances = static_cast<std::uint32_t>(accumulated >> 16u);
            phase = static_cast<std::uint32_t>(accumulated & 0xFFFFu);
            // Prevent malformed sample-rate ratios from turning a single
            // output task into unbounded work. Normal AX ratios are small.
            if (advances > 64u) {
                ++stats_.audio_memory_faults;
                return false;
            }
            while (advances-- != 0u) {
                history[history_index++ & 3u] = read_sample();
                if (sample_fault) {
                    ++stats_.audio_memory_faults;
                    return false;
                }
            }
            const std::int32_t s0 = history[history_index & 3u];
            const std::int32_t s1 = history[(history_index + 1u) & 3u];
            samples[i] = ClampAxSample(
                (static_cast<std::int64_t>(s0) * (0x10000u - phase) +
                 static_cast<std::int64_t>(s1) * phase) >> 16u);
            if (phase == 0u) {
                samples[i] = history[history_index & 3u];
            }
            if (samples[i] != 0) ++stats_.voice_source_nonzero_samples;
        }
        for (std::uint32_t i = 0u; i < last_samples.size(); ++i)
            last_samples[i] = history[(history_index - last_samples.size() + i) & 3u];
    }

    const std::int16_t volume_delta =
        holding_ ? std::int16_t{0} : static_cast<std::int16_t>(volume_delta_word);
    for (std::uint32_t i = 0u; i < kAxSamplesPerTask; ++i) {
        samples[i] = ClampAxSample((static_cast<std::int64_t>(samples[i]) * volume) >> 15u);
        volume = static_cast<std::uint16_t>(volume + volume_delta);
        if (sample_fault) {
            ++stats_.audio_memory_faults;
            return false;
        }
    }

    // AX PBs can request a single-pole low-pass filter. Coefficients and the
    // previous output are retained in the parameter block across DSP tasks.
    std::uint16_t lpf_enabled = 0u;
    if (!ReadAxWord(memory, pb, vol_offset + 40u, lpf_enabled)) {
        ++stats_.audio_memory_faults;
        return false;
    }
    if (lpf_enabled != 0u) {
        std::uint16_t yn_word = 0u, a0_word = 0u, b0_word = 0u;
        if (!ReadAxWord(memory, pb, vol_offset + 41u, yn_word) ||
            !ReadAxWord(memory, pb, vol_offset + 42u, a0_word) ||
            !ReadAxWord(memory, pb, vol_offset + 43u, b0_word)) {
            ++stats_.audio_memory_faults;
            return false;
        }
        std::int32_t yn = static_cast<std::int16_t>(yn_word);
        const std::int32_t a0 = a0_word;
        const std::int32_t b0 = static_cast<std::int16_t>(b0_word);
        for (auto& sample : samples) {
            yn = ClampAxSample((static_cast<std::int64_t>(a0) * sample +
                                static_cast<std::int64_t>(b0) * yn) >> 15u);
            sample = static_cast<std::int16_t>(yn);
        }
        if (!WriteAxWord(memory, pb, vol_offset + 41u,
                         static_cast<std::uint16_t>(yn))) {
            ++stats_.audio_memory_faults;
            return false;
        }
    }

    // New AX layouts may enable a second-order biquad. The older layout
    // carries the same offsets for unrelated data, so it is deliberately skipped.
    if (layout == AxLayout::New) {
        std::uint16_t biquad_enabled = 0u;
        if (!ReadAxWord(memory, pb, vol_offset + 44u, biquad_enabled)) {
            ++stats_.audio_memory_faults;
            return false;
        }
        if (biquad_enabled != 0u) {
            std::uint16_t state_words[9]{};
            for (std::uint32_t i = 0u; i < 9u; ++i) {
                if (!ReadAxWord(memory, pb, vol_offset + 45u + i, state_words[i])) {
                    ++stats_.audio_memory_faults;
                    return false;
                }
            }
            std::int32_t xn1 = static_cast<std::int16_t>(state_words[0]);
            std::int32_t xn2 = static_cast<std::int16_t>(state_words[1]);
            std::int32_t yn1b = static_cast<std::int16_t>(state_words[2]);
            std::int32_t yn2b = static_cast<std::int16_t>(state_words[3]);
            const std::int32_t b0 = static_cast<std::int16_t>(state_words[4]);
            const std::int32_t b1 = static_cast<std::int16_t>(state_words[5]);
            const std::int32_t b2 = static_cast<std::int16_t>(state_words[6]);
            const std::int32_t a1 = static_cast<std::int16_t>(state_words[7]);
            const std::int32_t a2 = static_cast<std::int16_t>(state_words[8]);
            for (auto& sample : samples) {
                const std::int32_t x0 = sample;
                std::int64_t acc = static_cast<std::int64_t>(b0) * x0 +
                    static_cast<std::int64_t>(b1) * xn1 +
                    static_cast<std::int64_t>(b2) * xn2 +
                    static_cast<std::int64_t>(a1) * yn1b +
                    static_cast<std::int64_t>(a2) * yn2b;
                acc *= 4;
                acc += (acc & 0x10000) != 0 ? 0x8000 : 0x7FFF;
                const std::int32_t y0 = ClampAxSample(acc >> 16u);
                xn2 = xn1; yn2b = yn1b; xn1 = x0; yn1b = y0;
                sample = static_cast<std::int16_t>(y0);
            }
            const std::int32_t final_state[4] = {xn1, xn2, yn1b, yn2b};
            for (std::uint32_t i = 0u; i < 4u; ++i) {
                if (!WriteAxWord(memory, pb, vol_offset + 45u + i,
                                 static_cast<std::uint16_t>(final_state[i]))) {
                    ++stats_.audio_memory_faults;
                    return false;
                }
            }
        }
    }

    // Main left/right buses are the first two AX mixer slots. Aux buses are
    // accepted by the parser but are not mixed by this first-pass backend.
    std::uint32_t mix_control = 0u;
    if (!ReadAxLong(memory, pb, kPbMixControl, mix_control)) {
        ++stats_.parameter_block_read_failures;
        ++stats_.audio_memory_faults;
        return false;
    }
    stats_.last_parameter_mix_control = mix_control;
    constexpr std::uint32_t kMainMixSlots[3] = {0u, 1u, 8u};
    constexpr std::uint32_t kMainMixBuffers[3] = {0u, 1u, 2u};
    constexpr std::uint32_t kMainMixEnableBits[3] = {0x00000001u, 0x00000002u, 0x00000008u};
    constexpr std::uint32_t kMainMixRampBits[3] = {0x00000004u, 0x00000004u, 0x00000010u};
    std::array<std::array<std::int32_t, kAxSamplesPerTask>*, 3> destinations{{
        &main_left_, &main_right_, &main_surround_}};
    for (std::uint32_t channel = 0u; channel < 3u; ++channel) {
        const std::uint32_t slot = kMainMixSlots[channel];
        const std::uint32_t enable_bit = kMainMixEnableBits[channel];
        const std::uint32_t ramp_bit = kMainMixRampBits[channel];
        if ((mix_control & (enable_bit | ramp_bit)) == 0u)
            continue;
        std::uint16_t mix_volume = 0u, mix_delta_word = 0u;
        const std::uint32_t mixer_word = kPbMixer + slot * 2u;
        if (!ReadAxWord(memory, pb, mixer_word, mix_volume) ||
            !ReadAxWord(memory, pb, mixer_word + 1u, mix_delta_word)) {
            ++stats_.audio_memory_faults;
            return false;
        }
        const std::int16_t mix_delta = !holding_ && (mix_control & ramp_bit) != 0u
            ? static_cast<std::int16_t>(mix_delta_word) : 0;
        auto& destination = *destinations[kMainMixBuffers[channel]];
        for (std::uint32_t i = 0u; i < kAxSamplesPerTask; ++i) {
            destination[i] += static_cast<std::int32_t>(
                (static_cast<std::int64_t>(samples[i]) * mix_volume) >> 15u);
            mix_volume = static_cast<std::uint16_t>(mix_volume + mix_delta);
        }
        if (!WriteAxWord(memory, pb, mixer_word, mix_volume)) {
            ++stats_.audio_memory_faults;
            return false;
        }
        const std::uint32_t dpop_word = channel == 0u ? 41u : (channel == 1u ? 45u : 49u);
        if (!WriteAxWord(memory, pb, dpop_word,
                         static_cast<std::uint16_t>(samples.back()))) {
            ++stats_.audio_memory_faults;
            return false;
        }
    }

    // Preserve state used by the next DSP task.
    if (!WriteAxWord(memory, pb, vol_offset, volume) ||
        !WriteAxLong(memory, pb, vol_offset + 8u, current) ||
        !WriteAxWord(memory, pb, vol_offset + 27u, pred_scale) ||
        !WriteAxWord(memory, pb, vol_offset + 28u, static_cast<std::uint16_t>(yn1)) ||
        !WriteAxWord(memory, pb, vol_offset + 29u, static_cast<std::uint16_t>(yn2)) ||
        !WriteAxWord(memory, pb, vol_offset + 32u, static_cast<std::uint16_t>(phase)) ||
        !WriteAxWord(memory, pb, vol_offset + 33u, static_cast<std::uint16_t>(last_samples[0])) ||
        !WriteAxWord(memory, pb, vol_offset + 34u, static_cast<std::uint16_t>(last_samples[1])) ||
        !WriteAxWord(memory, pb, vol_offset + 35u, static_cast<std::uint16_t>(last_samples[2])) ||
        !WriteAxWord(memory, pb, vol_offset + 36u, static_cast<std::uint16_t>(last_samples[3]))) {
        ++stats_.audio_memory_faults;
        return false;
    }
    ++stats_.voices_mixed;
    return true;
}

bool WiiDspAxHle::WriteMainOutput(runtime::GuestMemory& memory,
                                  std::uint32_t lr_address,
                                  std::uint32_t surround_address,
                                  std::uint16_t volume) noexcept
{
    const std::uint32_t lr = CanonicalAxAddress(lr_address);
    const std::uint32_t surround = surround_address != 0u
        ? CanonicalAxAddress(surround_address) : 0u;
    const std::int32_t start_volume = last_main_volume_;
    const std::int32_t target_volume = volume;
    for (std::uint32_t i = 0u; i < kAxSamplesPerTask; ++i) {
        const std::int32_t ramped = start_volume +
            ((target_volume - start_volume) * static_cast<std::int32_t>(i + 1u)) /
            static_cast<std::int32_t>(kAxSamplesPerTask);
        const std::int16_t right = ClampAxSample(
            (static_cast<std::int64_t>(main_right_[i]) * ramped) >> 15u);
        const std::int16_t left = ClampAxSample(
            (static_cast<std::int64_t>(main_left_[i]) * ramped) >> 15u);
        const std::uint32_t at = lr + i * 4u;
        // Wii AI buffers are big-endian right, then left.
        if (!memory.Write16(at, static_cast<std::uint16_t>(right)) ||
            !memory.Write16(at + 2u, static_cast<std::uint16_t>(left))) {
            ++stats_.audio_memory_faults;
            return false;
        }
        if (right != 0) ++stats_.output_nonzero_samples;
        if (left != 0) ++stats_.output_nonzero_samples;
        if (surround != 0u &&
            !memory.Write32(surround + i * 4u,
                            static_cast<std::uint32_t>(main_surround_[i]))) {
            ++stats_.audio_memory_faults;
            return false;
        }
    }
    SendToHost(start_volume, target_volume);
    last_main_volume_ = volume;
    ++stats_.output_blocks_written;
    stats_.output_samples_written += kAxSamplesPerTask;
    return PushMail(kDspSync, true);
}

void WiiDspAxHle::SendToHost(std::int32_t start_volume,
                             std::int32_t target_volume) noexcept
{
    if (host_sink_ == nullptr) return;
    std::array<std::int16_t, kAxSamplesPerTask * 2u> pcm{};
    for (std::uint32_t i = 0u; i < kAxSamplesPerTask; ++i) {
        const std::int32_t volume = start_volume +
            ((target_volume - start_volume) * static_cast<std::int32_t>(i + 1u)) /
            static_cast<std::int32_t>(kAxSamplesPerTask);
        pcm[i * 2u] = ClampAxSample(
            (static_cast<std::int64_t>(main_left_[i]) * volume) >> 15u);
        pcm[i * 2u + 1u] = ClampAxSample(
            (static_cast<std::int64_t>(main_right_[i]) * volume) >> 15u);
    }
    host_sink_(host_context_, pcm.data(), kAxSamplesPerTask, kAudioSampleRate);
}

bool WiiDspAxHle::Continue(runtime::GuestMemory& memory) noexcept
{
    if (!list_seen_ || host_sink_ == nullptr) return false;
    g_sound_pages.Forget();
    main_left_.fill(0);
    main_right_.fill(0);
    main_surround_.fill(0);
    holding_ = true;
    for (std::uint32_t i = 0u; i < list_voice_count_; ++i)
        (void)ProcessVoice(memory, list_voices_[i], list_layout_);
    holding_ = false;
    SendToHost(last_main_volume_, last_main_volume_);
    ++continued_blocks_;
    return true;
}

bool WiiDspAxHle::ExecuteCommandList(runtime::GuestMemory& memory,
                                     std::uint32_t address,
                                     std::uint32_t word_count,
                                     AxLayout layout) noexcept
{
    std::uint32_t index = 0u;
    std::uint32_t current_pb = 0u;
    std::uint32_t command_count = 0u;
    g_sound_pages.Forget();
    list_voice_count_ = 0u;
    list_layout_ = layout;
    list_seen_ = true;
    while (index < word_count && command_count++ < kMaxCommands) {
        std::uint16_t raw = 0u;
        if (!ReadAxWord(memory, address, index++, raw)) {
            ++stats_.audio_memory_faults;
            return false;
        }
        bool sets_pb = false;
        const std::uint16_t command = layout == AxLayout::Old
            ? DecodeOldCommand(raw, sets_pb) : raw;
        if (sets_pb) {
            std::uint16_t hi = 0u, lo = 0u;
            if (index + 2u > word_count ||
                !ReadAxWord(memory, address, index++, hi) ||
                !ReadAxWord(memory, address, index++, lo)) return false;
            current_pb = CanonicalAxAddress((static_cast<std::uint32_t>(hi) << 16u) | lo);
            continue;
        }
        std::uint32_t operands = 0u;
        switch (command) {
        case kCmdSetup: operands = 2u; break;
        case kCmdAddToLr:
        case kCmdSubToLr:
        case kCmdAddSubToLr: operands = 2u; break;
        case kCmdProcess: operands = layout == AxLayout::Old ? 0u : 2u; break;
        case kCmdMixAuxA:
        case kCmdMixAuxB:
        case kCmdMixAuxC: operands = 5u; break;
        case kCmdUploadAuxAMixLrsc:
        case kCmdUploadAuxBMixLrsc: operands = 13u; break;
        case kCmdCompressor: operands = 4u; break;
        case kCmdOutput:
        case kCmdOutputDpl2: operands = layout == AxLayout::New ? 5u : 4u; break;
        case kCmdWmOutput: operands = 8u; break;
        case kCmdEnd: return true;
        default: return false;
        }
        if (operands > word_count - index) return false;
        if (command == kCmdSetup) {
            std::uint16_t hi = 0u, lo = 0u;
            if (!ReadAxWord(memory, address, index, hi) ||
                !ReadAxWord(memory, address, index + 1u, lo)) return false;
            const std::uint32_t setup_address =
                (static_cast<std::uint32_t>(hi) << 16u) | lo;
            if (!SetupMixBuffers(memory, setup_address)) return false;
        } else if (command == kCmdProcess) {
            ++stats_.process_commands_executed;
            if (layout != AxLayout::Old) {
                std::uint16_t hi = 0u, lo = 0u;
                if (!ReadAxWord(memory, address, index, hi) ||
                    !ReadAxWord(memory, address, index + 1u, lo)) return false;
                current_pb = CanonicalAxAddress(
                    (static_cast<std::uint32_t>(hi) << 16u) | lo);
            }
            if (current_pb == 0u) ++stats_.process_commands_null_pb;
            std::uint32_t voice = 0u;
            for (; current_pb != 0u && voice < kAxMaxVoiceChain; ++voice) {
                std::uint32_t next = 0u;
                if (!ReadAxLong(memory, current_pb, kPbNext, next)) {
                    ++stats_.audio_memory_faults;
                    return false;
                }
                if (!ProcessVoice(memory, current_pb, layout)) return false;
                if (stats_.last_parameter_running == 1u &&
                    list_voice_count_ < list_voices_.size())
                    list_voices_[list_voice_count_++] = current_pb;
                current_pb = next != 0u ? CanonicalAxAddress(next) : 0u;
            }
            if (current_pb != 0u && voice == kAxMaxVoiceChain)
                ++stats_.parameter_block_chain_limit_hits;
        } else if (command == kCmdOutput || command == kCmdOutputDpl2) {
            std::uint16_t volume = 0x8000u;
            std::uint32_t ptr_index = index;
            if (layout == AxLayout::New) {
                if (!ReadAxWord(memory, address, index, volume)) return false;
                ++ptr_index;
            }
            std::uint16_t s_hi = 0u, s_lo = 0u, lr_hi = 0u, lr_lo = 0u;
            if (!ReadAxWord(memory, address, ptr_index, s_hi) ||
                !ReadAxWord(memory, address, ptr_index + 1u, s_lo) ||
                !ReadAxWord(memory, address, ptr_index + 2u, lr_hi) ||
                !ReadAxWord(memory, address, ptr_index + 3u, lr_lo)) return false;
            const std::uint32_t surround_address =
                (static_cast<std::uint32_t>(s_hi) << 16u) | s_lo;
            const std::uint32_t lr_address =
                (static_cast<std::uint32_t>(lr_hi) << 16u) | lr_lo;
            stats_.last_output_lr_address = lr_address;
            stats_.last_output_surround_address = surround_address;
            stats_.last_output_volume = volume;
            if (!WriteMainOutput(memory, lr_address, surround_address, volume))
                return false;
            ++stats_.output_commands_executed;
        }
        index += operands;
    }
    return false;
}

bool WiiDspAxHle::ScanCommandList(runtime::GuestMemory& memory,
                                  std::uint32_t address,
                                  std::uint32_t word_count,
                                  AxLayout layout,
                                  ScanResult& result) const noexcept
{
    result = ScanResult{};
    result.layout = layout;
    if (word_count == 0u || word_count > kMaxCommandListWords ||
        address > std::numeric_limits<std::uint32_t>::max() - word_count * 2u)
        return false;

    std::uint32_t index = 0u;
    while (index < word_count && result.commands < kMaxCommands) {
        std::uint16_t raw = 0u;
        if (!memory.Read16(address + index * 2u, raw))
            return false;
        ++index;
        ++result.commands;

        bool sets_pb = false;
        const std::uint16_t command = layout == AxLayout::Old
            ? DecodeOldCommand(raw, sets_pb) : raw;
        std::uint32_t operands = 0u;
        if (sets_pb) {
            operands = 2u;
        } else {
            switch (command) {
            case kCmdSetup:
            case kCmdAddToLr:
            case kCmdSubToLr:
            case kCmdAddSubToLr:
                operands = 2u;
                break;
            case kCmdProcess:
                ++result.processes;
                operands = layout == AxLayout::Old ? 0u : 2u;
                break;
            case kCmdMixAuxA:
            case kCmdMixAuxB:
            case kCmdMixAuxC:
                operands = 5u;
                break;
            case kCmdUploadAuxAMixLrsc:
            case kCmdUploadAuxBMixLrsc:
                operands = 13u;
                break;
            case kCmdCompressor:
                operands = 4u;
                break;
            case kCmdOutput:
            case kCmdOutputDpl2:
                operands = layout == AxLayout::New ? 5u : 4u;
                ++result.outputs;
                break;
            case kCmdWmOutput:
                operands = 8u;
                break;
            case kCmdEnd:
                return true;
            default:
                return false;
            }
        }
        if (operands > word_count - index)
            return false;
        index += operands;
    }
    return false;
}

bool WiiDspAxHle::FindCommandListLayout(runtime::GuestMemory& memory,
                                       std::uint32_t address,
                                       std::uint32_t word_count,
                                       ScanResult& result) const noexcept
{
    // Retail AX command-list encodings exist in old and new SDK layouts. Prefer
    // the modern layout; fall back only when its complete command walk is invalid.
    return ScanCommandList(memory, address, word_count, AxLayout::New, result) ||
           ScanCommandList(memory, address, word_count,
                           AxLayout::NewNoOutputVolume, result) ||
           ScanCommandList(memory, address, word_count, AxLayout::Old, result);
}

bool WiiDspAxHle::PushMail(std::uint32_t value, bool interrupt) noexcept
{
    if (out_count_ == kMailboxCapacity) {
        ++stats_.mailbox_overflows;
        return false;
    }
    const std::size_t write = (out_read_ + out_count_) % kMailboxCapacity;
    outgoing_[write].value = value;
    outgoing_[write].interrupt = interrupt;
    ++out_count_;
    ++stats_.dsp_mails_posted;
    if (stats_.dsp_mails_posted <= 64u) {
        std::fprintf(stderr,
                     "MM9_DSP_HLE_PUSH n=%llu value=%08X irq=%u queue=%zu ucode=%u state=%u\n",
                     static_cast<unsigned long long>(stats_.dsp_mails_posted),
                     static_cast<unsigned>(value), interrupt ? 1u : 0u,
                     out_count_, static_cast<unsigned>(ucode_),
                     static_cast<unsigned>(mail_state_));
    }
    return true;
}

bool WiiDspAxHle::PopMail(std::uint32_t& value) noexcept
{
    if (out_count_ == 0u)
        return false;
    value = outgoing_[out_read_].value;
    outgoing_[out_read_] = MailSlot{};
    out_read_ = (out_read_ + 1u) % kMailboxCapacity;
    --out_count_;
    last_mail_ = value;
    ++stats_.dsp_mails_consumed;
    if (stats_.dsp_mails_consumed <= 64u) {
        std::fprintf(stderr,
                     "MM9_DSP_HLE_POP n=%llu value=%08X queue=%zu\n",
                     static_cast<unsigned long long>(stats_.dsp_mails_consumed),
                     static_cast<unsigned>(value), out_count_);
    }
    return true;
}

std::uint32_t WiiDspAxHle::HashEctor(runtime::GuestMemory& memory,
                                    std::uint32_t address,
                                    std::uint32_t length,
                                    bool& valid) noexcept
{
    valid = false;
    if (length == 0u || length > kMaxMicrocodeBytes ||
        address > std::numeric_limits<std::uint32_t>::max() - length)
        return 0u;
    std::uint32_t hash = 0u;
    for (std::uint32_t i = 0u; i < length; ++i) {
        std::uint8_t byte = 0u;
        if (!memory.Read8(address + i, byte))
            return 0u;
        hash ^= byte;
        hash = (hash << 3u) | (hash >> 29u);
    }
    valid = true;
    return hash;
}

} // namespace double_rock::audio
