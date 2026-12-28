#pragma once

#include "double_rock/gx_pass.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

// Draws passes pixel by pixel the way the graphics chip is documented to, so a
// recorded pass can be compared with the software renderer. For tests only.
class ReferenceBackend final : public double_rock::gx::GxPassBackend {
public:
    using Pass = double_rock::gx::GxPass;
    std::vector<std::uint32_t> atlas = std::vector<std::uint32_t>(kAtlasWidth * kAtlasHeight);
    struct Image { std::uint32_t width{}, height{}; bool target{}; std::vector<std::uint32_t> texels; };
    std::array<Image, kTextures> images{};
    std::vector<std::uint32_t> screen = std::vector<std::uint32_t>(320u * 240u); // R lowest
    unsigned finishes{};

    std::uint32_t* AtlasTile(std::uint32_t tile) noexcept override { return atlas.data() + tile * 64u; }
    void AtlasChanged(std::uint32_t) noexcept override {}
    std::uint32_t* CreateImage(std::uint8_t id, std::uint32_t w, std::uint32_t h) noexcept override {
        if (w != 0u) images[id] = {w, h, false, std::vector<std::uint32_t>(w * h)};
        return images[id].texels.data();
    }
    void ImageChanged(std::uint8_t) noexcept override {}
    bool CreateTarget(std::uint8_t id, std::uint32_t w, std::uint32_t h) noexcept override {
        images[id] = {w, h, true, std::vector<std::uint32_t>(w * h)};
        return true;
    }
    void Drop(std::uint8_t id) noexcept override { images[id] = {}; }
    void Finish() noexcept override { ++finishes; }
    bool ReadTargetRow(std::uint8_t id, std::uint32_t row, std::uint32_t width,
                       std::uint8_t* out) noexcept override {
        const Image& image = images[id];
        for (std::uint32_t x = 0u; x < width; ++x) {
            const std::uint32_t c = image.texels[row * image.width + x];
            for (unsigned i = 0u; i < 4u; ++i) out[x * 4u + i] = static_cast<std::uint8_t>(c >> (i * 8u));
        }
        return true;
    }

    bool Draw(const Pass& pass) noexcept override {
        const bool display = pass.to_display;
        std::uint32_t width = pass.width, height = pass.height;
        if (display) width = 320u, height = 240u;
        std::uint32_t* out = display ? screen.data() : images[pass.target].texels.data();
        const std::uint32_t stride = display ? 320u : images[pass.target].width;
        const std::uint32_t clear = pass.clear[0] | pass.clear[1] << 8u | pass.clear[2] << 16u |
                                    static_cast<std::uint32_t>(pass.clear[3]) << 24u;
        for (std::uint32_t y = 0u; y < height; ++y) std::fill_n(out + y * stride, width, clear);
        std::vector<float> depth(pass.needs_depth ? width * height : 0u, 16777215.0f);
        for (std::size_t b = 0u; b < pass.batch_count; ++b) {
            const auto& batch = pass.batches[b];
            for (std::uint32_t i = 0u; i < batch.count; ++i) {
                const auto& q = pass.quads[batch.first + i];
                for (std::uint32_t y = 0u; y < height; ++y) {
                    const std::int32_t ey = static_cast<std::int32_t>(y * pass.height / height);
                    if (ey < q.y0 || ey >= q.y1) continue;
                    for (std::uint32_t x = 0u; x < width; ++x) {
                        const std::int32_t ex = static_cast<std::int32_t>(x * pass.width / width);
                        if (ex < q.x0 || ex >= q.x1) continue;
                        if (pass.needs_depth) {
                            if (q.z > depth[y * width + x]) continue;
                            depth[y * width + x] = q.z;
                        }
                        const float fx = (static_cast<float>(ex - q.x0) + 0.5f) / static_cast<float>(q.x1 - q.x0);
                        const float fy = (static_cast<float>(ey - q.y0) + 0.5f) / static_cast<float>(q.y1 - q.y0);
                        std::uint32_t c = q.color;
                        if (batch.shade != double_rock::gx::GxPassShade::Flat) {
                            const unsigned slot = q.second ? 1u : 0u;
                            std::uint32_t t = Sample(batch.texture[slot], batch.sampler[slot],
                                                     q.u0 + (q.u1 - q.u0) * fx, q.v0 + (q.v1 - q.v0) * fy);
                            if (batch.opaque) t |= 0xFF000000u;
                            c = batch.shade == double_rock::gx::GxPassShade::Plain ? t : Times(t, c);
                        }
                        std::uint32_t& to = out[y * stride + x];
                        to = batch.blend ? Mix(c, to) : c;
                    }
                }
            }
        }
        return true;
    }

private:
    static std::uint32_t Times(std::uint32_t a, std::uint32_t b) {
        std::uint32_t r = 0u;
        for (unsigned i = 0u; i < 32u; i += 8u) r |= ((a >> i & 255u) * (b >> i & 255u) + 127u) / 255u << i;
        return r;
    }
    static std::uint32_t Mix(std::uint32_t s, std::uint32_t d) {
        const std::uint32_t a = s >> 24u;
        std::uint32_t r = 0u;
        for (unsigned i = 0u; i < 32u; i += 8u)
            r |= ((s >> i & 255u) * a + (d >> i & 255u) * (255u - a) + 127u) / 255u << i;
        return r;
    }
    static std::int32_t Wrap(std::int32_t t, std::int32_t size, unsigned mode) {
        if (mode == 0u) return std::min(std::max(t, std::int32_t{0}), size - 1);
        const std::int32_t period = mode == 2u ? size * 2 : size;
        t = (t % period + period) % period;
        return t < size ? t : period - 1 - t;
    }
    std::uint32_t Sample(std::uint8_t id, std::uint8_t sampler, float u, float v) const {
        const bool tiles = id == 0u;
        const auto w = static_cast<std::int32_t>(tiles ? kAtlasWidth : images[id].width);
        const auto h = static_cast<std::int32_t>(tiles ? kAtlasHeight : images[id].height);
        // Nearest only: the games' linear pictures are shown texel for texel.
        const std::int32_t x = Wrap(static_cast<std::int32_t>(std::floor(u * static_cast<float>(w))), w, sampler & 3u);
        const std::int32_t y = Wrap(static_cast<std::int32_t>(std::floor((1.0f - v) * static_cast<float>(h))), h, sampler >> 2u & 3u);
        if (!tiles && images[id].target) return images[id].texels[static_cast<std::size_t>(y * w + x)];
        const auto curve = [](std::int32_t a, std::int32_t b) {
            return (a & 1) | (b & 1) << 1 | (a & 2) << 1 | (b & 2) << 2 | (a & 4) << 2 | (b & 4) << 3;
        };
        const std::uint32_t c = (tiles ? atlas : images[id].texels)[static_cast<std::size_t>(
            (y / 8 * (w / 8) + x / 8) * 64 + curve(x & 7, y & 7))];
        return c >> 24u | (c >> 16u & 255u) << 8u | (c >> 8u & 255u) << 16u | (c & 255u) << 24u;
    }
};
