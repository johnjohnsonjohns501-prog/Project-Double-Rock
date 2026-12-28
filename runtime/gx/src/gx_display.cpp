#include "double_rock/gx_display.hpp"

#include <cstring>
#include <limits>

#ifdef __3DS__
#include <3ds.h>
#endif

namespace double_rock::gx {

GxDisplayStatus CopyRgbaTo3dsBgr8(const GxRgbaFrameView& source,
                                 std::uint8_t* destination,
                                 std::uint16_t destination_width,
                                 std::uint16_t destination_height,
                                 std::size_t destination_size) noexcept
{
    if (source.pixels == nullptr || destination == nullptr ||
        source.width == 0u || source.height == 0u ||
        destination_width == 0u || destination_height == 0u)
        return GxDisplayStatus::InvalidArgument;

    if (source.width > std::numeric_limits<std::size_t>::max() / 4u)
        return GxDisplayStatus::SizeOverflow;
    const std::size_t source_row_bytes = static_cast<std::size_t>(source.width) * 4u;
    if (source.stride_bytes < source_row_bytes)
        return GxDisplayStatus::InvalidArgument;
    if (source.height > std::numeric_limits<std::size_t>::max() / source.stride_bytes)
        return GxDisplayStatus::SizeOverflow;

    const std::size_t pixels = static_cast<std::size_t>(destination_width) *
                               static_cast<std::size_t>(destination_height);
    if (pixels > std::numeric_limits<std::size_t>::max() / 3u)
        return GxDisplayStatus::SizeOverflow;
    const std::size_t required = pixels * 3u;
    if (destination_size < required)
        return GxDisplayStatus::DestinationTooSmall;

    // libctru reports the top screen framebuffer as 240x400 in portrait
    // storage. Its visible landscape coordinate is (x=0..399, y=0..239).
    const std::uint32_t visible_width = destination_height;
    const std::uint32_t visible_height = destination_width;

    // Fit the Wii image without changing its aspect ratio. The New 3DS top
    // screen is 5:3, while the game VI image is 4:3; centring the fitted
    // image leaves narrow black side bars instead of stretching gameplay.
    std::uint32_t draw_width = visible_width;
    std::uint32_t draw_height = visible_height;
    if (static_cast<std::uint64_t>(visible_width) * source.height <=
        static_cast<std::uint64_t>(visible_height) * source.width) {
        draw_height = static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(source.height) * visible_width) /
            source.width);
        if (draw_height == 0u) draw_height = 1u;
    } else {
        draw_width = static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(source.width) * visible_height) /
            source.height);
        if (draw_width == 0u) draw_width = 1u;
    }

    const std::uint32_t offset_x = (visible_width - draw_width) / 2u;
    const std::uint32_t offset_y = (visible_height - draw_height) / 2u;

    // DR-151: walk the framebuffer in storage order (one column at a time,
    // bottom row first). Coordinates advance by quotient and remainder, which
    // gives exactly floor(n * source / draw) without dividing per pixel.
    const std::uint32_t step_x = source.width / draw_width;
    const std::uint32_t rest_x = source.width % draw_width;
    const std::uint32_t step_y = source.height / draw_height;
    const std::uint32_t rest_y = source.height % draw_height;
    const std::uint32_t last = draw_height - 1u;
    const std::uint32_t last_y = static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(last) * source.height / draw_height);
    const std::uint32_t last_error = static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(last) * source.height % draw_height);
    const std::uint32_t below = visible_height - offset_y - draw_height;
    std::uint32_t source_x = 0u, error_x = 0u;
    for (std::uint32_t x = 0; x < visible_width; ++x) {
        std::uint8_t* bgr = destination +
            static_cast<std::size_t>(x) * destination_width * 3u;
        if (x < offset_x || x >= offset_x + draw_width) {
            std::memset(bgr, 0, static_cast<std::size_t>(visible_height) * 3u);
            continue;
        }
        std::memset(bgr, 0, static_cast<std::size_t>(below) * 3u);
        bgr += static_cast<std::size_t>(below) * 3u;
        const std::uint8_t* rgba = source.pixels +
            static_cast<std::size_t>(last_y) * source.stride_bytes +
            static_cast<std::size_t>(source_x) * 4u;
        const std::size_t stride = source.stride_bytes;
        std::uint32_t error_y = last_error;
        for (std::uint32_t n = draw_height;; bgr += 3) {
            bgr[0] = rgba[2];
            bgr[1] = rgba[1];
            bgr[2] = rgba[0];
            if (--n == 0u) break;
            rgba -= step_y * stride;
            if (error_y < rest_y) {
                error_y += draw_height;
                rgba -= stride;
            }
            error_y -= rest_y;
        }
        std::memset(bgr + 3, 0, static_cast<std::size_t>(offset_y) * 3u);
        source_x += step_x;
        error_x += rest_x;
        if (error_x >= draw_width) {
            error_x -= draw_width;
            ++source_x;
        }
    }
    return GxDisplayStatus::Ok;
}

GxDisplayStatus PresentTopScreen(const GxRgbaFrameView& frame) noexcept
{
#ifdef __3DS__
    if (gfxGetScreenFormat(GFX_TOP) != GSP_BGR8_OES)
        return GxDisplayStatus::UnsupportedFramebufferFormat;

    std::uint16_t width = 0u;
    std::uint16_t height = 0u;
    std::uint8_t* framebuffer = gfxGetFramebuffer(
        GFX_TOP, GFX_LEFT, &width, &height);
    if (framebuffer == nullptr || width == 0u || height == 0u)
        return GxDisplayStatus::InvalidArgument;

    const std::size_t size = static_cast<std::size_t>(width) * height * 3u;
    const GxDisplayStatus copied = CopyRgbaTo3dsBgr8(
        frame, framebuffer, width, height, size);
    if (copied != GxDisplayStatus::Ok)
        return copied;

    // Only the picture just drawn: the console may be printing meanwhile.
    GSPGPU_FlushDataCache(framebuffer, static_cast<std::uint32_t>(size));
    gfxScreenSwapBuffers(GFX_TOP, false);
    return GxDisplayStatus::Ok;
#else
    (void)frame;
    return GxDisplayStatus::PlatformUnavailable;
#endif
}

} // namespace double_rock::gx
