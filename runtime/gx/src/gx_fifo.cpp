#include "double_rock/gx_fifo.hpp"

#include <algorithm>

#include <limits>
#include <new>

namespace double_rock::gx {
namespace {
constexpr std::uint8_t kNop = 0x00u;
constexpr std::uint8_t kLoadCp = 0x08u;
constexpr std::uint8_t kLoadXf = 0x10u;
constexpr std::uint8_t kLoadBp = 0x61u;
// Indexed XF loads A..D use CP arrays 12..15.
constexpr std::uint8_t kLoadIndexedA = 0x20u;
constexpr std::uint8_t kLoadIndexedD = 0x38u;
constexpr std::uint8_t kUnknownMetrics = 0x44u;
constexpr std::uint8_t kCallDisplayList = 0x40u;
constexpr std::uint8_t kInvalidateVertexCache = 0x48u;
constexpr std::uint8_t kBpMaskRegister = 0xFEu;

std::uint32_t ReadBe32(const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint32_t>(p[0]) << 24) |
           (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) |
            static_cast<std::uint32_t>(p[3]);
}

std::uint32_t ComponentSize(std::uint32_t format) noexcept
{
    return format <= 1u ? 1u : format <= 3u ? 2u : 4u;
}

std::uint32_t ColorSize(std::uint32_t format) noexcept
{
    constexpr std::uint8_t sizes[8] = {2, 3, 4, 2, 3, 4, 4, 4};
    return sizes[format & 7u];
}

bool IsDrawOpcode(std::uint8_t opcode) noexcept
{
    switch (opcode & 0xF8u) {
    case 0x80u: // quads
    case 0x90u: // triangles
    case 0x98u: // triangle strip
    case 0xA0u: // triangle fan
    case 0xA8u: // lines
    case 0xB0u: // line strip
    case 0xB8u: // points
        return true;
    default:
        return false;
    }
}
} // namespace

void GxFifo::Reset() noexcept
{
    cp_.fill(0u);
    bp_.fill(0u);
    bp_changes_ = kAllBp;
    xf_.fill(0u);
    tlut_loads_.fill(GxTlutLoad{});
    stats_ = {};
    phase_ = Phase::Opcode;
    status_ = GxFifoStatus::Ok;
    error_opcode_ = 0u;
    opcode_ = 0u;
    header_.fill(0u);
    header_used_ = 0u;
    header_needed_ = 0u;
    xf_address_ = 0u;
    xf_count_ = 0u;
    xf_index_ = 0u;
    word_accumulator_ = 0u;
    word_bytes_ = 0u;
    payload_remaining_ = 0u;
    draw_payload_total_ = 0u;
    draw_payload_offset_ = 0u;
    draw_event_ = {};
    draw_vertex_count_ = 0u;
    draw_vertex_size_ = 0u;
    draw_vat_ = 0u;
    bp_value_mask_ = 0x00FFFFFFu;
    pe_token_ = 0u;
}

void GxFifo::Restart(const std::array<std::uint32_t, 256>& cp,
                     const std::array<std::uint32_t, 256>& bp,
                     std::uint32_t draw_dones) noexcept
{
    cp_ = cp;
    bp_ = bp;
    bp_changes_ = kAllBp;
    phase_ = Phase::Opcode;
    status_ = GxFifoStatus::Ok;
    header_used_ = header_needed_ = 0u;
    word_accumulator_ = word_bytes_ = 0u;
    payload_remaining_ = 0u;
    draw_payload_total_ = draw_payload_offset_ = 0u;
    bp_value_mask_ = 0x00FFFFFFu;
    stats_.draw_done_requests = draw_dones;
}

bool GxFifo::SetPaletteReader(void* context, GxFifoMemoryReader reader) noexcept
{
    if (reader != nullptr && !tmem_) tmem_.reset(new (std::nothrow) std::uint8_t[kTmemBytes]());
    if (reader != nullptr && !tmem_) return false;
    palette_context_ = context;
    palette_reader_ = reader;
    return true;
}

void GxFifo::SetEventCallback(void* context, GxEventCallback callback) noexcept
{
    callback_context_ = context;
    callback_ = callback;
}

void GxFifo::SetDrawDataCallback(void* context,
                                GxDrawDataCallback callback) noexcept
{
    draw_callback_context_ = context;
    draw_callback_ = callback;
}

void GxFifo::SetDisplayListCallback(
    void* context, GxDisplayListCallback callback) noexcept
{
    display_list_callback_context_ = context;
    display_list_callback_ = callback;
}

bool GxFifo::AtCommandBoundary() const noexcept
{
    return status_ == GxFifoStatus::Ok && phase_ == Phase::Opcode &&
           payload_remaining_ == 0u && word_bytes_ == 0u;
}

void GxFifo::Emit(const GxEvent& event) noexcept
{
    if (callback_ != nullptr)
        callback_(callback_context_, event);
}

void GxFifo::Fail(GxFifoStatus status, std::uint8_t opcode) noexcept
{
    status_ = status;
    error_opcode_ = opcode;
    if (status == GxFifoStatus::UnknownOpcode)
        ++stats_.unknown_opcodes;
}

std::uint32_t GxFifo::VertexSize(
    const std::array<std::uint32_t, 256>& cp, std::uint8_t vat) noexcept
{
    vat &= 7u;
    const std::uint32_t lo = cp[0x50u];
    const std::uint32_t hi = cp[0x60u];
    const std::uint32_t a = cp[0x70u + vat];
    const std::uint32_t b = cp[0x80u + vat];
    const std::uint32_t c = cp[0x90u + vat];
    std::uint32_t size = lo & 1u;
    for (unsigned i = 0; i < 8u; ++i)
        size += (lo >> (1u + i)) & 1u;

    const std::uint32_t pos = (lo >> 9u) & 3u;
    const std::uint32_t nrm = (lo >> 11u) & 3u;
    const std::uint32_t col0 = (lo >> 13u) & 3u;
    const std::uint32_t col1 = (lo >> 15u) & 3u;
    if (pos == 1u)
        size += ((a & 1u) != 0u ? 3u : 2u) * ComponentSize((a >> 1u) & 7u);
    else if (pos != 0u)
        size += pos - 1u;

    if (nrm != 0u) {
        const bool nbt = ((a >> 9u) & 1u) != 0u;
        const bool index3 = ((a >> 31u) & 1u) != 0u;
        if (nrm == 1u)
            size += (nbt ? 9u : 3u) * ComponentSize((a >> 10u) & 7u);
        else
            size += (nrm - 1u) * ((nbt && index3) ? 3u : 1u);
    }

    if (col0 == 1u) size += ColorSize((a >> 14u) & 7u);
    else if (col0 != 0u) size += col0 - 1u;
    if (col1 == 1u) size += ColorSize((a >> 18u) & 7u);
    else if (col1 != 0u) size += col1 - 1u;

    const std::uint32_t tex_count[8] = {
        (a >> 21u) & 1u, b & 1u, (b >> 9u) & 1u, (b >> 18u) & 1u,
        (b >> 27u) & 1u, (c >> 5u) & 1u, (c >> 14u) & 1u,
        (c >> 23u) & 1u
    };
    const std::uint32_t tex_format[8] = {
        (a >> 22u) & 7u, (b >> 1u) & 7u, (b >> 10u) & 7u,
        (b >> 19u) & 7u, (b >> 28u) & 7u, (c >> 6u) & 7u,
        (c >> 15u) & 7u, (c >> 24u) & 7u
    };
    for (unsigned i = 0; i < 8u; ++i) {
        const std::uint32_t mode = (hi >> (2u * i)) & 3u;
        if (mode == 1u)
            size += (tex_count[i] != 0u ? 2u : 1u) * ComponentSize(tex_format[i]);
        else if (mode != 0u)
            size += mode - 1u;
    }
    return size;
}

void GxFifo::FinishDraw() noexcept
{
    ++stats_.commands;
    ++stats_.draw_commands;
    stats_.draw_vertices += draw_vertex_count_;
    stats_.draw_payload_bytes += draw_payload_total_;
    Emit(draw_event_);
    phase_ = Phase::Opcode;
}

void GxFifo::RecordTlutLoad() noexcept
{
    // TX_LOADTLUT0 (0x64) stores the source address in 32-byte units.
    // TX_LOADTLUT1 (0x65) stores a 16-entry-block count and a TMEM offset.
    const std::uint32_t source_address = (bp_[0x64u] & 0x00FFFFFFu) << 5u;
    const std::uint32_t load = bp_[0x65u] & 0x00FFFFFFu;
    const std::uint16_t entry_blocks = static_cast<std::uint16_t>((load >> 10u) & 0x03FFu);
    const std::uint16_t tmem_offset = static_cast<std::uint16_t>(load & 0x03FFu);
    if (entry_blocks == 0u)
        return;

    // A load may span several 256-entry slots, each selectable on its own.
    std::uint32_t entries = entry_blocks * 16u;
    std::uint32_t address = source_address;
    if (palette_reader_ != nullptr) {
        const std::uint32_t at = tmem_offset * 512u;
        if (entries * 2u <= kTmemBytes - at &&
            palette_reader_(palette_context_, source_address, tmem_.get() + at, entries * 2u))
            address = kTmemBase + at;
    }
    for (std::uint32_t slot = 0u; entries != 0u && tmem_offset + slot < kTlutSlotCount;
         ++slot) {
        tlut_loads_[tmem_offset + slot] = GxTlutLoad{
            address + slot * 512u,
            static_cast<std::uint16_t>(tmem_offset + slot),
            static_cast<std::uint16_t>(entries)};
        entries -= std::min<std::uint32_t>(entries, 256u);
    }
}

std::size_t GxFifo::ActiveTlutLoads(
    std::array<GxTlutLoad, kTextureUnitCount>& output) const noexcept
{
    std::size_t count = 0u;
    for (std::size_t unit = 0u; unit < kTextureUnitCount; ++unit) {
        const std::size_t reg = TlutRegister(unit);
        const GxTlutLoad& load = tlut_loads_[bp_[reg] & 0x03FFu];
        if (load.entry_count != 0u)
            output[count++] = load;
    }
    return count;
}

void GxFifo::ConsumeByte(std::uint8_t byte) noexcept
{
    switch (phase_) {
    case Phase::Opcode:
        opcode_ = byte;
        header_used_ = 0u;
        if (byte == kNop || byte == kUnknownMetrics) {
            ++stats_.commands;
        } else if (byte >= kLoadIndexedA && byte <= kLoadIndexedD &&
                   (byte & 7u) == 0u) {
            phase_ = Phase::IndexedXfPayload;
            header_needed_ = 4u;
        } else if (byte == kLoadCp) {
            phase_ = Phase::CpPayload;
            header_needed_ = 5u;
        } else if (byte == kLoadBp) {
            phase_ = Phase::BpPayload;
            header_needed_ = 4u;
        } else if (byte == kLoadXf) {
            phase_ = Phase::XfHeader;
            header_needed_ = 4u;
        } else if (byte == kCallDisplayList) {
            phase_ = Phase::DisplayListPayload;
            header_needed_ = 8u;
        } else if (byte == kInvalidateVertexCache) {
            ++stats_.commands;
            ++stats_.vertex_cache_invalidations;
            GxEvent event{};
            event.type = GxEventType::VertexCacheInvalidate;
            event.opcode = byte;
            Emit(event);
        } else if (IsDrawOpcode(byte)) {
            phase_ = Phase::DrawHeader;
            header_needed_ = 2u;
            draw_vat_ = byte & 7u;
        } else {
            Fail(GxFifoStatus::UnknownOpcode, byte);
        }
        break;

    case Phase::CpPayload:
    case Phase::BpPayload:
    case Phase::XfHeader:
    case Phase::DisplayListPayload:
    case Phase::DrawHeader:
    case Phase::IndexedXfPayload:
        header_[header_used_++] = byte;
        if (header_used_ != header_needed_)
            break;
        if (phase_ == Phase::IndexedXfPayload) {
            LoadIndexedXf();
        } else if (phase_ == Phase::CpPayload) {
            const std::uint8_t reg = header_[0];
            const std::uint32_t value = ReadBe32(header_.data() + 1);
            cp_[reg] = value;
            ++stats_.commands;
            ++stats_.cp_loads;
            GxEvent event{};
            event.type = GxEventType::CpRegister;
            event.opcode = opcode_;
            event.register_index = reg;
            event.value = value;
            Emit(event);
            phase_ = Phase::Opcode;
        } else if (phase_ == Phase::BpPayload) {
            const std::uint32_t raw = ReadBe32(header_.data());
            const std::uint8_t reg = static_cast<std::uint8_t>(raw >> 24u);
            const std::uint32_t incoming = raw & 0x00FFFFFFu;
            if (reg == kBpMaskRegister) {
                bp_value_mask_ = incoming;
            } else {
                WriteBp(reg, incoming);
                if (reg == 0x45u && (incoming & 0xFFu) == 0x02u) {
                    ++stats_.draw_done_requests;
                } else if (reg == 0x47u || reg == 0x48u) {
                    pe_token_ = static_cast<std::uint16_t>(incoming & 0xFFFFu);
                    ++stats_.token_writes;
                    if (reg == 0x48u) ++stats_.token_interrupts;
                } else if (reg == 0x65u) {
                    // TX_LOADTLUT1 completes the two-register palette-load
                    // command. TX_LOADTLUT0 (the source address) has already
                    // been retained in bp_[0x64] by the preceding BP write.
                    RecordTlutLoad();
                }
            }
            ++stats_.commands;
            ++stats_.bp_loads;
            GxEvent event{};
            event.type = GxEventType::BpRegister;
            event.opcode = opcode_;
            event.register_index = reg;
            // Report the register's resulting value, after any BP write mask.
            event.value = reg == kBpMaskRegister ? incoming : bp_[reg];
            if ((bp_events_[reg >> 5u] >> (reg & 31u) & 1u) != 0u) Emit(event);
            phase_ = Phase::Opcode;
        } else if (phase_ == Phase::XfHeader) {
            const std::uint32_t count_minus_one =
                (static_cast<std::uint32_t>(header_[0]) << 8u) | header_[1];
            const std::uint32_t count = count_minus_one + 1u;
            xf_address_ = static_cast<std::uint16_t>(
                (static_cast<std::uint16_t>(header_[2]) << 8u) | header_[3]);
            xf_index_ = 0u;
            if (count > kXfRegisterCount ||
                static_cast<std::uint32_t>(xf_address_) + count > kXfRegisterCount) {
                Fail(GxFifoStatus::InvalidRegisterRange, opcode_);
                break;
            }
            xf_count_ = static_cast<std::uint16_t>(count);
            payload_remaining_ = count * 4u;
            word_accumulator_ = 0u;
            word_bytes_ = 0u;
            phase_ = Phase::XfPayload;
            if (payload_remaining_ == 0u) phase_ = Phase::Opcode;
        } else if (phase_ == Phase::DisplayListPayload) {
            const std::uint32_t address = ReadBe32(header_.data());
            const std::uint32_t length = ReadBe32(header_.data() + 4);
            ++stats_.commands;
            ++stats_.display_lists;
            GxEvent event{};
            event.type = GxEventType::DisplayList;
            event.opcode = opcode_;
            event.address = address;
            event.length = length;
            const std::uint8_t display_list_opcode = opcode_;
            // A display list is a nested GX command stream. Return the parser
            // to Opcode phase before calling out so the executor can safely
            // feed the referenced bytes through this same parser recursively.
            phase_ = Phase::Opcode;
            header_used_ = 0u;
            header_needed_ = 0u;
            Emit(event);
            if (display_list_callback_ != nullptr &&
                !display_list_callback_(display_list_callback_context_, event) &&
                status_ == GxFifoStatus::Ok) {
                // Preserve a more specific nested-stream error if the nested
                // Feed already failed; otherwise report this CALL_DL itself.
                Fail(GxFifoStatus::InvalidDisplayList, display_list_opcode);
            }
        } else { // DrawHeader
            draw_vertex_count_ = static_cast<std::uint16_t>(
                (static_cast<std::uint16_t>(header_[0]) << 8u) | header_[1]);
            draw_vertex_size_ = static_cast<std::uint16_t>(VertexSize(cp_, draw_vat_));
            if (draw_vertex_size_ == 0u && draw_vertex_count_ != 0u) {
                Fail(GxFifoStatus::InvalidVertexLayout, opcode_);
                break;
            }
            const std::uint64_t total = static_cast<std::uint64_t>(draw_vertex_count_) *
                                        draw_vertex_size_;
            if (total > std::numeric_limits<std::uint32_t>::max()) {
                Fail(GxFifoStatus::PayloadTooLarge, opcode_);
                break;
            }
            draw_payload_total_ = static_cast<std::uint32_t>(total);
            draw_payload_offset_ = 0u;
            payload_remaining_ = draw_payload_total_;
            draw_event_ = {};
            draw_event_.type = GxEventType::Draw;
            draw_event_.opcode = opcode_;
            draw_event_.primitive = opcode_ & 0xF8u;
            draw_event_.vat = draw_vat_;
            draw_event_.vertex_count = draw_vertex_count_;
            draw_event_.vertex_size = draw_vertex_size_;
            draw_event_.length = draw_payload_total_;
            if (payload_remaining_ == 0u) FinishDraw();
            else phase_ = Phase::DrawPayload;
        }
        break;

    case Phase::XfPayload:
        word_accumulator_ = (word_accumulator_ << 8u) | byte;
        ++word_bytes_;
        --payload_remaining_;
        if (word_bytes_ == 4u)
            ConsumeXfWord(word_accumulator_);
        break;

    case Phase::DrawPayload:
        --payload_remaining_;
        if (payload_remaining_ == 0u)
            FinishDraw();
        break;
    }
}

void GxFifo::ConsumeXfWord(std::uint32_t value) noexcept
{
    xf_[xf_address_ + xf_index_] = value;
    GxEvent event{};
    event.type = GxEventType::XfRegister;
    event.opcode = opcode_;
    event.xf_address = static_cast<std::uint16_t>(xf_address_ + xf_index_);
    event.xf_count = xf_count_;
    event.value = value;
    Emit(event);
    ++xf_index_;
    word_accumulator_ = 0u;
    word_bytes_ = 0u;
    if (xf_index_ == xf_count_) {
        ++stats_.commands;
        ++stats_.xf_loads;
        phase_ = Phase::Opcode;
    }
}

void GxFifo::LoadIndexedXf() noexcept
{
    const std::uint32_t array = 12u + ((opcode_ - kLoadIndexedA) >> 3u);
    const std::uint32_t index =
        (static_cast<std::uint32_t>(header_[0]) << 8u) | header_[1];
    const std::uint32_t word =
        (static_cast<std::uint32_t>(header_[2]) << 8u) | header_[3];
    const std::uint32_t count = (word >> 12u) + 1u;
    const std::uint32_t xf_address = word & 0x0FFFu;
    const std::uint32_t source = cp_[0xA0u + array] + index * (cp_[0xB0u + array] & 0xFFu);
    phase_ = Phase::Opcode;
    ++stats_.commands;
    ++stats_.indexed_xf_loads;
    if (xf_address + count > kXfRegisterCount) {
        Fail(GxFifoStatus::InvalidRegisterRange, opcode_);
        return;
    }
    std::array<std::uint8_t, 64> bytes{};
    // No reader, or an unreadable array: the command is still consumed so the
    // stream stays in sync; XF keeps its previous contents.
    if (reader_ == nullptr ||
        !reader_(reader_context_, source, bytes.data(), count * 4u))
        return;
    for (std::uint32_t i = 0u; i < count; ++i) {
        xf_[xf_address + i] = ReadBe32(bytes.data() + i * 4u);
        GxEvent event{};
        event.type = GxEventType::XfRegister;
        event.opcode = opcode_;
        event.xf_address = static_cast<std::uint16_t>(xf_address + i);
        event.xf_count = static_cast<std::uint16_t>(count);
        event.value = xf_[xf_address + i];
        Emit(event);
    }
}

bool GxFifo::Feed(const std::uint8_t* bytes, std::size_t length) noexcept
{
    if (bytes == nullptr && length != 0u) {
        status_ = GxFifoStatus::InvalidArgument;
        return false;
    }
    if (status_ != GxFifoStatus::Ok)
        return false;
    stats_.bytes_received += length;
    std::size_t offset = 0u;
    while (offset < length) {
        if (phase_ == Phase::DrawPayload) {
            const std::size_t remaining = payload_remaining_;
            const std::size_t chunk =
                (length - offset < remaining) ? (length - offset) : remaining;
            const bool final_chunk = chunk == remaining;
            if (draw_callback_ != nullptr && chunk != 0u) {
                draw_callback_(draw_callback_context_, draw_event_,
                               bytes + offset, chunk,
                               draw_payload_offset_, final_chunk);
            }
            draw_payload_offset_ += static_cast<std::uint32_t>(chunk);
            payload_remaining_ -= static_cast<std::uint32_t>(chunk);
            offset += chunk;
            if (payload_remaining_ == 0u)
                FinishDraw();
            continue;
        }
        if (phase_ == Phase::XfPayload && word_bytes_ == 0u && length - offset >= 4u) {
            payload_remaining_ -= 4u;
            ConsumeXfWord(ReadBe32(bytes + offset));
            offset += 4u;
            continue;
        }
        // Texture and stage registers do nothing by themselves: most of the
        // stream. Take them whole when nobody listens.
        if (phase_ == Phase::Opcode && length - offset >= 5u && bytes[offset] == kLoadBp &&
            bytes[offset + 1u] >= 0x80u && bytes[offset + 1u] != kBpMaskRegister &&
            (bp_events_[bytes[offset + 1u] >> 5u] >> (bytes[offset + 1u] & 31u) & 1u) == 0u) {
            const std::uint32_t raw = ReadBe32(bytes + offset + 1u);
            WriteBp(static_cast<std::uint8_t>(raw >> 24u), raw & 0x00FFFFFFu);
            ++stats_.commands;
            ++stats_.bp_loads;
            offset += 5u;
            continue;
        }
        // Gather a command header; its last byte runs the command.
        if (phase_ != Phase::Opcode && phase_ != Phase::XfPayload)
            while (header_used_ + 1u < header_needed_ && length - offset > 1u)
                header_[header_used_++] = bytes[offset++];
        ConsumeByte(bytes[offset++]);
        if (status_ != GxFifoStatus::Ok)
            return false;
    }
    return status_ == GxFifoStatus::Ok;
}

} // namespace double_rock::gx
