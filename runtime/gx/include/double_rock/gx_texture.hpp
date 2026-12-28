#pragma once

#include <cstddef>
#include <cstdint>

namespace double_rock::gx {

enum class GxTextureFormat : std::uint8_t {
    I4 = 0,
    I8 = 1,
    IA4 = 2,
    IA8 = 3,
    RGB565 = 4,
    RGB5A3 = 5,
    RGBA8 = 6,
    C4 = 8,
    C8 = 9,
    C14X2 = 10,
    CMPR = 14
};

enum class GxPaletteFormat : std::uint8_t {
    IA8 = 0,
    RGB565 = 1,
    RGB5A3 = 2
};

enum class GxTextureStatus : std::uint8_t {
    Ok = 0,
    InvalidArgument,
    UnsupportedFormat,
    SizeOverflow,
    TruncatedTextureData,
    OutputBufferTooSmall,
    PaletteRequired,
    PaletteIndexOutOfRange
};

struct GxTextureInfo {
    std::uint32_t width{};
    std::uint32_t height{};
    GxTextureFormat format{GxTextureFormat::I4};
};

// Decodes tiled Wii/GameCube GX texture memory into linear RGBA8 pixels.
// Input and palette words are in guest big-endian byte order. No allocations
// are performed: callers own all buffers, which keeps this usable on ARMv6K.
class GxTextureDecoder {
public:
    // One palette entry of a C4, C8 or C14X2 texture as RGBA8.
    static bool DecodePaletteEntry(const std::uint8_t* data, GxPaletteFormat format,
                                   std::uint8_t* rgba) noexcept;
    static bool EncodedSize(const GxTextureInfo& info,
                            std::size_t& byte_count) noexcept;

    static GxTextureStatus Decode(
        const GxTextureInfo& info,
        const std::uint8_t* texture_data,
        std::size_t texture_size,
        GxPaletteFormat palette_format,
        const std::uint8_t* palette_data,
        std::size_t palette_entries,
        std::uint8_t* rgba8_output,
        std::size_t output_size) noexcept;
};

} // namespace double_rock::gx
