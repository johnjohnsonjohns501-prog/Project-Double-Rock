#pragma once

#include "double_rock/dol_image.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace double_rock::runtime {

enum class RegionKind : std::uint8_t { Text, Data, Bss, Stack, Ram, Mmio };

// Current state for one Wii GameCube-controller port. Button bits use the
// PAD_* layout carried on the SI bus; analog axes are unsigned 0..255 with
// 128 as center. The platform updates this snapshot before guest execution.
struct WiiPadState {
    bool connected{};
    std::uint16_t buttons{};
    std::uint8_t stick_x{128u};
    std::uint8_t stick_y{128u};
    std::uint8_t cstick_x{128u};
    std::uint8_t cstick_y{128u};
    std::uint8_t trigger_left{};
    std::uint8_t trigger_right{};
    std::uint8_t analog_a{};
    std::uint8_t analog_b{};
};

struct WiiSiStats {
    std::uint64_t transfers{};
    std::uint64_t status_commands{};
    std::uint64_t direct_commands{};
    std::uint64_t origin_commands{};
    std::uint64_t unsupported_commands{};
    std::uint64_t no_response_errors{};
};

// DR-142: observation of guest writes to DSP_CONTROL_STATUS (0xCC00500A).
// Acknowledgement writes are only counted; `states` keeps the control value
// without its write-one-to-clear bits, and only when that value changes.
struct WiiDspControlTrace {
    static constexpr std::size_t kStateCapacity = 16u;
    std::uint64_t writes{};
    std::uint64_t resets{};
    std::uint64_t unhalts{};
    std::uint64_t aid_acks{};
    std::uint64_t aram_acks{};
    std::uint64_t mail_acks{};
    std::uint64_t state_changes{};
    std::uint16_t last_value{};
    std::array<std::uint16_t, kStateCapacity> states{};
};

struct ExiMmioWrite {
    std::uint32_t address{};
    std::uint32_t value{};
};

struct ExiMmioAccess {
    std::uint32_t guest_pc{};       // PPCState::pc snapshot at the memory callback
    std::uint32_t address{};
    std::uint32_t value{};           // value read by guest, or value written by guest
    std::uint32_t csr{};             // channel CSR after the access
    std::uint32_t cr{};              // channel CR after the access
    std::uint32_t data{};            // channel DATA after the access
    bool write{};
    std::uint32_t lr{};
    std::array<std::uint32_t, 32> gpr{};
    std::uint32_t buffer_address{};    // r4 at the MMIO access (EXIImm buffer candidate)
    std::uint32_t buffer_word{};
    bool buffer_word_valid{};
    std::uint32_t stack_address{};     // r1 + 8, matching the caller's local-buffer layout
    std::uint32_t stack_word0{};
    std::uint32_t stack_word1{};
    bool stack_words_valid{};
};


// Byte storage for guest regions. DOL sections, BSS, stack, and MMIO remain
// dense. Wii RAM windows use sparse 4 KiB pages so untouched guest memory
// consumes only page-table storage. Copies share pages and detach on write.
class GuestBytes {
public:
    static constexpr std::size_t kPageSize = 4096u;

    struct Page {
        std::array<std::uint8_t, kPageSize> data{};
    };

    class Reference {
    public:
        Reference(GuestBytes& owner, std::size_t offset) noexcept
            : owner_(&owner), offset_(offset) {}

        operator std::uint8_t() const noexcept {
            return owner_->ReadByte(offset_);
        }

        Reference& operator=(std::uint8_t value) noexcept {
            (void)owner_->WriteByte(offset_, value);
            return *this;
        }

        Reference& operator=(const Reference& other) noexcept {
            return *this = static_cast<std::uint8_t>(other);
        }

    private:
        GuestBytes* owner_;
        std::size_t offset_;
    };

    GuestBytes() = default;
    GuestBytes(GuestBytes&&) noexcept = default;
    GuestBytes& operator=(GuestBytes&&) noexcept = default;
    // A copy of bytes that lie in a shared block gets storage of its own.
    GuestBytes(const GuestBytes& other)
        : size_(other.size_), lead_(other.lead_), sparse_(other.sparse_),
          dense_(other.dense_), pages_(other.pages_) {
        if (other.flat_ != nullptr) dense_.assign(other.flat_, other.flat_ + size_);
    }
    GuestBytes& operator=(const GuestBytes& other) {
        if (this != &other) *this = GuestBytes(other);
        return *this;
    }

    // Version 6.0: move these bytes to `host`, which outlives this object and
    // has room for size() of them.
    void MoveTo(std::uint8_t* host) noexcept {
        (void)ReadBytes(0u, host, size_);
        std::vector<std::uint8_t>().swap(dense_);
        std::vector<std::shared_ptr<Page>>().swap(pages_);
        sparse_ = false;
        flat_ = host;
    }

    std::size_t size() const noexcept { return size_; }

    std::size_t allocated_pages() const noexcept {
        std::size_t count = 0u;
        for (const auto& page : pages_) {
            if (page) ++count;
        }
        return count;
    }

    void resize(std::size_t count, std::uint8_t value = 0u) {
        std::vector<std::uint8_t> replacement(count, value);
        const std::size_t preserve = count < size_ ? count : size_;
        for (std::size_t i = 0u; i < preserve; ++i)
            replacement[i] = ReadByte(i);
        flat_ = nullptr;
        dense_.swap(replacement);
        std::vector<std::shared_ptr<Page>> empty;
        pages_.swap(empty);
        sparse_ = false;
        size_ = count;
    }

    template <typename InputIt>
    void assign(InputIt first, InputIt last) {
        std::vector<std::uint8_t> replacement(first, last);
        flat_ = nullptr;
        dense_.swap(replacement);
        std::vector<std::shared_ptr<Page>> empty;
        pages_.swap(empty);
        sparse_ = false;
        size_ = dense_.size();
    }

    // `lead` is the first byte's offset in its page. Regions pass their guest
    // address, so that host pages line up with guest pages: a region starting
    // at 804F0274 used to break one 1 KiB line in four, and the lines a break
    // falls in can never be accessed directly (see DirectLines).
    void MakeSparse(std::size_t count, std::size_t lead = 0u) {
        lead_ = lead % kPageSize;
        const std::size_t page_count =
            count == 0u ? 0u : (lead_ + count - 1u) / kPageSize + 1u;
        std::vector<std::shared_ptr<Page>> replacement(page_count);
        std::vector<std::uint8_t> empty;
        flat_ = nullptr;
        dense_.swap(empty);
        pages_.swap(replacement);
        sparse_ = true;
        size_ = count;
    }

    std::uint8_t ReadByte(std::size_t offset) const noexcept {
        if (offset >= size_) return 0u;
        if (!sparse_) return Solid()[offset];
        const auto& page = pages_[(lead_ + offset) / kPageSize];
        return page ? page->data[(lead_ + offset) % kPageSize] : 0u;
    }

    bool ReadBytes(std::size_t offset, std::uint8_t* destination,
                   std::size_t length) const noexcept {
        if (offset > size_ || length > size_ - offset ||
            (length != 0u && destination == nullptr))
            return false;
        if (length == 0u) return true;
        if (!sparse_) {
            std::copy_n(Solid() + offset, length, destination);
            return true;
        }

        std::size_t copied = 0u;
        std::size_t cursor = offset;
        while (copied < length) {
            const std::size_t page_index = (lead_ + cursor) / kPageSize;
            const std::size_t page_offset = (lead_ + cursor) % kPageSize;
            const std::size_t chunk =
                (length - copied) < (kPageSize - page_offset)
                    ? (length - copied) : (kPageSize - page_offset);
            const auto& page = pages_[page_index];
            if (page) {
                std::copy_n(page->data.data() + page_offset, chunk,
                            destination + copied);
            } else {
                std::fill(destination + copied, destination + copied + chunk, 0u);
            }
            copied += chunk;
            cursor += chunk;
        }
        return true;
    }

    // DR-143: direct pointer to a run inside one contiguous host allocation,
    // or null when the caller must use the general (sparse/shared) path.
    const std::uint8_t* DirectRead(std::size_t offset,
                                   std::size_t length) const noexcept {
        if (offset > size_ || length > size_ - offset) return nullptr;
        if (!sparse_) return Solid() + offset;
        const std::size_t page_offset = (lead_ + offset) % kPageSize;
        if (length > kPageSize - page_offset) return nullptr;
        const auto& page = pages_[(lead_ + offset) / kPageSize];
        return page ? page->data.data() + page_offset : nullptr;
    }

    std::uint8_t* DirectWrite(std::size_t offset, std::size_t length) noexcept {
        if (offset > size_ || length > size_ - offset) return nullptr;
        if (!sparse_) return Solid() + offset;
        const std::size_t page_offset = (lead_ + offset) % kPageSize;
        if (length > kPageSize - page_offset) return nullptr;
        const auto& page = pages_[(lead_ + offset) / kPageSize];
        return page && page.use_count() == 1
            ? page->data.data() + page_offset : nullptr;
    }

    bool WriteByte(std::size_t offset, std::uint8_t value) noexcept {
        return WriteBytes(offset, &value, 1u);
    }

    bool PrepareWritableRange(std::size_t offset, std::size_t length) noexcept {
        if (offset > size_ || length > size_ - offset) return false;
        if (length == 0u || !sparse_) return true;
        const std::size_t first_page = (lead_ + offset) / kPageSize;
        const std::size_t last_page = (lead_ + offset + length - 1u) / kPageSize;
        for (std::size_t page_index = first_page;
             page_index <= last_page; ++page_index) {
            if (!EnsureWritablePage(page_index)) return false;
        }
        return true;
    }

    bool WriteBytes(std::size_t offset, const std::uint8_t* source,
                    std::size_t length) noexcept {
        if (offset > size_ || length > size_ - offset ||
            (length != 0u && source == nullptr))
            return false;
        if (length == 0u) return true;
        if (!sparse_) {
            std::copy_n(source, length, Solid() + offset);
            return true;
        }

        if (!PrepareWritableRange(offset, length)) return false;

        std::size_t copied = 0u;
        std::size_t cursor = offset;
        while (copied < length) {
            const std::size_t page_index = (lead_ + cursor) / kPageSize;
            const std::size_t page_offset = (lead_ + cursor) % kPageSize;
            const std::size_t chunk =
                (length - copied) < (kPageSize - page_offset)
                    ? (length - copied) : (kPageSize - page_offset);
            std::copy_n(source + copied, chunk,
                        pages_[page_index]->data.data() + page_offset);
            copied += chunk;
            cursor += chunk;
        }
        return true;
    }

    bool PrepareZeroRange(std::size_t offset, std::size_t length) noexcept {
        if (offset > size_ || length > size_ - offset) return false;
        if (length == 0u || !sparse_) return true;
        const std::size_t first_page = (lead_ + offset) / kPageSize;
        const std::size_t last_page = (lead_ + offset + length - 1u) / kPageSize;
        for (std::size_t page_index = first_page;
             page_index <= last_page; ++page_index) {
            // Zeroing a page that has never been materialized must stay sparse.
            if (pages_[page_index] && !EnsureWritablePage(page_index))
                return false;
        }
        return true;
    }

    bool ZeroRange(std::size_t offset, std::size_t length) noexcept {
        if (!PrepareZeroRange(offset, length)) return false;
        if (length == 0u) return true;
        if (!sparse_) {
            std::fill_n(Solid() + offset, length, 0u);
            return true;
        }

        std::size_t cursor = offset;
        const std::size_t end = offset + length;
        while (cursor < end) {
            const std::size_t page_index = (lead_ + cursor) / kPageSize;
            const std::size_t page_offset = (lead_ + cursor) % kPageSize;
            const std::size_t chunk =
                (end - cursor) < (kPageSize - page_offset)
                    ? (end - cursor) : (kPageSize - page_offset);
            if (pages_[page_index]) {
                std::fill_n(pages_[page_index]->data.data() + page_offset,
                            chunk, 0u);
            }
            cursor += chunk;
        }
        return true;
    }

    std::uint8_t operator[](std::size_t offset) const noexcept {
        return ReadByte(offset);
    }

    Reference operator[](std::size_t offset) noexcept {
        return Reference(*this, offset);
    }

private:
    // Kept out-of-line so the launcher can include this header with
    // -fno-exceptions; allocation failures are converted to false in the .cpp.
    bool EnsureWritablePage(std::size_t page_index) noexcept;

    // Bytes that are not sparse are here, one after another.
    const std::uint8_t* Solid() const noexcept { return flat_ ? flat_ : dense_.data(); }
    std::uint8_t* Solid() noexcept { return flat_ ? flat_ : dense_.data(); }

    std::uint8_t* flat_{}; // see MoveTo
    std::size_t size_{};
    std::size_t lead_{}; // sparse storage only
    bool sparse_{};
    std::vector<std::uint8_t> dense_;
    std::vector<std::shared_ptr<Page>> pages_;
};

struct MemoryRegion {
    std::uint32_t base{};
    RegionKind kind{};
    GuestBytes bytes;

    std::uint64_t end() const noexcept;
};

// A sparse, byte-addressable, big-endian guest address map. DOL sections and
// RAM windows are backed directly. The Wii EXI bank models CSR status/latches,
// immediate transfers, the channel-0 CS2 unconnected bus, and the supported
// channel-0 CS1 IPL-chip RTC/SRAM/UART command protocol. IPL ROM data and DMA
// remain outside this model.
// DR-151: where the host keeps recently used lines of guest RAM. A copy or a
// move of the memory shares or takes its pages, so both sides start empty.
struct DirectLines {
    static constexpr std::uint32_t kShift = 10u;
    static constexpr std::uint32_t kBytes = 1u << kShift;
    static constexpr std::uint32_t kSlots = 1024u;
    struct alignas(8) Line { // read as a pair by linked blocks
        std::uint32_t tag{0xFFFFFFFFu}; // no address has this line number
        std::uint8_t* host{};
    };
    static std::uint32_t Slot(std::uint32_t address) noexcept {
        return (address >> kShift) & (kSlots - 1u);
    }
    DirectLines() = default;
    DirectLines(const DirectLines& other) noexcept { other.Forget(); }
    DirectLines& operator=(const DirectLines& other) noexcept {
        Forget();
        other.Forget();
        return *this;
    }
    void Forget() const noexcept {
        read.fill(Line{});
        write.fill(Line{});
    }
    mutable std::array<Line, kSlots> read{};
    mutable std::array<Line, kSlots> write{};
};

// Version 6.0: all of MEM1 in one block, so that translated code needs a
// range check and no table. In front of it, for each line of 1 KiB, is a byte
// that is 1 while a store has to take the ordinary path: line n's is at
// ram[-n]. Line 0's is therefore the guest's own first byte, which can only
// send a store to the ordinary path without need; no texture is there.
struct FlatMem1 {
    static constexpr std::uint32_t kBase = 0x80000000u;
    static constexpr std::uint32_t kSize = 0x01800000u;
    static constexpr std::uint32_t kLines = kSize >> 10u;
    FlatMem1() = default;
    FlatMem1(const FlatMem1&) noexcept {} // a copy of the memory has none
    FlatMem1& operator=(const FlatMem1&) noexcept { owner.reset(); ram = nullptr; return *this; }
    FlatMem1(FlatMem1&& other) noexcept : owner(std::move(other.owner)), ram(other.ram) { other.ram = nullptr; }
    FlatMem1& operator=(FlatMem1&& other) noexcept {
        owner = std::move(other.owner);
        ram = other.ram;
        if (this != &other) other.ram = nullptr;
        return *this;
    }
    bool Holds(std::uint32_t address, std::size_t length) const noexcept {
        const std::uint32_t offset = address - kBase;
        return ram != nullptr && offset < kSize && length <= kSize - offset;
    }
    std::uint8_t& Blocked(std::uint32_t address) const noexcept {
        return *(ram - ((address - kBase) >> 10u));
    }
    void Block(std::uint32_t address, bool blocked) const noexcept {
        if (address - kBase >= 1024u) Blocked(address) = blocked ? 1u : 0u;
    }
    std::unique_ptr<std::uint8_t[]> owner;
    std::uint8_t* ram{};
};

class GuestMemory {
public:
    using WiiGpFifoWriteSink = void (*)(void* context,
                                        const std::uint8_t* bytes,
                                        std::size_t length) noexcept;
    using WiiDspAudioDmaWriteSink = void (*)(void* context,
                                             std::uint32_t address,
                                             std::uint16_t value) noexcept;
    using WiiDspAudioDmaReadSink = bool (*)(void* context,
                                            std::uint32_t address,
                                            std::uint16_t& value) noexcept;
    using WiiDspMailboxWriteSink = void (*)(void* context,
                                             std::uint32_t address,
                                             std::uint16_t value) noexcept;
    using WiiDspMailboxReadSink = bool (*)(void* context,
                                            std::uint32_t address,
                                            std::uint16_t& value) noexcept;

    // The Wii write-gather pipe is a write-only stream at 0xCC008000.
    // Writes are forwarded in big-endian bus order to the active GX FIFO.
    void SetWiiGpFifoWriteSink(void* context,
                               WiiGpFifoWriteSink sink) noexcept {
        FlushGp();
        wii_gp_fifo_context_ = context;
        wii_gp_fifo_sink_ = sink;
    }
    // Version 3.0: like the real pipe, gather what the game stores there and
    // pass it on in pieces. The owner of the sink turns this on, and flushes
    // before it looks at anything the commands may change. Accesses to other
    // device registers flush by themselves.
    void SetGpGathering(bool on) noexcept {
        FlushGp();
        gp_gathering_ = on;
    }
    void FlushGp() noexcept {
        const std::uint32_t used = gp_used_;
        gp_used_ = 0u;
        if (used != 0u && wii_gp_fifo_sink_ != nullptr)
            wii_gp_fifo_sink_(wii_gp_fifo_context_, gp_bytes_.data(), used);
    }
    // Version 5.0: whole commands made by the runtime for the game, in order with
    // what the game stored itself.
    bool SendsGp() const noexcept { return wii_gp_fifo_sink_ != nullptr; }
    bool WriteGp(const std::uint8_t* bytes, std::size_t length) noexcept {
        if (wii_gp_fifo_sink_ == nullptr) return false;
        FlushGp();
        wii_gp_fifo_sink_(wii_gp_fifo_context_, bytes, length);
        return true;
    }
    // Stores the low `length` bytes (1, 2 or 4). False: not gathering.
    bool GatherGp(std::uint32_t value, std::uint32_t length) noexcept {
        if (!gp_gathering_ || wii_gp_fifo_sink_ == nullptr) return false;
        const std::uint32_t raw = __builtin_bswap32(value << (32u - length * 8u));
        std::memcpy(gp_bytes_.data() + gp_used_, &raw, 4u);
        gp_used_ += length;
        // What takes effect at once for the game must not wait: palettes
        // (BP 0x65), copies (0x52) and the end of a picture (0x45).
        const std::uint32_t reg = value >> 24u;
        if (gp_used_ > kGpBytes - 4u || reg == 0x65u || reg == 0x52u || value == 0x45000002u)
            FlushGp();
        return true;
    }
    // DSP Audio DMA register observer. The memory map retains register
    // backing; this hook lets the runtime latch the documented 16-bit DMA
    // registers and provide a dynamic BLOCKS_LEFT readback.
    void SetWiiDspAudioDmaCallbacks(void* context,
                                    WiiDspAudioDmaWriteSink write_sink,
                                    WiiDspAudioDmaReadSink read_sink) noexcept {
        wii_dsp_audio_context_ = context;
        wii_dsp_audio_write_sink_ = write_sink;
        wii_dsp_audio_read_sink_ = read_sink;
    }
    // DSP CPU<->DSP mailboxes are separate from the AI audio-DMA channel.
    // The boot-ROM ready mail remains owned by GuestMemory; this observer handles
    // uploaded microcode/task mails after the boot response has been consumed.
    void SetWiiDspMailboxCallbacks(void* context,
                                   WiiDspMailboxWriteSink write_sink,
                                   WiiDspMailboxReadSink read_sink) noexcept {
        wii_dsp_mail_context_ = context;
        wii_dsp_mail_write_sink_ = write_sink;
        wii_dsp_mail_read_sink_ = read_sink;
    }
    bool MapDol(const std::uint8_t* dol_bytes, std::size_t dol_size,
                const dol::Image& image, std::string& error);

    bool MapRegion(std::uint32_t base, std::size_t size, RegionKind kind,
                   std::string& error);

    // Fill the uncovered portions of a guest address window with zeroed RAM.
    // Existing DOL text/data/BSS regions retain their contents and identities.
    bool MapAddressWindow(std::uint32_t base, std::size_t size,
                          RegionKind kind, std::string& error);
    bool IsMappedRange(std::uint32_t address, std::size_t length) const noexcept;

    bool Read8(std::uint32_t address, std::uint8_t& value) const noexcept;
    bool Read16(std::uint32_t address, std::uint16_t& value) const noexcept;
    bool Read32(std::uint32_t address, std::uint32_t& value) const noexcept;
    bool Read64(std::uint32_t address, std::uint64_t& value) const noexcept;

    bool Write8(std::uint32_t address, std::uint8_t value) noexcept;
    bool Write16(std::uint32_t address, std::uint16_t value) noexcept;
    bool Write32(std::uint32_t address, std::uint32_t value) noexcept;
    bool Write64(std::uint32_t address, std::uint64_t value) noexcept;

    // PPC-side Wii IOS IPC protocol. A guest write of X1 publishes PPCMSG;
    // the host IOS service claims the request, acknowledges it (Y2), then
    // publishes ARMMSG/Y1 when a reply is ready. These methods model the
    // Hollywood register/IRQ side only; they do not implement IOS devices.
    bool TakeWiiIpcRequest(std::uint32_t& request_address) noexcept;
    bool AcknowledgeWiiIpcRequest() noexcept;
    bool PostWiiIpcReply(std::uint32_t reply_address) noexcept;
    bool WiiIpcInterruptPending() const noexcept;
    // Device-level interrupt sources routed through the Wii PI external IRQ.
    bool WiiVideoInterruptPending() const noexcept;
    bool WiiDspInterruptPending() const noexcept;
    // Pixel Engine finish/token sources (PI causes 10 and 9). The GX layer
    // signals these; the guest enables and acknowledges them through PE_ISR.
    void SignalWiiPeFinish() noexcept;
    void SignalWiiPeToken(std::uint16_t token, bool interrupt) noexcept;
    bool WiiPeInterruptPending() const noexcept;
    // DR-151: the five checks above in one pass, for polling every block.
    bool WiiAnyInterruptPending() const noexcept;
    // DR-151: copy a run of plain RAM in one step. False, with nothing copied,
    // when the bytes are not one direct run; use the byte accessors then.
    bool CopyFromRam(std::uint32_t address, std::uint8_t* out,
                     std::size_t length) const noexcept {
        const std::uint8_t* p = RamRead(address, length);
        if (p == nullptr) return false;
        std::copy_n(p, length, out);
        return true;
    }
    bool CopyToRam(std::uint32_t address, const std::uint8_t* in,
                   std::size_t length) noexcept {
        std::uint8_t* p = RamWrite(address, length);
        if (p == nullptr) return false;
        std::copy_n(in, length, p);
        return true;
    }
    // Advance the Audio Interface sample counter (AI_SCNT) from the 60.75 MHz
    // time base. It runs only while AI_CR.PSTAT is set.
    void AdvanceWiiAiTimebase(std::uint32_t elapsed_timebase_ticks) noexcept;

    // Advance the Wii VI beam using the 60.75 MHz time-base clock. This latches
    // enabled VI_DI status bits at their programmed vertical compare lines.
    void AdvanceWiiVideoTimebase(std::uint32_t elapsed_timebase_ticks) noexcept;
    std::uint64_t wii_vi_frame_count() const noexcept { return wii_vi_frame_count_; }
    std::uint16_t wii_vi_current_line() const noexcept { return wii_vi_current_line_; }
    void SetWiiDspAidInterrupt() noexcept;
    void SetWiiDspMailInterrupt(bool pending) noexcept;
    const WiiDspControlTrace& wii_dsp_control_trace() const noexcept {
        return wii_dsp_control_trace_;
    }
    bool dsp_boot_mail_pending() const noexcept { return dsp_boot_mail_pending_; }

    // Platform input is sampled outside the guest and consumed by the Wii SI
    // command/response path. Port indices are 0..3; out-of-range writes are ignored.
    void SetWiiPadState(std::size_t port, const WiiPadState& state) noexcept;
    WiiPadState wii_pad_state(std::size_t port) const noexcept {
        return port < wii_pad_states_.size() ? wii_pad_states_[port] : WiiPadState{};
    }
    const WiiSiStats& wii_si_stats() const noexcept { return wii_si_stats_; }
    // True when a completed SI transfer has TCINT/RDSTINT enabled and the
    // corresponding PI SI source is unmasked. The guest acknowledges the
    // source by clearing the SI status bit in SICOMCSR.
    bool WiiSiInterruptPending() const noexcept;

    // Gekko dcbz semantics: atomically zero the mapped 32-byte block
    // containing address; fail without partial writes if the full block is unmapped.
    // DR-143: `count` consecutive dcbz blocks. Fails without writing anything
    // unless the whole block-aligned range is ordinary mapped memory.
    bool ZeroCacheBlocks32(std::uint32_t address, std::uint32_t count) noexcept;
    // DR-144: bulk copies for texture data. They succeed only when the whole
    // range lies in one ordinary RAM region; callers then need no fallback for
    // register side effects. Nothing is written on failure.
    bool ReadRamBytes(std::uint32_t address, std::uint8_t* destination,
                      std::size_t length) const noexcept;
    bool WriteRamBytes(std::uint32_t address, const std::uint8_t* source,
                       std::size_t length) noexcept;
    // Version 3.0: the core that draws may still need memory the game has been
    // told it can reuse. Storing to such a line waits for picture `epoch`.
    // The three functions below belong to the game's thread.
    using GxWait = std::uint32_t (*)(void* context, std::uint32_t epoch) noexcept;
    bool StartGxGuard(void* context, GxWait wait, std::uint32_t finished) noexcept;
    void StopGxGuard() noexcept;
    void GuardForGx(std::uint32_t address, std::uint32_t length, std::uint32_t epoch) noexcept;
    void GxFinished(std::uint32_t epoch) noexcept {
        if (static_cast<std::int32_t>(epoch - gx_guard_newest_) >= 0) gx_guard_newest_ = epoch;
        gx_guard_finished_ = epoch;
    }
    std::uint64_t gx_guard_waits() const noexcept { return gx_guard_waits_; }
    // For the core that draws, while it works on picture `epoch`: puts back
    // what the game has overwritten since it issued that picture. Call it on
    // bytes just read from `address`.
    void PatchForGx(std::uint32_t address, std::uint8_t* bytes, std::size_t length,
                    std::uint32_t epoch) const noexcept {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (gx_kept_ && gx_kept_->used.load(std::memory_order_acquire) != 0u)
            PatchForGxSlow(address, bytes, length, epoch);
    }
    std::uint64_t gx_guard_kept() const noexcept { return gx_guard_kept_; }
    // For the core that draws: not subject to the guard. Registers are refused.
    // Version 5.0: the kSoundPage bytes around an address, for the sound mixer,
    // which may interrupt the game anywhere and so must leave the lookup caches
    // above alone. Null: not one piece of ordinary memory.
    static constexpr std::uint32_t kSoundPage = 1024u;
    const std::uint8_t* SoundPage(std::uint32_t address) const noexcept;
    bool ReadSoundBytes(std::uint32_t address, std::uint8_t* destination,
                        std::size_t length) const noexcept {
        return ReadContiguousMemoryBytes(address, destination, length);
    }
    bool WriteBytesForGx(std::uint32_t address, const std::uint8_t* source,
                         std::size_t length) noexcept;
    bool ZeroCacheBlock32(std::uint32_t address) noexcept;

    const std::vector<MemoryRegion>& regions() const noexcept { return regions_; }

    // Diagnostic-only ring of guest writes to the three EXI register banks.
    // This observes transactions without changing their memory-backed behavior.
    std::size_t CopyRecentExiWrites(ExiMmioWrite* destination,
                                    std::size_t capacity) const noexcept;
    // Diagnostic-only ring of actual PPC word loads/stores to EXI registers.
    // Does not change register semantics; guest_pc is a PPCState::pc snapshot.
    void RecordExiAccess(std::uint32_t guest_pc, const std::uint32_t* gpr,
                         std::uint32_t lr, bool write,
                         std::uint32_t address, std::uint32_t value) const noexcept;
    std::size_t CopyRecentExiAccesses(ExiMmioAccess* destination,
                                      std::size_t capacity) const noexcept;
    void Clear() noexcept {
        StopGxGuard();
        gp_used_ = 0u;
        gp_gathering_ = false;
        regions_.clear();
        flat_ = FlatMem1{};
        direct_lines_.Forget();
        device_lines_.lines.fill({});
        wii_gp_fifo_context_ = nullptr;
        wii_gp_fifo_sink_ = nullptr;
        wii_dsp_audio_context_ = nullptr;
        wii_dsp_audio_write_sink_ = nullptr;
        wii_dsp_audio_read_sink_ = nullptr;
        wii_dsp_mail_context_ = nullptr;
        wii_dsp_mail_write_sink_ = nullptr;
        wii_dsp_mail_read_sink_ = nullptr;
        exi_write_count_ = 0;
        exi_write_next_ = 0;
        dsp_boot_mail_ = 0;
        dsp_boot_mail_pending_ = false;
        exi_access_count_ = 0;
        exi_access_next_ = 0;
        exi0_ipl_command_ = 0;
        exi0_ipl_position_ = 0;
        exi0_ipl_rtc_seconds_ = 0;
        exi0_ipl_sram_.fill(0);
        exi0_ipl_initialized_ = false;
        wii_ipc_request_claimed_ = false;
        wii_pad_states_ = {};
        wii_ai_phase_units_ = 0u;
        wii_vi_phase_units_ = 0u;
        wii_vi_frame_count_ = 0u;
        wii_vi_current_line_ = 0u;
        wii_dsp_aid_irq_latched_ = false;
        wii_dsp_aram_irq_latched_ = false;
        wii_dsp_mail_irq_latched_ = false;
        wii_si_stats_ = WiiSiStats{};
        wii_dsp_control_trace_ = WiiDspControlTrace{};
    }

private:
    const MemoryRegion* Find(std::uint32_t address, std::size_t length) const noexcept;
    MemoryRegion* Find(std::uint32_t address, std::size_t length) noexcept;
    bool IsContiguousMemoryRange(std::uint32_t address,
                                 std::size_t length) const noexcept;
    bool ReadContiguousMemoryBytes(std::uint32_t address,
                                   std::uint8_t* destination,
                                   std::size_t length) const noexcept;
    bool WriteContiguousMemoryBytes(std::uint32_t address,
                                    const std::uint8_t* source,
                                    std::size_t length) noexcept;
    bool ZeroContiguousMemoryBytes(std::uint32_t address,
                                   std::size_t length) noexcept;
    void RecordExiWrite(std::uint32_t address, std::uint32_t value) const noexcept;
    void EnsureExi0IplInitialized() noexcept;
    void ResetExi0IplSelection() noexcept;
    std::uint8_t TransferExi0IplByte(std::uint8_t outgoing, bool writing) noexcept;
    void TransferExi0IplImmediate(std::uint32_t control) noexcept;
    std::uint32_t ReadRawMmio32(std::uint32_t address) const noexcept;
    void WriteRawMmio32(std::uint32_t address, std::uint32_t value) noexcept;
    void RefreshWiiIpcInterrupt() noexcept;
    bool WiiIpcPpcInterruptSourceActive() const noexcept;
    bool WiiSiInterruptSourceActive() const noexcept;
    std::uint32_t WiiPeInterruptSources() const noexcept;
    bool WiiVideoInterruptSourceActive() const noexcept;
    bool WiiDspInterruptSourceActive() const noexcept;
    void LatchWiiViLine(std::uint16_t line) noexcept;
    std::size_t FindIndex(std::uint32_t address,
                          std::size_t length) const noexcept;
    void WriteRawMmio16(std::uint32_t address, std::uint16_t value) noexcept;
    void StartWiiAramDma() noexcept;
    bool StartWiiSiTransfer(std::uint32_t guest_value) noexcept;
    bool RouteWiiGpFifoWrite(std::uint32_t address,
                             const std::uint8_t* bytes,
                             std::size_t length) noexcept;

    std::uint32_t exi0_ipl_command_{};
    std::uint32_t exi0_ipl_position_{};
    // Seconds since 2000-01-01. Kept deterministic until a platform clock
    // provider is connected by the New 3DS runtime.
    std::uint32_t exi0_ipl_rtc_seconds_{};
    std::array<std::uint8_t, 64> exi0_ipl_sram_{};
    bool exi0_ipl_initialized_{};
    bool wii_ipc_request_claimed_{};
    std::array<WiiPadState, 4> wii_pad_states_{};
    // VI phase is measured in (time-base ticks * 60000), with one NTSC frame
    // taking 60,750,000 * 1001 units. The rational accumulator avoids drift.
    std::uint64_t wii_vi_phase_units_{};
    std::uint64_t wii_ai_phase_units_{};
    std::uint64_t wii_vi_frame_count_{};
    std::uint16_t wii_vi_current_line_{};
    bool wii_dsp_aid_irq_latched_{};
    bool wii_dsp_aram_irq_latched_{};
    bool wii_dsp_mail_irq_latched_{};
    WiiSiStats wii_si_stats_{};
    WiiDspControlTrace wii_dsp_control_trace_{};
    void* wii_gp_fifo_context_{};
    WiiGpFifoWriteSink wii_gp_fifo_sink_{};
    static constexpr std::uint32_t kGpBytes = 128u;
    std::array<std::uint8_t, kGpBytes> gp_bytes_{};
    std::uint32_t gp_used_{};
    bool gp_gathering_{};
    void* wii_dsp_audio_context_{};
    WiiDspAudioDmaWriteSink wii_dsp_audio_write_sink_{};
    WiiDspAudioDmaReadSink wii_dsp_audio_read_sink_{};
    void* wii_dsp_mail_context_{};
    WiiDspMailboxWriteSink wii_dsp_mail_write_sink_{};
    WiiDspMailboxReadSink wii_dsp_mail_read_sink_{};

    static constexpr std::size_t kExiWriteTraceCapacity = 64;
    static constexpr std::size_t kExiAccessTraceCapacity = 128;
    std::vector<MemoryRegion> regions_;
    // DR-143: region index last found for an address hash. Always re-validated
    // against the region before use, so stale entries are harmless.
    // DR-151: the region holding a plain MEM1/MEM2 access, or null when the
    // general path must decide (MMIO, aliases, unmapped, region boundaries).
    const MemoryRegion* RamRegion(std::uint32_t address,
                                  std::size_t length) const noexcept {
        if ((address & 0xEC000000u) != 0x80000000u) return nullptr;
        const std::uint8_t hint =
            region_hint_[((address >> 8u) ^ (address >> 20u)) & 0xFFu];
        if (hint < regions_.size()) {
            const MemoryRegion& region = regions_[hint];
            const std::uint32_t offset = address - region.base;
            const std::size_t size = region.bytes.size();
            if (address >= region.base && offset < size && length <= size - offset)
                return region.kind != RegionKind::Mmio ? &region : nullptr;
        }
        // Version 3.0: two addresses in use may share a hint (0x80500000 does
        // with the vectors at 0x80000500), and then this must look it up. The
        // caller used to take its slow path instead, for good.
        const std::size_t index = FindIndex(address, length);
        return index < regions_.size() && regions_[index].kind != RegionKind::Mmio
            ? &regions_[index] : nullptr;
    }
    const std::uint8_t* RamRead(std::uint32_t address,
                                std::size_t length) const noexcept {
        if (flat_.Holds(address, length)) return flat_.ram + (address - FlatMem1::kBase);
        const MemoryRegion* region = RamRegion(address, length);
        return region ? region->bytes.DirectRead(address - region->base, length) : nullptr;
    }
public:
    // DR-151: host pointer for a load or store inside one line of plain RAM,
    // or null when the ordinary path has to be taken.
    const std::uint8_t* DirectLoad(std::uint32_t address, std::uint32_t length) const noexcept {
        if (flat_.Holds(address, length)) return flat_.ram + (address - FlatMem1::kBase);
        const auto& line = direct_lines_.read[DirectLines::Slot(address)];
        const std::uint32_t at = address & (DirectLines::kBytes - 1u);
        return line.tag == address >> DirectLines::kShift && at + length <= DirectLines::kBytes
            ? line.host + at : nullptr;
    }
    std::uint8_t* DirectStore(std::uint32_t address, std::uint32_t length) noexcept {
        if (flat_.Holds(address, length))
            return flat_.Blocked(address) == 0u && flat_.Blocked(address + length - 1u) == 0u
                ? flat_.ram + (address - FlatMem1::kBase) : nullptr;
        const auto& line = direct_lines_.write[DirectLines::Slot(address)];
        const std::uint32_t at = address & (DirectLines::kBytes - 1u);
        return line.tag == address >> DirectLines::kShift && at + length <= DirectLines::kBytes
            ? line.host + at : nullptr;
    }
    // Remember the line of an access that just succeeded. Lines that are not
    // entirely ordinary, allocated RAM are never remembered.
    // DR-152: ordinary RAM as one host range, or null. Unlike the lines above,
    // nothing is remembered. Do not keep the pointer.
    const std::uint8_t* RamRange(std::uint32_t address, std::size_t length) const noexcept {
        return RamRead(address, length);
    }
    std::uint8_t* RamRange(std::uint32_t address, std::size_t length) noexcept {
        return RamWrite(address, length);
    }
    // Moves MEM1, which must be mapped completely, into one block. Linked
    // blocks need it. Do it before anything keeps a pointer into the memory.
    bool FlattenMem1(std::string& error) noexcept;
    // For linked blocks: see FlatMem1. Null before FlattenMem1.
    std::uint8_t* flat_mem1() const noexcept { return flat_.ram; }
    void RememberLoad(std::uint32_t address) const noexcept {
        if (flat_.Holds(address, 1u)) return;
        const std::uint32_t base = address & ~(DirectLines::kBytes - 1u);
        if (const std::uint8_t* host = RamRead(base, DirectLines::kBytes))
            direct_lines_.read[DirectLines::Slot(address)] = {
                address >> DirectLines::kShift, const_cast<std::uint8_t*>(host)};
    }
    void RememberStore(std::uint32_t address) noexcept {
        const std::uint32_t base = address & ~(DirectLines::kBytes - 1u);
        if (gx_guard_newest_ != gx_guard_finished_ && GxGuarded(base)) return;
        if (flat_.Holds(address, 1u)) {
            // Linked blocks look only at the line where a store begins.
            if (gx_guard_newest_ != gx_guard_finished_ && GxGuarded(base + DirectLines::kBytes)) return;
            flat_.Block(address, false);
            return;
        }
        if (std::uint8_t* host = RamWrite(base, DirectLines::kBytes))
            direct_lines_.write[DirectLines::Slot(address)] = {
                address >> DirectLines::kShift, host};
    }

    // Version 5.0: words as the game's own code gets at them, for hooks on the
    // game's core only: these fill the lines above.
    bool Load32(std::uint32_t address, std::uint32_t& value) const noexcept {
        if (const std::uint8_t* p = DirectLoad(address, 4u)) {
            value = static_cast<std::uint32_t>(p[0]) << 24u |
                    static_cast<std::uint32_t>(p[1]) << 16u |
                    static_cast<std::uint32_t>(p[2]) << 8u | p[3];
            return true;
        }
        if (!Read32(address, value)) return false;
        RememberLoad(address);
        return true;
    }
    bool Load16(std::uint32_t address, std::uint16_t& value) const noexcept {
        if (const std::uint8_t* p = DirectLoad(address, 2u)) {
            value = static_cast<std::uint16_t>(p[0] << 8u | p[1]);
            return true;
        }
        if (!Read16(address, value)) return false;
        RememberLoad(address);
        return true;
    }
    bool Store32(std::uint32_t address, std::uint32_t value) noexcept {
        if (std::uint8_t* p = DirectStore(address, 4u)) {
            p[0] = static_cast<std::uint8_t>(value >> 24u);
            p[1] = static_cast<std::uint8_t>(value >> 16u);
            p[2] = static_cast<std::uint8_t>(value >> 8u);
            p[3] = static_cast<std::uint8_t>(value);
            return true;
        }
        if (!Write32(address, value)) return false;
        RememberStore(address);
        return true;
    }

private:
    std::uint8_t* RamWrite(std::uint32_t address, std::size_t length) noexcept {
        if (flat_.Holds(address, length)) {
            WaitForGx(address, length);
            return flat_.ram + (address - FlatMem1::kBase);
        }
        auto* region = const_cast<MemoryRegion*>(RamRegion(address, length));
        if (region != nullptr) WaitForGx(address, length);
        return region ? region->bytes.DirectWrite(address - region->base, length) : nullptr;
    }

    // One entry per line of MEM1 and MEM2, with the last picture that needs it.
    static constexpr std::uint32_t kGxMem1Lines = 0x01800000u >> DirectLines::kShift;
    static constexpr std::uint32_t kGxMem2Lines = 0x04000000u >> DirectLines::kShift;
    static constexpr std::uint32_t kNoGxLine = 0xFFFFFFFFu;
    static std::uint32_t GxLine(std::uint32_t address) noexcept {
        const std::uint32_t physical = address & 0x1FFFFFFFu;
        if (physical < 0x01800000u) return physical >> DirectLines::kShift;
        if (physical - 0x10000000u < 0x04000000u)
            return kGxMem1Lines + ((physical - 0x10000000u) >> DirectLines::kShift);
        return kNoGxLine;
    }
    bool GxGuarded(std::uint32_t address) const noexcept;
    bool StoresSame(std::uint32_t address, std::uint64_t value,
                    std::uint32_t bytes) const noexcept;
    void WaitForGx(std::uint32_t address, std::size_t length) noexcept {
        if (gx_guard_newest_ != gx_guard_finished_) WaitForGxSlow(address, length);
    }
    void WaitForGxSlow(std::uint32_t address, std::size_t length) noexcept;
    void PatchForGxSlow(std::uint32_t address, std::uint8_t* bytes, std::size_t length,
                        std::uint32_t epoch) const noexcept;
    // Old contents of guarded blocks the game has stored to. `change` is odd
    // while an entry is written, which is always before the store itself.
    struct GxKeptBlock {
        std::atomic<std::uint32_t> change{};
        std::uint32_t block{}; // physical address
        std::uint32_t epoch{};
        std::array<std::uint8_t, 32> bytes{};
    };
    struct GxKept {
        std::array<GxKeptBlock, 64> entries{};
        std::atomic<std::uint32_t> used{}; // entries ever written, at most all
    };
    // A copy of the memory starts without a queue, and so without any of it.
    struct GxKeptOwner {
        GxKeptOwner() = default;
        GxKeptOwner(const GxKeptOwner&) noexcept {}
        GxKeptOwner& operator=(const GxKeptOwner&) noexcept { value.reset(); return *this; }
        explicit operator bool() const noexcept { return value != nullptr; }
        GxKept* operator->() const noexcept { return value.get(); }
        std::unique_ptr<GxKept> value;
    };
    bool KeepForGx(std::uint32_t block, std::uint32_t epoch) noexcept;
    GxKeptOwner gx_kept_;
    std::uint64_t gx_guard_kept_{};
    // GX memory comes in blocks of 32 bytes: one bit for each in the line, so
    // that variables next to a texture stay free.
    struct GxGuardLine {
        std::uint32_t epoch{};
        std::uint32_t blocks{};
    };
    std::vector<GxGuardLine> gx_lines_;
    std::uint32_t gx_guard_newest_{};
    std::uint32_t gx_guard_finished_{};
    void* gx_wait_context_{};
    GxWait gx_wait_{};
    std::uint64_t gx_guard_waits_{};

    mutable std::array<std::uint8_t, 256> region_hint_{};
    mutable DirectLines direct_lines_{}; // MEM2, and MEM1 unless flat_ has it
    FlatMem1 flat_{};
    // Version 5.0: where the device registers read between any two runs of
    // blocks are kept. Emptied whenever memory is mapped or copied, as above.
    struct DeviceLines {
        struct Line { std::uint32_t tag; const std::uint8_t* host; };
        DeviceLines() = default;
        DeviceLines(const DeviceLines& other) noexcept { other.lines.fill(Line{}); }
        DeviceLines& operator=(const DeviceLines& other) noexcept {
            lines.fill(Line{});
            other.lines.fill(Line{});
            return *this;
        }
        mutable std::array<Line, 64> lines{};
    };
    DeviceLines device_lines_{};
    mutable std::array<ExiMmioWrite, kExiWriteTraceCapacity> exi_write_trace_{};
    mutable std::size_t exi_write_count_{};
    mutable std::size_t exi_write_next_{};

    // PATCH42: DSP boot-ROM mailbox state
    mutable std::uint32_t dsp_boot_mail_{};
    mutable bool dsp_boot_mail_pending_{};
    mutable std::array<ExiMmioAccess, kExiAccessTraceCapacity> exi_access_trace_{};
    mutable std::size_t exi_access_count_{};
    mutable std::size_t exi_access_next_{};
};

const char* RegionKindName(RegionKind kind) noexcept;

} // namespace double_rock::runtime
