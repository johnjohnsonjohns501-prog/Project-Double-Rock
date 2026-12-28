#include "double_rock/gx_efb.hpp"
#include "double_rock/gx_bp_state.hpp"
#include "double_rock/gx_display.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {
unsigned failures = 0u;
void Check(bool condition, const char* name)
{
    if (condition) std::printf("[PASS] %s\n", name);
    else { std::printf("[FAIL] %s\n", name); ++failures; }
}

double_rock::gx::GxTriangle MakeTriangle(float depth, bool viewport)
{
    using namespace double_rock::gx;
    GxTriangle triangle{};
    const float xy[3][2] = {{4.0f, 4.0f}, {28.0f, 4.0f}, {4.0f, 28.0f}};
    for (std::size_t i = 0u; i < 3u; ++i) {
        GxVertex& vertex = triangle.vertices[i];
        vertex.has_position = true;
        vertex.has_screen_position = viewport;
        vertex.screen_position = {xy[i][0], xy[i][1], depth};
        vertex.color_mask = 1u;
        vertex.colors[0] = {1.0f, 0.0f, 0.0f, 1.0f};
    }
    return triangle;
}
}

// Draws the same randomised 2D quads through the reference rasterizer and the
// fast path and compares every EFB byte.
void CompareFastPath()
{
    using namespace double_rock::gx;
    constexpr std::uint32_t kW = 96u, kH = 80u;
    static std::array<std::uint8_t, 65536u> texture;
    // Reference, fast triangles, fast rectangles.
    static std::array<std::uint8_t, kW * kH * 4u> color[3];
    static std::array<float, kW * kH> depth[3];
    static GxEfbSurface surface[3];
    std::uint64_t opaque_differences = 0u, blend_excess = 0u, refused = 0u;
    std::uint32_t seed = 12345u;
    const auto random = [&seed](std::uint32_t limit) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8u) % limit;
    };
    for (auto& byte : texture) byte = static_cast<std::uint8_t>(random(256u));
    const auto read = [](void*, std::uint32_t address, void* out, std::size_t length) {
        for (std::size_t i = 0u; i < length; ++i)
            static_cast<std::uint8_t*>(out)[i] = texture[(address + i) & 0xFFFFu];
        return true;
    };
    std::uint64_t bytes = 0u, off = 0u, fast = 0u, draws = 0u;
    unsigned worst = 0u;
    static GxBpState bp;
    for (std::size_t i = 0u; i < 3u; ++i) {
        surface[i].Initialize(color[i].data(), color[i].size(), depth[i].data(),
                              depth[i].size(), kW, kH);
        surface[i].SetFragmentState(&bp, nullptr, read);
    }
    surface[0].SetFastPathEnabled(false);
    static constexpr std::uint8_t kFormats[] = {0u, 1u, 2u, 3u, 4u, 5u, 6u, 14u, 8u, 9u};
    // Palettes for the last two, taken from the texture memory as well.
    GxTlutLoad palette{0x8000u, 0u, 256u};
    for (unsigned round = 0u; round < 400u; ++round) {
        std::array<std::uint32_t, GxBpState::kRegisterCount> r{};
        r[0x00u] = 0x000011u | (random(2u) << 14u);
        r[0x28u] = 1u << 6u;
        r[0x40u] = 1u | (3u << 1u) | (random(2u) << 4u);
        r[0x41u] = 0x0004BCu | random(2u);
        const std::uint32_t w = 8u + random(56u), h = 8u + random(40u);
        r[0x80u] = random(3u) | (random(3u) << 2u) | (random(2u) * 0x90u);
        r[0x88u] = (w - 1u) | ((h - 1u) << 10u) |
                   (static_cast<std::uint32_t>(kFormats[random(10u)]) << 20u);
        r[0x98u] = random(3u) << 10u;
        palette.entry_count = (r[0x88u] >> 20u) == 8u ? 16u : 256u;
        const bool modulate = random(2u) != 0u;
        r[0xC0u] = modulate ? 0x08F8AFu : 0x08FFF8u;
        r[0xC1u] = modulate ? 0x08F2F0u : 0x08FFC0u;
        bp.Decode(r, &palette, 1u);
        const float x = static_cast<float>(random(kW)) - 16.0f;
        const float y = static_cast<float>(random(kH)) - 16.0f;
        // Mostly 1:1, as titles draw, plus scaled rectangles.
        const float scale = random(2u) != 0u ? 1.0f : 0.5f + static_cast<float>(random(5u)) * 0.37f;
        const float qw = static_cast<float>(w) * scale, qh = static_cast<float>(h) * scale;
        const float z = static_cast<float>(random(4u) * 1000u);
        const float tint = static_cast<float>(random(256u)) / 255.0f;
        GxVertex q[4]{};
        for (std::size_t i = 0u; i < 4u; ++i) {
            const bool right = i == 2u || i == 3u, bottom = i == 0u || i == 3u;
            q[i].has_position = q[i].has_screen_position = true;
            q[i].screen_position = {x + (right ? qw : 0.0f), y + (bottom ? qh : 0.0f), z};
            q[i].color_mask = 1u;
            q[i].colors[0] = {tint, 1.0f, tint * 0.5f, random(2u) != 0u ? 1.0f : tint};
            q[i].colors[0][3] = q[0].colors[0][3];
            q[i].texcoord_mask = 1u;
            q[i].texcoords[0] = {right ? 1.0f : 0.0f, bottom ? 1.0f : 0.0f};
        }
        if (!surface[2].SubmitQuad(q)) { // too large: drawn as triangles
            ++refused;
            GxTriangle triangle{};
            triangle.vertices = {q[0], q[1], q[2]};
            surface[2].SubmitTriangle(triangle);
            triangle.vertices = {q[0], q[2], q[3]};
            surface[2].SubmitTriangle(triangle);
        }
        surface[2].EndDraw();
        for (std::size_t n = 0u; n < 2u; ++n) {
            GxEfbSurface& target = surface[n];
            GxTriangle triangle{};
            triangle.vertices = {q[0], q[1], q[2]};
            target.SubmitTriangle(triangle);
            triangle.vertices = {q[0], q[2], q[3]};
            target.SubmitTriangle(triangle);
            target.EndDraw();
        }
        draws += 2u;
        // Pixels on the shared edge get blended twice as triangles, once as a
        // rectangle. Otherwise only the last bit of a filtered colour may differ,
        // and a texel picked exactly on a boundary.
        std::uint64_t different = 0u;
        for (std::size_t i = 0u; i < depth[1].size(); ++i) {
            bool far = std::memcmp(&depth[1][i], &depth[2][i], 4u) != 0;
            for (std::size_t c = i * 4u; c < i * 4u + 4u; ++c)
                far = far || color[1][c] > color[2][c] + 1 || color[2][c] > color[1][c] + 1;
            different += far ? 1u : 0u;
        }
        if ((r[0x41u] & 1u) == 0u) opaque_differences += different;
        else if (different > kW + kH) ++blend_excess;
        color[2] = color[1];
        depth[2] = depth[1];
        // A sprite scanline as MM9 draws it: a one-pixel line, one t row.
        const std::uint32_t row = random(h);
        q[0].screen_position = {x, y + 1.0f, z};
        q[1].screen_position = {x + static_cast<float>(w), y + 1.0f, z};
        q[0].texcoords[0] = {0.0f, static_cast<float>(row) / static_cast<float>(h)};
        q[1].texcoords[0] = {1.0f, static_cast<float>(row + 1u) / static_cast<float>(h)};
        r[0x22u] = 6u;
        r[0x80u] &= 0xFu;
        bp.Decode(r, &palette, 1u);
        for (auto& target : surface) {
            GxTriangle line{};
            line.source_primitive = 0xA8u;
            line.vertices = {q[0], q[1], q[1]};
            target.SubmitTriangle(line);
            target.EndDraw();
        }
        draws += 2u;
        // Compare per draw, then resynchronise so differences do not compound.
        for (std::size_t i = 0u; i < color[0].size(); ++i) {
            const int delta = static_cast<int>(color[0][i]) - static_cast<int>(color[1][i]);
            const unsigned size = static_cast<unsigned>(delta < 0 ? -delta : delta);
            ++bytes;
            if (size > 2u) ++off;
            if (size > worst) worst = size;
        }
        color[1] = color[0];
        depth[1] = depth[0];
        color[2] = color[0];
        depth[2] = depth[0];
    }
    fast = surface[1].stats().fast_triangles;
    std::printf("fast path: %llu of %llu triangles, %llu of %llu bytes differ by more than 2, worst %u\n",
                static_cast<unsigned long long>(fast), static_cast<unsigned long long>(draws),
                static_cast<unsigned long long>(off), static_cast<unsigned long long>(bytes), worst);
    Check(refused < 40u && opaque_differences < 5u && blend_excess == 0u,
          "rectangles match their two triangles");
    Check(fast == draws && surface[0].stats().fast_triangles == 0u,
          "fast path accepts every flat 2D quad");
    // Texels chosen exactly on a boundary may round either way when scaling.
    Check(off * 2000u < bytes, "fast path matches the reference rasterizer");
}

// Random frames of an off-screen pass, a texture copy and a display pass, with
// and without the screen-size path. Every pixel sent to the 3DS must match.
void CompareHalfDisplay()
{
    using namespace double_rock::gx;
    constexpr std::uint32_t kW = 640u, kH = 528u;
    static std::array<std::uint8_t, 262144u> texture;
    static std::array<std::uint8_t, kW * kH * 4u> color[2];
    static std::array<float, kW * kH> depth[2];
    static std::array<std::uint8_t, 320u * 240u * 4u> half_color;
    static std::array<float, 320u * 240u> half_depth;
    static std::array<std::uint8_t, 400u * 240u * 3u> screen[2];
    static GxEfbSurface surface[2];
    static GxBpState bp;
    std::uint32_t seed = 777u;
    const auto random = [&seed](std::uint32_t limit) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8u) % limit;
    };
    for (auto& byte : texture) byte = static_cast<std::uint8_t>(random(256u));
    const auto read = [](void*, std::uint32_t address, void* out, std::size_t length) {
        for (std::size_t i = 0u; i < length; ++i)
            static_cast<std::uint8_t*>(out)[i] = texture[(address + i) & 0x3FFFFu];
        return true;
    };
    for (std::size_t i = 0u; i < 2u; ++i) {
        surface[i].Initialize(color[i].data(), color[i].size(), depth[i].data(),
                              depth[i].size(), kW, kH);
        surface[i].SetFragmentState(&bp, nullptr, read);
    }
    surface[1].SetHalfDisplayBuffers(half_color.data(), half_depth.data());
    const auto write = [&](std::uint8_t reg, std::uint32_t value) {
        GxEvent event{};
        event.type = GxEventType::BpRegister;
        event.register_index = reg;
        event.value = value;
        for (auto& target : surface) GxEfbSurface::EventCallbackThunk(&target, event);
    };
    const auto quad = [&](float x, float y, float w, float h, float z, float s1,
                          float t1, float shade, float alpha) {
        const float px[4] = {x, x, x + w, x + w}, py[4] = {y + h, y, y, y + h};
        GxVertex q[4]{};
        for (std::size_t i = 0u; i < 4u; ++i) {
            q[i].has_position = q[i].has_screen_position = true;
            q[i].screen_position = {px[i], py[i], z};
            q[i].color_mask = 1u;
            q[i].colors[0] = {shade, shade, shade, alpha};
            q[i].texcoord_mask = 1u;
            q[i].texcoords[0] = {i > 1u ? s1 : 0.0f, i == 0u || i == 3u ? t1 : 0.0f};
        }
        for (auto& target : surface) {
            GxTriangle t{};
            t.vertices = {q[0], q[1], q[2]};
            target.SubmitTriangle(t);
            t.vertices = {q[0], q[2], q[3]};
            target.SubmitTriangle(t);
            target.EndDraw();
        }
    };
    unsigned different = 0u, seams = 0u, rounded = 0u;
    for (unsigned frame = 0u; frame < 40u; ++frame) {
        std::array<std::uint32_t, GxBpState::kRegisterCount> r{};
        r[0x00u] = 0x000011u;
        r[0x28u] = 1u << 6u;
        r[0x40u] = 0x17u;
        r[0x41u] = 0x0004BDu;
        r[0xC0u] = 0x08F8AFu;
        r[0xC1u] = 0x08F2F0u;
        write(0x40u, 0x17u);
        write(0x41u, 0x0004BDu);
        write(0x4Fu, 0xFF00u);
        write(0x50u, frame % 5u == 4u ? 0x4422u : 0u);
        write(0x51u, 0xFFFFFFu);
        // Off-screen pass and a cleared texture copy that nothing may write.
        r[0x88u] = 63u | (63u << 10u) | (4u << 20u);
        bp.Decode(r);
        quad(0.0f, 8.0f, 256.0f, 224.0f, 100.0f, 1.0f, 1.0f, 1.0f, 1.0f);
        write(0x49u, 0u);
        write(0x4Au, (239u << 10u) | 255u);
        write(0x52u, 0x010843u);
        // Display pass: up to three layers, sometimes blended or partial.
        const unsigned layers = 1u + random(3u);
        for (unsigned i = 0u; i < layers; ++i) {
            const bool alpha_texture = random(4u) == 0u;
            r[0x88u] = 255u | (239u << 10u) | ((alpha_texture ? 5u : 4u) << 20u);
            r[0x94u] = random(64u);
            r[0x80u] = random(4u) == 0u ? 0x90u : 0u;
            r[0x40u] = random(5u) == 0u ? 0u : 0x17u;
            bp.Decode(r);
            const float z = 1000.0f - static_cast<float>(random(3u)) * 100.0f;
            const float shade = static_cast<float>(random(256u)) / 255.0f;
            const float alpha = random(3u) == 0u ? 0.5f : 1.0f;
            if (random(3u) == 0u) quad(-96.0f, 0.0f, 832.0f, 480.0f, z, 1.0f, 1.0f, shade, alpha);
            else if (random(4u) == 0u) quad(33.0f, 21.0f, 590.0f, 440.0f, z, 1.0f, 1.0f, shade, alpha);
            else quad(0.0f, 0.0f, 640.0f, 480.0f, z, 1.0f, 1.0f, shade, alpha);
        }
        if (random(6u) == 0u) quad(50.0f, 60.0f, 40.0f, 30.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f);
        write(0x4Au, (479u << 10u) | 639u);
        write(0x52u, random(8u) == 0u ? 0x004003u : 0x004803u);
        for (std::size_t i = 0u; i < 2u; ++i)
            (void)CopyRgbaTo3dsBgr8(surface[i].display_view(), screen[i].data(), 240u, 400u,
                                    screen[i].size());
        // Half-size coordinates round differently, so allow one step of 255.
        for (std::size_t i = 0u; i < screen[0].size(); ++i) {
            const int delta = static_cast<int>(screen[0][i]) - screen[1][i];
            if (delta != 0) ++rounded;
            if (delta < -1 || delta > 1) ++different;
        }
    }
    std::printf("half display: %u of 40 pictures at screen size, %llu triangles hidden\n",
                static_cast<unsigned>(surface[1].stats().half_pictures),
                static_cast<unsigned long long>(surface[1].stats().occluded_triangles));
    Check(different == 0u && rounded < 5000u, // of 11.5 million bytes
          "screen-size display passes show the same pictures");
    Check(surface[1].stats().half_pictures > 20u && surface[1].stats().half_pictures < 40u &&
          surface[1].stats().occluded_triangles != 0u && surface[0].stats().half_pictures == 0u,
          "display passes use the screen-size path and fall back when they must");

    // 256 texels over 640 pixels: every fifth centre is on a texel boundary.
    std::array<std::uint32_t, GxBpState::kRegisterCount> r{};
    r[0x28u] = 1u << 6u;
    r[0x41u] = 0x18u;
    r[0x88u] = 255u | (239u << 10u) | (4u << 20u);
    r[0xC0u] = 0x08FFF8u;
    r[0xC1u] = 0x08FFC0u;
    bp.Decode(r);
    for (std::size_t row = 0u; row < 60u; ++row) // every texel row the same
        for (std::size_t i = 0u; i < 2048u; ++i)
            texture[row * 2048u + i] = static_cast<std::uint8_t>((i / 32u) * 37u + (i & 7u) * 29u);
    for (const bool fast : {false, true}) {
        surface[0].SetFastPathEnabled(fast);
        quad(0.0f, 0.0f, 640.0f, 480.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f);
        for (std::uint32_t y = 1u; y < 480u; ++y)
            for (std::uint32_t x = 0u; x < 640u * 4u; ++x)
                if (color[0][y * 2560u + x] != color[0][x]) ++seams;
    }
    Check(seams == 0u, "a scaled quad has no seam along its diagonal");
}

int main()
{
    CompareFastPath();
    CompareHalfDisplay();
    using namespace double_rock::gx;
    std::array<std::uint8_t, 32u * 32u * 4u> color{};
    std::array<float, 32u * 32u> depth{};
    GxEfbSurface surface;

    Check(!surface.Initialize(color.data(), color.size() - 1u,
                              depth.data(), depth.size(), 32u, 32u),
          "rejects undersized EFB color storage");
    Check(surface.Initialize(color.data(), color.size(),
                             depth.data(), depth.size(), 32u, 32u),
          "initializes caller-owned color and depth buffers");
    Check(surface.frame_view().width == 32u &&
          surface.frame_view().height == 32u &&
          surface.frame_view().stride_bytes == 128u,
          "exposes a row-major RGBA frame view");

    surface.Clear(0u, 0u, 0u, 255u, 1.0f);
    surface.SubmitTriangle(MakeTriangle(0.5f, true));
    Check(surface.stats().triangles_submitted == 1u &&
          surface.stats().triangles_rasterized == 1u,
          "submits and rasterizes a transformed triangle");
    Check(surface.stats().shaded_pixels != 0u,
          "writes covered pixels to the EFB");
    Check(color[(8u * 32u + 8u) * 4u] == 255u,
          "preserves interpolated vertex color in RGBA output");

    surface.Clear(0u, 0u, 0u, 255u, 0.25f);
    surface.SubmitTriangle(MakeTriangle(0.5f, true));
    Check(surface.stats().depth_rejected != 0u,
          "applies the configured depth test");

    surface.Clear();
    surface.SubmitTriangle(MakeTriangle(0.5f, false));
    Check(surface.stats().triangles_without_viewport == 1u &&
          surface.stats().triangles_rasterized == 0u,
          "skips triangles before a valid XF viewport transform");

    std::array<std::uint32_t, GxBpState::kRegisterCount> bp_registers{};
    bp_registers[0x40u] = 1u | (4u << 1u) | (1u << 4u); // Z enabled, GREATER, update.
    bp_registers[0x41u] = (1u << 3u) | (1u << 4u); // RGB and alpha update.
    GxBpState bp_state;
    bp_state.Decode(bp_registers);
    surface.SetFragmentState(&bp_state, nullptr, nullptr);
    surface.Clear(0u, 0u, 0u, 255u, 0.25f);
    surface.SubmitTriangle(MakeTriangle(0.5f, true));
    Check(surface.stats().shaded_pixels != 0u && depth[8u * 32u + 8u] == 0.5f,
          "EFB applies live BP Z compare and update state at draw submission");

    // A valid TEV stage that selects the raster color as D exposes the
    // difference between fragment shading and PE color-channel updates.
    bp_registers.fill(0u);
    bp_registers[0xC0u] = 0x0Au;       // TEV color D = raster color (selector 10)
    bp_registers[0xC1u] = 5u << 4u;   // TEV alpha D = raster alpha (selector 5)
    bp_state.Decode(bp_registers);
    surface.SetFragmentState(&bp_state, nullptr, nullptr);
    surface.Clear(0u, 0u, 0u, 255u, 1.0f);
    surface.SubmitTriangle(MakeTriangle(0.5f, true));
    Check(surface.stats().shaded_pixels != 0u &&
          surface.stats().color_write_suppressed_pixels == surface.stats().shaded_pixels &&
          surface.stats().color_pixels_changed == 0u &&
          color[(8u * 32u + 8u) * 4u] == 0u,
          "diagnoses shaded fragments whose PE color-update bit suppresses RGB writes");

    bp_registers[0x41u] = (1u << 3u) | (1u << 4u);
    bp_state.Decode(bp_registers);
    surface.Clear(0u, 0u, 0u, 255u, 1.0f);
    surface.SubmitTriangle(MakeTriangle(0.5f, true));
    Check(surface.stats().color_pixels_changed != 0u &&
          surface.stats().pixels_changed != 0u &&
          color[(8u * 32u + 8u) * 4u] == 255u,
          "writes the TEV raster result when PE color-update is enabled");

    // Scissor and viewport registers share a biased space: BP 0x59 stores the
    // offset halved, 0x20/0x21 the inclusive rectangle. Values follow the
    // 342-pixel bias that titles use.
    bp_registers[0x59u] = (171u << 10u) | 171u;
    bp_registers[0x20u] = ((342u + 6u) << 12u) | (342u + 8u);
    bp_registers[0x21u] = ((342u + 20u) << 12u) | (342u + 22u);
    bp_state.Decode(bp_registers);
    surface.Clear();
    GxTriangle biased = MakeTriangle(0.5f, true);
    for (GxVertex& vertex : biased.vertices) {
        vertex.screen_position[0] += 342.0f;
        vertex.screen_position[1] += 342.0f;
    }
    surface.SubmitTriangle(biased);
    const auto red = [&](std::uint32_t x, std::uint32_t y) {
        return color[(y * 32u + x) * 4u];
    };
    Check(red(8u, 8u) == 255u && surface.stats().shaded_pixels != 0u,
          "subtracts the GX scissor offset from viewport output");
    Check(red(6u, 8u) == 255u && red(5u, 8u) == 0u && red(8u, 7u) == 0u &&
          red(20u, 8u) == 255u && red(21u, 8u) == 0u,
          "clips to the inclusive scissor rectangle");

    // EFB copies: 8x4 region from (6,8), RGB565, 1024-byte stride, then clear.
    struct Memory {
        std::array<std::uint8_t, 4096> bytes{};
        std::uint32_t base = 0x1000u;
        static bool Write(void* self, std::uint32_t address,
                          const std::uint8_t* source, std::size_t length) noexcept {
            auto& memory = *static_cast<Memory*>(self);
            if (address < memory.base ||
                address - memory.base + length > memory.bytes.size()) return false;
            for (std::size_t i = 0u; i < length; ++i)
                memory.bytes[address - memory.base + i] = source[i];
            return true;
        }
    };
    static Memory memory;
    surface.SetCopyWriter(&memory, &Memory::Write);
    const auto bp = [&](std::uint8_t reg, std::uint32_t value) {
        GxEvent event{};
        event.type = GxEventType::BpRegister;
        event.register_index = reg;
        event.value = value;
        GxEfbSurface::EventCallbackThunk(&surface, event);
    };
    bp(0x40u, 0x1Fu);
    bp(0x41u, 0x18u);
    bp(0x49u, (8u << 10u) | 6u);
    bp(0x4Au, (7u << 10u) | 7u);
    bp(0x4Bu, memory.base >> 5u);
    bp(0x4Du, 1024u >> 5u);
    bp(0x4Fu, 0x8011u);
    bp(0x50u, 0x2233u);
    bp(0x51u, 0x123456u);
    bp(0x52u, 0x010843u);
    // The title changes PE state before the deferred clear is applied.
    bp(0x40u, 0u);
    bp(0x41u, 0u);
    Check(surface.stats().texture_copies == 1u &&
          memory.bytes[0] == 0xF8u && memory.bytes[1] == 0x00u &&
          memory.bytes[32] == 0xF8u && memory.bytes[1024] == 0xF8u &&
          memory.bytes[64] == 0u,
          "copies the EFB to a tiled RGB565 texture with the programmed stride");
    Check(red(6u, 8u) == 255u && surface.stats().copy_clears == 0u,
          "keeps the copied image until the next EFB use");
    bp(0x49u, 0u);
    bp(0x4Au, (15u << 10u) | 31u);
    bp(0x52u, 0x004803u);
    Check(red(6u, 8u) == 0x11u && color[(8u * 32u + 6u) * 4u + 2u] == 0x33u &&
          color[(8u * 32u + 6u) * 4u + 3u] == 0x80u && red(14u, 8u) == 255u &&
          depth[8u * 32u + 6u] == static_cast<float>(0x123456u),
          "applies the copy clear with the state latched at the copy");
    Check(surface.stats().display_copies == 1u &&
          surface.display_view().width == 32u &&
          surface.display_view().height == 16u &&
          surface.display_view().pixels == color.data(),
          "exposes the region copied to the display");
    Check(surface.display_ready(), "a display copy makes a picture ready to present");
    surface.SubmitTriangle(biased);
    Check(!surface.display_ready(), "drawing again withdraws the finished picture");
    bp(0x52u, 0x000003u);
    Check(surface.stats().unsupported_copies == 1u,
          "counts texture copy formats it does not implement");

    // DR-144: GX lines, one pixel wide (six sixths), back faces culled.
    {
        std::array<std::uint32_t, GxBpState::kRegisterCount> r{};
        r[0x00u] = 1u << 14u;
        r[0x22u] = 6u;
        r[0x41u] = 0x18u;
        r[0xC0u] = 0x08FFFAu; // output the vertex colour
        r[0xC1u] = 0x08FFD0u;
        GxBpState state;
        state.Decode(r);
        surface.SetFragmentState(&state, nullptr, nullptr);
        const auto lit = [&](std::uint32_t x0, std::uint32_t y0, std::uint32_t x1, std::uint32_t y1) {
            for (std::uint32_t y = 0u; y < 32u; ++y)
                for (std::uint32_t x = 0u; x < 32u; ++x)
                    if ((color[(y * 32u + x) * 4u] == 255u) !=
                        (x >= x0 && x < x1 && y >= y0 && y < y1)) return false;
            return true;
        };
        const auto line = [&](float x0, float y0, float x1, float y1) {
            GxTriangle t = MakeTriangle(0.5f, true);
            t.source_primitive = 0xA8u;
            t.vertices[0].screen_position = {x0, y0, 0.5f};
            t.vertices[1].screen_position = {x1, y1, 0.5f};
            t.vertices[2] = t.vertices[1];
            surface.Clear(0u, 0u, 0u, 255u, 1.0f);
            surface.SubmitTriangle(t);
        };
        line(4.0f, 9.0f, 20.0f, 9.0f);
        const bool rightward = lit(4u, 8u, 20u, 9u);
        line(20.0f, 9.0f, 4.0f, 9.0f);
        Check(rightward && lit(4u, 8u, 20u, 9u),
              "a one-pixel line at y = 9 fills exactly row 8 in both directions");
        line(9.0f, 4.0f, 9.0f, 20.0f);
        Check(lit(8u, 4u, 9u, 20u), "a vertical line widens along x");
        r[0x22u] = 18u;
        state.Decode(r);
        line(4.0f, 9.5f, 20.0f, 9.5f);
        Check(lit(4u, 8u, 20u, 11u), "line width follows BP register 0x22");
    }

    surface.Reset();
    Check(!surface.initialized() && surface.frame_view().pixels == nullptr,
          "reset detaches caller-owned EFB storage");

    std::printf("%u failure(s)\n", failures);
    return failures == 0u ? 0 : 1;
}
