#include "double_rock/gx_display.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>

namespace {
int failures = 0;
void Check(bool condition, const char* name)
{
    if (!condition) {
        std::printf("[FAIL] %s\n", name);
        ++failures;
    } else {
        std::printf("[PASS] %s\n", name);
    }
}
}

int main()
{
    using namespace double_rock::gx;

    // Visible 3x2 source copied into a 2x3 portrait storage target.
    const std::array<std::uint8_t, 24> source_pixels{{
        255, 0, 0, 255,    0, 255, 0, 255,    0, 0, 255, 255,
        255, 255, 0, 255,  255, 0, 255, 255,  0, 255, 255, 255
    }};
    const GxRgbaFrameView source{source_pixels.data(), 3u, 2u, 12u};
    std::array<std::uint8_t, 18> destination{};
    const auto status = CopyRgbaTo3dsBgr8(
        source, destination.data(), 2u, 3u, destination.size());
    Check(status == GxDisplayStatus::Ok,
          "copies a row-major RGBA frame into portrait BGR8 storage");

    // Destination layout index = x*2 + (1-y). Verify all six pixels.
    const auto pixel = [&](std::size_t index, std::uint8_t b,
                           std::uint8_t g, std::uint8_t r) {
        return destination[index * 3u] == b &&
               destination[index * 3u + 1u] == g &&
               destination[index * 3u + 2u] == r;
    };
    Check(pixel(1u, 0u, 0u, 255u) && pixel(3u, 0u, 255u, 0u) &&
          pixel(5u, 255u, 0u, 0u),
          "rotates landscape row zero into sideways BGR framebuffer order");
    Check(pixel(0u, 0u, 255u, 255u) && pixel(2u, 255u, 0u, 255u) &&
          pixel(4u, 255u, 255u, 0u),
          "rotates landscape row one into sideways BGR framebuffer order");

    Check(CopyRgbaTo3dsBgr8(source, destination.data(), 2u, 3u, 17u) ==
          GxDisplayStatus::DestinationTooSmall,
          "rejects an undersized display framebuffer");

    // A square source in a wide landscape target must be pillarboxed.
    const std::array<std::uint8_t, 16> square_pixels{{
        255, 0, 0, 255, 255, 0, 0, 255,
        255, 0, 0, 255, 255, 0, 0, 255
    }};
    const GxRgbaFrameView square{square_pixels.data(), 2u, 2u, 8u};
    std::array<std::uint8_t, 24> wide_destination{};
    Check(CopyRgbaTo3dsBgr8(square, wide_destination.data(), 2u, 4u,
                            wide_destination.size()) == GxDisplayStatus::Ok,
          "fits the source frame without stretching its aspect ratio");
    const auto wide_pixel = [&](std::size_t x, std::size_t y,
                                std::uint8_t b, std::uint8_t g,
                                std::uint8_t r) {
        const std::size_t index = x * 2u + (1u - y);
        return wide_destination[index * 3u] == b &&
               wide_destination[index * 3u + 1u] == g &&
               wide_destination[index * 3u + 2u] == r;
    };
    Check(wide_pixel(0u, 0u, 0u, 0u, 0u) &&
          wide_pixel(3u, 1u, 0u, 0u, 0u),
          "fills the unused top-screen sides with black pillar bars");
    Check(wide_pixel(1u, 0u, 0u, 0u, 255u) &&
          wide_pixel(2u, 1u, 0u, 0u, 255u),
          "places the image in the centred viewport");

    GxRgbaFrameView bad_stride{source_pixels.data(), 3u, 2u, 11u};
    Check(CopyRgbaTo3dsBgr8(bad_stride, destination.data(), 2u, 3u,
                            destination.size()) == GxDisplayStatus::InvalidArgument,
          "rejects a source stride shorter than one RGBA row");

    GxRgbaFrameView null_frame{};
    Check(CopyRgbaTo3dsBgr8(null_frame, destination.data(), 2u, 3u,
                            destination.size()) == GxDisplayStatus::InvalidArgument,
          "rejects a null source frame");

#ifndef __3DS__
    Check(PresentTopScreen(source) == GxDisplayStatus::PlatformUnavailable,
          "host build reports hardware presentation unavailable");
#endif

    std::printf("GX display tests: %d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
