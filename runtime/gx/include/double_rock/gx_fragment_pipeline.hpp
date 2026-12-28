#pragma once

#include "double_rock/gx_bp_state.hpp"
#include "double_rock/gx_pipeline.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace double_rock::gx {

// DR-151: nearest sampling looks this many texels past the exact position, so
// a pixel centre on a texel boundary always resolves the same way.
constexpr float kNearestBias = 1.0f / 64.0f;

using GxShadeTable = std::array<std::array<std::uint8_t, 256>, 4>;

// Guest-memory-backed base-level texture sampling and BP-driven TEV fragment
// evaluation. The implementation is deliberately bounded: each of eight
// texture units retains one decoded GX tile, so no per-fragment heap allocation
// is required on the New 3DS.
class GxFragmentPipeline {
public:
    using GuestMemoryRead = bool (*)(void* context, std::uint32_t address,
                                     void* destination, std::size_t length);

    struct Stats {
        std::uint64_t fragments_shaded{};
        std::uint64_t texture_samples{};
        std::uint64_t tile_cache_misses{};
        std::uint64_t base_level_mipmap_fallbacks{};
        std::uint64_t ignored_lod_controls{};
        std::uint64_t guest_read_failures{};
        std::uint64_t unsupported_textures{};
        std::uint64_t unsupported_tev_states{};
        std::uint64_t invalid_fragments{};
    };

    void Reset() noexcept;
    void Configure(const GxBpState* state, void* memory_context,
                   GuestMemoryRead memory_reader) noexcept;
    bool Shade(const GxFragment& fragment, GxColor& output) noexcept;

    // DR-144 support for GxEfbSurface's 2D fast path.
    // Tabulates the active single TEV stage per 8-bit texel channel for
    // constant raster colours. Fails when a channel would need more than its
    // own texel channel, or when Shade() would reject the state: then null.
    // The table stays valid until the next call.
    const GxShadeTable* BuildSingleStageTable(const GxColor& color,
                                              const GxColor& color1) noexcept;
    // True if that table gives back every texel unchanged.
    bool shade_table_identity() const noexcept { return table_identity_; }
    bool ReadGuest(std::uint32_t address, void* destination, std::size_t length) noexcept {
        if (memory_reader_ != nullptr &&
            memory_reader_(memory_context_, address, destination, length))
            return true;
        ++stats_.guest_read_failures;
        return false;
    }
    void CountSamples(std::uint64_t count) noexcept {
        stats_.texture_samples += count;
        stats_.fragments_shaded += count;
    }
    void SetState(const GxBpState* state) noexcept { state_ = state; }
    void InvalidateTextureCache() noexcept {
        for (TileCache& cache : tile_cache_) cache.valid = false;
        palette_cache_.valid = false;
    }
    static std::int64_t WrapIndex(std::int64_t value, std::uint32_t size,
                                  GxWrapMode mode) noexcept;

    const Stats& stats() const noexcept { return stats_; }

private:
    struct PaletteCache {
        bool valid{};
        std::uint32_t source_address{};
        std::uint16_t tmem_offset{};
        std::uint16_t entry_count{};
        GxPaletteFormat format{GxPaletteFormat::IA8};
        std::array<std::uint8_t, 32768u> bytes{};
    };

    struct TileCache {
        bool valid{};
        std::uint32_t base_address{};
        std::uint32_t tile_index{};
        std::uint16_t width{};
        std::uint16_t height{};
        GxTextureFormat format{GxTextureFormat::I4};
        std::uint32_t palette_source_address{};
        std::uint16_t palette_tmem_offset{};
        std::uint16_t palette_entry_count{};
        GxPaletteFormat palette_format{GxPaletteFormat::IA8};
        std::uint8_t encoded_bytes{};
        std::uint8_t tile_width{};
        std::uint8_t tile_height{};
        std::array<std::uint8_t, 64> encoded{};
        std::array<std::uint8_t, 8u * 8u * 4u> decoded{};
    };

    bool SampleUnit(std::size_t unit_index, float s, float t,
                    const std::array<float, 2>& ddx,
                    const std::array<float, 2>& ddy,
                    GxColor& output) noexcept;
    bool ReadTexel(std::size_t unit_index, std::int64_t x, std::int64_t y,
                   GxColor& output) noexcept;
    bool LoadTile(std::size_t unit_index, std::uint32_t tile_x,
                  std::uint32_t tile_y) noexcept;
    bool EvaluateKonst(std::uint8_t selector, bool alpha,
                       const std::array<GxColor, 4>& registers,
                       GxColor& output) const noexcept;
    bool DecodeTevRegister(std::size_t index, GxColor& output) const noexcept;
    bool EvaluateStage(const GxBpState::TevStage& stage, const GxColor& texture,
                       const GxFragment& fragment,
                       std::array<GxColor, 4>& tev_registers,
                       GxColor& previous) noexcept;
    static float Combine(float a, float b, float c, float d,
                         bool subtract, std::uint8_t bias,
                         std::uint8_t scale, bool clamp) noexcept;

    const GxBpState* state_{};
    // Everything BuildSingleStageTable's result depends on. DR-151.
    struct TableKey {
        std::array<std::uint32_t, 13> words{};
        std::array<GxColor, 2> colors{};
    };
    TableKey table_key_{};
    GxShadeTable cached_table_{};
    bool table_identity_{};
    bool table_valid_{};
    void* memory_context_{};
    GuestMemoryRead memory_reader_{};
    std::array<TileCache, GxBpState::kTextureUnitCount> tile_cache_{};
    PaletteCache palette_cache_{};
    Stats stats_{};
};

} // namespace double_rock::gx
