#include "double_rock/gx_texture.hpp"

#include <limits>

namespace double_rock::gx {
namespace {
struct TileLayout {
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t bytes;
};

bool LayoutFor(GxTextureFormat format, TileLayout& layout) noexcept
{
    switch (format) {
    case GxTextureFormat::I4:
    case GxTextureFormat::C4: layout = {8u, 8u, 32u}; return true;
    case GxTextureFormat::I8:
    case GxTextureFormat::IA4:
    case GxTextureFormat::C8: layout = {8u, 4u, 32u}; return true;
    case GxTextureFormat::IA8:
    case GxTextureFormat::RGB565:
    case GxTextureFormat::RGB5A3:
    case GxTextureFormat::C14X2: layout = {4u, 4u, 32u}; return true;
    case GxTextureFormat::RGBA8: layout = {4u, 4u, 64u}; return true;
    case GxTextureFormat::CMPR: layout = {8u, 8u, 32u}; return true;
    default: return false;
    }
}

std::uint32_t ReadBe16(const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint32_t>(p[0]) << 8u) | p[1];
}

std::uint32_t ReadBe32(const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint32_t>(p[0]) << 24u) |
           (static_cast<std::uint32_t>(p[1]) << 16u) |
           (static_cast<std::uint32_t>(p[2]) << 8u) | p[3];
}

std::uint8_t Expand4(std::uint32_t value) noexcept
{
    return static_cast<std::uint8_t>((value & 15u) * 17u);
}
std::uint8_t Expand5(std::uint32_t value) noexcept
{
    return static_cast<std::uint8_t>(((value & 31u) * 255u + 15u) / 31u);
}
std::uint8_t Expand6(std::uint32_t value) noexcept
{
    return static_cast<std::uint8_t>(((value & 63u) * 255u + 31u) / 63u);
}
std::uint8_t Expand3(std::uint32_t value) noexcept
{
    return static_cast<std::uint8_t>(((value & 7u) * 255u + 3u) / 7u);
}

void Decode565(std::uint32_t value, std::uint8_t* rgba) noexcept
{
    rgba[0] = Expand5(value >> 11u);
    rgba[1] = Expand6(value >> 5u);
    rgba[2] = Expand5(value);
    rgba[3] = 255u;
}

void Decode5A3(std::uint32_t value, std::uint8_t* rgba) noexcept
{
    if ((value & 0x8000u) != 0u) {
        rgba[0] = Expand5(value >> 10u);
        rgba[1] = Expand5(value >> 5u);
        rgba[2] = Expand5(value);
        rgba[3] = 255u;
    } else {
        rgba[0] = Expand4(value >> 8u);
        rgba[1] = Expand4(value >> 4u);
        rgba[2] = Expand4(value);
        rgba[3] = Expand3(value >> 12u);
    }
}

bool DecodePaletteColor(const std::uint8_t* data, GxPaletteFormat format,
                        std::uint8_t* rgba) noexcept
{
    const std::uint32_t value = ReadBe16(data);
    switch (format) {
    case GxPaletteFormat::IA8:
        rgba[0] = data[1]; rgba[1] = data[1]; rgba[2] = data[1]; rgba[3] = data[0];
        return true;
    case GxPaletteFormat::RGB565: Decode565(value, rgba); return true;
    case GxPaletteFormat::RGB5A3: Decode5A3(value, rgba); return true;
    default: return false;
    }
}

void DecodeCmprColor(std::uint16_t value, std::uint8_t* rgba) noexcept
{
    Decode565(value, rgba);
}

void DecodeCmprColors(const std::uint8_t* block, std::uint8_t (&colors)[4][4]) noexcept
{
    const std::uint16_t c0 = static_cast<std::uint16_t>(ReadBe16(block));
    const std::uint16_t c1 = static_cast<std::uint16_t>(ReadBe16(block + 2u));
    DecodeCmprColor(c0, colors[0]);
    DecodeCmprColor(c1, colors[1]);
    if (c0 > c1) {
        for (unsigned c = 0; c < 3u; ++c) {
            colors[2][c] = static_cast<std::uint8_t>((2u * colors[0][c] + colors[1][c]) / 3u);
            colors[3][c] = static_cast<std::uint8_t>((colors[0][c] + 2u * colors[1][c]) / 3u);
        }
        colors[2][3] = colors[3][3] = 255u;
    } else {
        for (unsigned c = 0; c < 3u; ++c)
            colors[2][c] = static_cast<std::uint8_t>((colors[0][c] + colors[1][c]) / 2u);
        colors[2][3] = 255u;
        colors[3][0] = colors[3][1] = colors[3][2] = colors[3][3] = 0u;
    }
}

bool CheckedMultiply(std::size_t a, std::size_t b, std::size_t& out) noexcept
{
    // The ARM11 has no divide instruction, so test the wide product instead.
    const std::uint64_t product = static_cast<std::uint64_t>(a) * b;
    if (product > std::numeric_limits<std::size_t>::max())
        return false;
    out = static_cast<std::size_t>(product);
    return true;
}

} // namespace

bool GxTextureDecoder::EncodedSize(const GxTextureInfo& info,
                                   std::size_t& byte_count) noexcept
{
    byte_count = 0u;
    if (info.width == 0u || info.height == 0u ||
        info.width > 16384u || info.height > 16384u)
        return false;
    TileLayout layout{};
    if (!LayoutFor(info.format, layout)) return false;
    const std::size_t columns =
        (static_cast<std::size_t>(info.width) + layout.width - 1u) / layout.width;
    const std::size_t rows =
        (static_cast<std::size_t>(info.height) + layout.height - 1u) / layout.height;
    std::size_t tiles = 0u;
    if (!CheckedMultiply(columns, rows, tiles) ||
        !CheckedMultiply(tiles, layout.bytes, byte_count)) {
        byte_count = 0u;
        return false;
    }
    return true;
}

GxTextureStatus GxTextureDecoder::Decode(
    const GxTextureInfo& info, const std::uint8_t* texture_data,
    std::size_t texture_size, GxPaletteFormat palette_format,
    const std::uint8_t* palette_data, std::size_t palette_entries,
    std::uint8_t* output, std::size_t output_size) noexcept
{
    if (texture_data == nullptr || output == nullptr || info.width == 0u || info.height == 0u)
        return GxTextureStatus::InvalidArgument;
    std::size_t encoded_size = 0u;
    if (!EncodedSize(info, encoded_size)) {
        TileLayout unused{};
        return LayoutFor(info.format, unused) ? GxTextureStatus::SizeOverflow
                                               : GxTextureStatus::UnsupportedFormat;
    }
    if (texture_size < encoded_size) return GxTextureStatus::TruncatedTextureData;
    std::size_t pixels = 0u, required_output = 0u;
    if (!CheckedMultiply(info.width, info.height, pixels) ||
        !CheckedMultiply(pixels, 4u, required_output))
        return GxTextureStatus::SizeOverflow;
    if (output_size < required_output) return GxTextureStatus::OutputBufferTooSmall;

    const bool indexed = info.format == GxTextureFormat::C4 ||
                         info.format == GxTextureFormat::C8 ||
                         info.format == GxTextureFormat::C14X2;
    if (indexed && (palette_data == nullptr || palette_entries == 0u))
        return GxTextureStatus::PaletteRequired;
    if (indexed) {
        const std::size_t maximum = info.format == GxTextureFormat::C4 ? 16u :
                                    info.format == GxTextureFormat::C8 ? 256u : 16384u;
        if (palette_entries > maximum) return GxTextureStatus::InvalidArgument;
    }

    TileLayout layout{};
    (void)LayoutFor(info.format, layout);
    const std::size_t tiles_per_row =
        (static_cast<std::size_t>(info.width) + layout.width - 1u) / layout.width;
    // Tiles are 4 or 8 texels on a side: shifts and masks replace divisions.
    const std::uint32_t shift_x = layout.width == 8u ? 3u : 2u;
    const std::uint32_t shift_y = layout.height == 8u ? 3u : 2u;
    const std::uint8_t* cmpr_block = nullptr; // whose colours are in cmpr_colors
    std::uint8_t cmpr_colors[4][4]{};
    std::uint32_t cmpr_selectors = 0u;
    for (std::uint32_t y = 0u; y < info.height; ++y) {
        for (std::uint32_t x = 0u; x < info.width; ++x) {
            const std::size_t tile_x = x >> shift_x;
            const std::size_t tile_y = y >> shift_y;
            const std::size_t tile_index = tile_y * tiles_per_row + tile_x;
            const std::size_t tile_offset = tile_index * layout.bytes;
            const std::uint32_t lx = x & (layout.width - 1u);
            const std::uint32_t ly = y & (layout.height - 1u);
            const std::size_t pixel = static_cast<std::size_t>(ly) * layout.width + lx;
            const std::uint8_t* tile = texture_data + tile_offset;
            std::uint8_t* rgba = output + (static_cast<std::size_t>(y) * info.width + x) * 4u;

            switch (info.format) {
            case GxTextureFormat::I4: {
                const std::uint8_t v = tile[pixel / 2u];
                const std::uint8_t intensity = Expand4((pixel & 1u) == 0u ? v >> 4u : v);
                rgba[0] = rgba[1] = rgba[2] = intensity; rgba[3] = 255u;
                break;
            }
            case GxTextureFormat::I8: {
                const std::uint8_t v = tile[pixel];
                rgba[0] = rgba[1] = rgba[2] = v; rgba[3] = 255u;
                break;
            }
            case GxTextureFormat::IA4: {
                const std::uint8_t v = tile[pixel];
                const std::uint8_t intensity = Expand4(v);
                rgba[0] = rgba[1] = rgba[2] = intensity;
                rgba[3] = Expand4(v >> 4u);
                break;
            }
            case GxTextureFormat::IA8: {
                const std::uint8_t* p = tile + pixel * 2u;
                rgba[0] = rgba[1] = rgba[2] = p[1]; rgba[3] = p[0];
                break;
            }
            case GxTextureFormat::RGB565:
                Decode565(ReadBe16(tile + pixel * 2u), rgba); break;
            case GxTextureFormat::RGB5A3:
                Decode5A3(ReadBe16(tile + pixel * 2u), rgba); break;
            case GxTextureFormat::RGBA8: {
                const std::uint8_t* ar = tile + pixel * 2u;
                const std::uint8_t* gb = tile + 32u + pixel * 2u;
                rgba[0] = ar[1]; rgba[1] = gb[0]; rgba[2] = gb[1]; rgba[3] = ar[0];
                break;
            }
            case GxTextureFormat::C4:
            case GxTextureFormat::C8:
            case GxTextureFormat::C14X2: {
                std::uint32_t index = 0u;
                if (info.format == GxTextureFormat::C4) {
                    const std::uint8_t v = tile[pixel / 2u];
                    index = (pixel & 1u) == 0u ? v >> 4u : v & 15u;
                } else if (info.format == GxTextureFormat::C8) {
                    index = tile[pixel];
                } else {
                    index = ReadBe16(tile + pixel * 2u) & 0x3FFFu;
                }
                if (index >= palette_entries) return GxTextureStatus::PaletteIndexOutOfRange;
                if (!DecodePaletteColor(palette_data + index * 2u, palette_format, rgba))
                    return GxTextureStatus::InvalidArgument;
                break;
            }
            case GxTextureFormat::CMPR: {
                const std::uint32_t sub_x = lx / 4u;
                const std::uint32_t sub_y = ly / 4u;
                const std::uint8_t* block = tile + (sub_y * 2u + sub_x) * 8u;
                if (block != cmpr_block) {
                    DecodeCmprColors(block, cmpr_colors);
                    cmpr_selectors = ReadBe32(block + 4u);
                    cmpr_block = block;
                }
                const std::uint32_t selector =
                    (cmpr_selectors >> (2u * ((ly & 3u) * 4u + (lx & 3u)))) & 3u;
                for (unsigned c = 0; c < 4u; ++c) rgba[c] = cmpr_colors[selector][c];
                break;
            }
            default: return GxTextureStatus::UnsupportedFormat;
            }
        }
    }
    return GxTextureStatus::Ok;
}

bool GxTextureDecoder::DecodePaletteEntry(const std::uint8_t* data, GxPaletteFormat format,
                                          std::uint8_t* rgba) noexcept
{
    return DecodePaletteColor(data, format, rgba);
}

} // namespace double_rock::gx
