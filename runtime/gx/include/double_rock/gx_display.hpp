#pragma once

#include <cstddef>
#include <cstdint>

namespace double_rock::gx {

struct GxRgbaFrameView {
    const std::uint8_t* pixels{};
    std::uint32_t width{};
    std::uint32_t height{};
    std::size_t stride_bytes{};
};

enum class GxDisplayStatus : std::uint8_t {
    Ok = 0,
    InvalidArgument,
    SizeOverflow,
    DestinationTooSmall,
    UnsupportedFramebufferFormat,
    PlatformUnavailable
};

// Copy a row-major RGBA8 source into libctru's portrait-oriented BGR8 screen
// framebuffer. The 3DS framebuffer storage is 240 columns x 400 rows while
// the visible top screen is 400 x 240 landscape pixels. This helper performs
// nearest-neighbour scaling, rotation and RGBA -> BGR conversion.
GxDisplayStatus CopyRgbaTo3dsBgr8(const GxRgbaFrameView& source,
                                 std::uint8_t* destination,
                                 std::uint16_t destination_width,
                                 std::uint16_t destination_height,
                                 std::size_t destination_size) noexcept;

// Presents an RGBA8 frame to the top screen using libctru's GSP framebuffer.
// Requires gfxInitDefault() (or equivalent BGR8 top-screen initialization).
// On non-3DS hosts this returns PlatformUnavailable.
GxDisplayStatus PresentTopScreen(const GxRgbaFrameView& frame) noexcept;

} // namespace double_rock::gx
