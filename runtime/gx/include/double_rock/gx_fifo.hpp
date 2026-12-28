#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

namespace double_rock::gx {

enum class GxFifoStatus : std::uint8_t {
    Ok = 0,
    InvalidArgument,
    UnknownOpcode,
    InvalidRegisterRange,
    InvalidVertexLayout,
    PayloadTooLarge,
    InvalidDisplayList
};

enum class GxEventType : std::uint8_t {
    CpRegister = 0,
    BpRegister,
    XfRegister,
    Draw,
    DisplayList,
    VertexCacheInvalidate
};

struct GxTlutLoad {
    std::uint32_t source_address{};
    std::uint16_t tmem_offset{};
    std::uint16_t entry_count{};
};

struct GxEvent {
    GxEventType type{};
    std::uint8_t opcode{};
    std::uint8_t vat{};
    std::uint8_t primitive{};
    std::uint8_t register_index{};
    std::uint16_t vertex_count{};
    std::uint16_t vertex_size{};
    std::uint16_t xf_address{};
    std::uint16_t xf_count{};
    std::uint32_t value{};
    std::uint32_t address{};
    std::uint32_t length{};
};

using GxEventCallback = void (*)(void* context, const GxEvent& event) noexcept;
using GxDrawDataCallback = void (*)(void* context, const GxEvent& draw,
                                    const std::uint8_t* bytes,
                                    std::size_t length, std::size_t offset,
                                    bool final_chunk) noexcept;
using GxDisplayListCallback = bool (*)(void* context,
                                       const GxEvent& display_list) noexcept;

struct GxFifoStats {
    std::uint64_t bytes_received{};
    std::uint64_t commands{};
    std::uint64_t cp_loads{};
    std::uint64_t bp_loads{};
    std::uint64_t xf_loads{};
    std::uint64_t draw_commands{};
    std::uint64_t draw_vertices{};
    std::uint64_t draw_payload_bytes{};
    std::uint64_t display_lists{};
    std::uint64_t vertex_cache_invalidations{};
    std::uint64_t unknown_opcodes{};
    std::uint64_t indexed_xf_loads{};
    // Pixel Engine events carried in the BP stream. The platform compares
    // these counters after feeding and raises the matching PE interrupt.
    std::uint64_t draw_done_requests{};   // BP 0x45, value 0x02
    std::uint64_t token_writes{};         // BP 0x47 and 0x48
    std::uint64_t token_interrupts{};     // BP 0x48 only
};

// Reads guest memory for indexed XF loads (array bases are physical).
using GxFifoMemoryReader = bool (*)(void* context, std::uint32_t address,
                                    void* destination, std::size_t length);

// Incremental parser for the Wii GX write-gather FIFO command stream. It
// preserves partial packets between PPC stores and tracks CP/BP/XF state.
// A configured display-list callback may synchronously execute nested streams.
class GxFifo {
public:
    static constexpr std::size_t kXfRegisterCount = 0x1058;
    // DR-144: one slot per 512-byte palette block of texture memory. MM9 keeps
    // hundreds of palettes loaded, so nothing may be evicted.
    static constexpr std::size_t kTlutSlotCount = 1024u;
    static constexpr std::size_t kTextureUnitCount = 8u;

    void Reset() noexcept;
    // Version 7: goes on at a command boundary after an error, with the registers
    // as they should be by now. Texture memory and matrices are kept.
    void Restart(const std::array<std::uint32_t, 256>& cp,
                 const std::array<std::uint32_t, 256>& bp, std::uint32_t draw_dones) noexcept;
    void SetEventCallback(void* context, GxEventCallback callback) noexcept;
    // One bit per BP register, set where the event callback wants to hear of
    // writes. At first it hears of all. The registers are kept either way.
    using BpSet = std::array<std::uint32_t, 8>;
    void SetBpEvents(const BpSet& wanted) noexcept { bp_events_ = wanted; }
    // BP registers that got another value since the last call.
    BpSet TakeBpChanges() noexcept {
        const BpSet changes = bp_changes_;
        bp_changes_ = {};
        return changes;
    }
    void SetDrawDataCallback(void* context, GxDrawDataCallback callback) noexcept;
    void SetMemoryReader(void* context, GxFifoMemoryReader reader) noexcept {
        reader_context_ = context;
        reader_ = reader;
    }
    // Version 3.0: as on the Wii, a palette is copied when it is loaded, so the
    // game may change its own copy right after. `reader` supplies the bytes; a
    // load's source_address then names this memory, from kTmemBase up. Without
    // a reader palettes are fetched from main memory when they are used.
    static constexpr std::uint32_t kTmemBase = 0xE0000000u;
    static constexpr std::uint32_t kTmemBytes = kTlutSlotCount * 512u;
    bool SetPaletteReader(void* context, GxFifoMemoryReader reader) noexcept;
    bool ReadTmem(std::uint32_t address, void* destination,
                  std::size_t length) const noexcept {
        const std::uint32_t at = address - kTmemBase;
        if (!tmem_ || at >= kTmemBytes || length > kTmemBytes - at) return false;
        std::memcpy(destination, tmem_.get() + at, length);
        return true;
    }
    std::uint16_t pe_token() const noexcept { return pe_token_; }
    // Executes a CALL_DL packet synchronously. The callback may feed the same
    // FIFO recursively; the parser switches to Opcode phase before invoking it.
    void SetDisplayListCallback(void* context,
                                GxDisplayListCallback callback) noexcept;
    bool AtCommandBoundary() const noexcept;
    bool Feed(const std::uint8_t* bytes, std::size_t length) noexcept;

    GxFifoStatus status() const noexcept { return status_; }
    std::uint8_t error_opcode() const noexcept { return error_opcode_; }
    const GxFifoStats& stats() const noexcept { return stats_; }
    const std::array<std::uint32_t, 256>& cp() const noexcept { return cp_; }
    const std::array<std::uint32_t, 256>& bp() const noexcept { return bp_; }
    const std::array<std::uint32_t, kXfRegisterCount>& xf() const noexcept { return xf_; }
    static std::size_t TlutRegister(std::size_t unit) noexcept {
        // TX_SETTLUT: BP 0x98-0x9B for units 0-3 and 0xB8-0xBB for 4-7.
        return unit < 4u ? 0x98u + unit : 0xB4u + unit;
    }
    // The palettes the eight texture units select now; returns how many.
    std::size_t ActiveTlutLoads(
        std::array<GxTlutLoad, kTextureUnitCount>& output) const noexcept;

    static std::uint32_t VertexSize(const std::array<std::uint32_t, 256>& cp,
                                   std::uint8_t vat) noexcept;

private:
    enum class Phase : std::uint8_t {
        Opcode = 0,
        CpPayload,
        BpPayload,
        XfHeader,
        XfPayload,
        DisplayListPayload,
        DrawHeader,
        DrawPayload,
        IndexedXfPayload
    };

    void Emit(const GxEvent& event) noexcept;
    void Fail(GxFifoStatus status, std::uint8_t opcode) noexcept;
    void ConsumeByte(std::uint8_t byte) noexcept;
    void ConsumeXfWord(std::uint32_t value) noexcept;
    void FinishDraw() noexcept;
    void RecordTlutLoad() noexcept;

    std::array<std::uint32_t, 256> cp_{};
    std::array<std::uint32_t, 256> bp_{};
    static constexpr BpSet kAllBp{~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u};
    BpSet bp_events_ = kAllBp;
    BpSet bp_changes_ = kAllBp;
    void WriteBp(std::uint8_t reg, std::uint32_t incoming) noexcept {
        const std::uint32_t value = (bp_[reg] & ~bp_value_mask_) | (incoming & bp_value_mask_);
        if (value != bp_[reg]) {
            bp_[reg] = value;
            bp_changes_[reg >> 5u] |= 1u << (reg & 31u);
        }
        // The mask register applies to the next BP write only.
        bp_value_mask_ = 0x00FFFFFFu;
    }
    std::array<std::uint32_t, kXfRegisterCount> xf_{};
    std::array<GxTlutLoad, kTlutSlotCount> tlut_loads_{};
    GxFifoStats stats_{};
    Phase phase_{Phase::Opcode};
    GxFifoStatus status_{GxFifoStatus::Ok};
    std::uint8_t error_opcode_{};
    std::uint8_t opcode_{};
    std::array<std::uint8_t, 8> header_{};
    std::uint8_t header_used_{};
    std::uint8_t header_needed_{};
    std::uint16_t xf_address_{};
    std::uint16_t xf_count_{};
    std::uint16_t xf_index_{};
    std::uint32_t word_accumulator_{};
    std::uint8_t word_bytes_{};
    std::uint32_t payload_remaining_{};
    std::uint32_t draw_payload_total_{};
    std::uint32_t draw_payload_offset_{};
    GxEvent draw_event_{};
    std::uint16_t draw_vertex_count_{};
    std::uint16_t draw_vertex_size_{};
    std::uint8_t draw_vat_{};
    std::uint32_t bp_value_mask_{0x00FFFFFFu};
    void LoadIndexedXf() noexcept;

    std::uint16_t pe_token_{};
    std::unique_ptr<std::uint8_t[]> tmem_;
    void* palette_context_{};
    GxFifoMemoryReader palette_reader_{};
    void* reader_context_{};
    GxFifoMemoryReader reader_{};
    void* callback_context_{};
    GxEventCallback callback_{};
    void* draw_callback_context_{};
    GxDrawDataCallback draw_callback_{};
    void* display_list_callback_context_{};
    GxDisplayListCallback display_list_callback_{};
};

} // namespace double_rock::gx
