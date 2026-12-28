#include "double_rock/gx_stream_scanner.hpp"

#include "double_rock/gx_texture.hpp"

#include <algorithm>

namespace double_rock::gx {
namespace {
std::uint32_t Be32(const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint32_t>(p[0]) << 24u) | (static_cast<std::uint32_t>(p[1]) << 16u) |
           (static_cast<std::uint32_t>(p[2]) << 8u) | p[3];
}
} // namespace

void GxStreamScanner::Reset(const Sink& sink, const GxFifo& executor) noexcept
{
    sink_ = sink;
    cp_ = executor.cp();
    bp_ = executor.bp();
    vertex_size_known_ = 0u;
    header_used_ = header_needed_ = 0u;
    skip_ = 0u;
    copies_ = {};
    next_copy_ = 0u;
    bp_mask_ = 0x00FFFFFFu;
    draw_dones_ = draws_ = list_depth_ = 0u;
    textures_changed_ = known_ = true;
    broken_ = !executor.AtCommandBoundary();
}

void GxStreamScanner::Scan(const std::uint8_t* bytes, std::size_t length) noexcept
{
    while (length != 0u && !broken_) {
        if (skip_ != 0u) {
            const std::size_t part = std::min<std::size_t>(skip_, length);
            skip_ -= static_cast<std::uint32_t>(part);
            bytes += part;
            length -= part;
            continue;
        }
        if (header_needed_ == 0u && length >= 5u && *bytes == 0x61u) {
            Bp(Be32(bytes + 1));
            bytes += 5;
            length -= 5u;
            continue;
        }
        const std::uint8_t byte = *bytes++;
        --length;
        if (header_needed_ == 0u) {
            Opcode(byte);
            continue;
        }
        header_[header_used_++] = byte;
        if (header_used_ == header_needed_) {
            header_needed_ = 0u;
            Command();
        }
    }
}

void GxStreamScanner::Opcode(std::uint8_t opcode) noexcept
{
    opcode_ = opcode;
    header_used_ = 0u;
    if (opcode == 0x61u) header_needed_ = 4u;
    else if (opcode >= 0x80u && opcode <= 0xBFu && (opcode & 0xF8u) != 0x88u) header_needed_ = 2u;
    else if (opcode == 0x08u) header_needed_ = 5u;
    else if (opcode == 0x10u || opcode == 0x20u || opcode == 0x28u ||
             opcode == 0x30u || opcode == 0x38u) header_needed_ = 4u;
    else if (opcode == 0x40u) header_needed_ = 8u;
    else if (opcode != 0x00u && opcode != 0x44u && opcode != 0x48u) broken_ = true;
}

void GxStreamScanner::Command() noexcept
{
    if (opcode_ == 0x61u) {
        Bp(Be32(header_.data()));
    } else if (opcode_ >= 0x80u) {
        Draw();
    } else if (opcode_ == 0x08u) {
        cp_[header_[0]] = Be32(header_.data() + 1);
        vertex_size_known_ = 0u;
    } else if (opcode_ == 0x10u) {
        const std::uint32_t count = ((static_cast<std::uint32_t>(header_[0]) << 8u) | header_[1]) + 1u;
        const std::uint32_t address = (static_cast<std::uint32_t>(header_[2]) << 8u) | header_[3];
        if (address + count > GxFifo::kXfRegisterCount) broken_ = true;
        else skip_ = count * 4u;
    } else if (opcode_ == 0x40u) {
        // The executor reads the list itself, later: what it uses is unknown.
        known_ = false;
        const std::uint32_t address = Be32(header_.data());
        std::uint32_t left = Be32(header_.data() + 4);
        if (sink_.read == nullptr || list_depth_ >= 8u) {
            broken_ = true;
            return;
        }
        ++list_depth_;
        std::array<std::uint8_t, 256> part{};
        for (std::uint32_t at = 0u; left != 0u && !broken_;) {
            const std::uint32_t size = std::min<std::uint32_t>(left, part.size());
            if (!sink_.read(sink_.context, address + at, part.data(), size)) {
                broken_ = true;
                break;
            }
            Feed(part.data(), size);
            at += size;
            left -= size;
        }
        --list_depth_;
        if (skip_ != 0u || header_needed_ != 0u) broken_ = true;
    } else {
        known_ = false; // indexed XF load
    }
}

void GxStreamScanner::Bp(std::uint32_t raw) noexcept
{
    const std::uint32_t reg = raw >> 24u;
    const std::uint32_t incoming = raw & 0x00FFFFFFu;
    if (reg == 0xFEu) {
        bp_mask_ = incoming;
        return;
    }
    const std::uint32_t value = (bp_[reg] & ~bp_mask_) | (incoming & bp_mask_);
    bp_mask_ = 0x00FFFFFFu;
    if ((reg == 0u || (reg >= 0x28u && reg < 0x30u) || (reg >= 0x80u && reg < 0xC0u)) &&
        value != bp_[reg])
        textures_changed_ = true;
    bp_[reg] = value;
    if (reg == 0x45u) {
        if ((incoming & 0xFFu) != 0x02u) return;
        ++draw_dones_;
        const bool known = known_;
        known_ = true;
        textures_changed_ = true; // the next picture uses them again
        if (sink_.draw_done != nullptr) sink_.draw_done(sink_.context, known);
    } else if (reg == 0x65u) {
        const std::uint32_t entries = ((value >> 10u) & 0x3FFu) * 16u;
        if (entries != 0u && sink_.palette != nullptr)
            sink_.palette(sink_.context, bp_[0x64u] << 5u, entries * 2u);
    } else if (reg == 0x52u && (value & (1u << 14u)) == 0u) {
        // A copy to a texture, in rows of 4x4 tiles (8x4 for 8-bit formats,
        // which this counts double).
        const std::uint32_t rows = (((bp_[0x4Au] >> 10u) & 0x3FFu) + 4u) / 4u;
        const std::uint32_t stride = (bp_[0x4Du] & 0x3FFu) << 5u;
        const bool rgba8 = ((value >> 3u) & 0x0Fu) == 12u;
        const std::uint32_t row = (((bp_[0x4Au] & 0x3FFu) + 4u) / 4u) * (rgba8 ? 64u : 32u);
        const Copy copy{bp_[0x4Bu] << 5u, stride, (rows - 1u) * stride + row};
        Copy* slot = std::find_if(copies_.begin(), copies_.end(), [&](const Copy& known) {
            return known.address == copy.address;
        });
        if (slot == copies_.end()) slot = &copies_[next_copy_++ % copies_.size()];
        *slot = copy;
        textures_changed_ = true;
        if (sink_.uses != nullptr) sink_.uses(sink_.context, copy.address, copy.bytes);
    }
}

void GxStreamScanner::Draw() noexcept
{
    const unsigned vat = opcode_ & 7u;
    if ((vertex_size_known_ & (1u << vat)) == 0u) {
        vertex_size_[vat] = static_cast<std::uint16_t>(
            GxFifo::VertexSize(cp_, static_cast<std::uint8_t>(vat)));
        vertex_size_known_ = static_cast<std::uint8_t>(vertex_size_known_ | (1u << vat));
    }
    const std::uint32_t count = (static_cast<std::uint32_t>(header_[0]) << 8u) | header_[1];
    if (vertex_size_[vat] == 0u && count != 0u) {
        broken_ = true;
        return;
    }
    skip_ = count * vertex_size_[vat];
    ++draws_;
    // Attributes fetched through an index: modes 2 and 3 of the two-bit fields.
    if ((cp_[0x50u] & 0x00015400u) != 0u || (cp_[0x60u] & 0xAAAAu) != 0u) known_ = false;
    if (textures_changed_) {
        textures_changed_ = false;
        ReportTextures();
    }
}

void GxStreamScanner::ReportTextures() noexcept
{
    if (((bp_[0u] >> 16u) & 7u) != 0u) known_ = false; // indirect textures
    unsigned units = 0u;
    const std::uint32_t stages = ((bp_[0u] >> 10u) & 0x0Fu) + 1u;
    for (std::uint32_t stage = 0u; stage < stages; ++stage) {
        const std::uint32_t order = bp_[0x28u + stage / 2u] >> ((stage & 1u) * 12u);
        if ((order & 0x40u) != 0u) units |= 1u << (order & 7u);
    }
    for (unsigned unit = 0u; unit < 8u; ++unit) {
        if ((units & (1u << unit)) == 0u) continue;
        const std::uint32_t image0 = bp_[(unit < 4u ? 0x88u : 0xA4u) + unit];
        const std::uint32_t image3 = bp_[(unit < 4u ? 0x94u : 0xB0u) + unit];
        GxTextureInfo info{};
        info.width = (image0 & 0x3FFu) + 1u;
        info.height = ((image0 >> 10u) & 0x3FFu) + 1u;
        info.format = static_cast<GxTextureFormat>((image0 >> 20u) & 0x0Fu);
        std::size_t bytes = 0u;
        if (!GxTextureDecoder::EncodedSize(info, bytes)) continue; // never read
        // Titles declare a copied texture larger than the copy and keep their
        // own data behind it: MM9 copies 240 lines of a 256x244 texture. Only
        // the copied part is a picture.
        const std::uint32_t address = image3 << 5u;
        for (const Copy& copy : copies_)
            if (copy.bytes != 0u && copy.address == address &&
                copy.stride == bytes / ((info.height + 3u) / 4u))
                bytes = std::min<std::size_t>(bytes, copy.bytes);
        if (sink_.uses != nullptr)
            sink_.uses(sink_.context, address, static_cast<std::uint32_t>(bytes));
    }
}

} // namespace double_rock::gx
