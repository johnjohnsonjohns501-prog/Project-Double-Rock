#pragma once

#include "double_rock/gx_pipeline.hpp"
#include "double_rock/gx_fifo.hpp"
#include "double_rock/gx_texture.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace double_rock::gx {

// Decoded view of the GameCube/Wii GX BP register bank. The FIFO remains the
// source of truth; this class snapshots its already-masked 24-bit registers at
// draw boundaries so later rendering code can consume typed state without
// re-decoding register bitfields in the hot vertex path.
struct GxScissor {
    std::int32_t offset_x{};
    std::int32_t offset_y{};
    // Inclusive EFB rectangle, valid only when enabled.
    bool enabled{};
    std::int32_t left{};
    std::int32_t top{};
    std::int32_t right{};
    std::int32_t bottom{};
};

class GxBpState {
public:
    static constexpr std::size_t kRegisterCount = 256u;
    static constexpr std::size_t kTextureUnitCount = 8u;
    static constexpr std::size_t kTevStageCount = 16u;
    static constexpr std::size_t kTevRegisterCount = 8u;

    struct TextureUnit {
        std::uint32_t mode0_raw{};
        std::uint32_t mode1_raw{};
        std::uint32_t image0_raw{};
        std::uint32_t image1_raw{};
        std::uint32_t image2_raw{};
        std::uint32_t image3_raw{};
        std::uint32_t tlut_raw{};

        std::uint16_t width{};
        std::uint16_t height{};
        std::uint8_t format_raw{};
        GxTextureFormat format{GxTextureFormat::I4};
        bool format_supported{};
        std::uint32_t image_address{};

        std::uint8_t wrap_s_raw{};
        std::uint8_t wrap_t_raw{};
        GxWrapMode wrap_s{GxWrapMode::Clamp};
        GxWrapMode wrap_t{GxWrapMode::Clamp};
        GxFilterMode mag_filter{GxFilterMode::Nearest};
        GxFilterMode min_filter{GxFilterMode::Nearest};
        std::uint8_t min_filter_raw{};
        std::uint8_t mipmap_filter{}; // 0 none, 1 nearest, 2 linear
        bool sampler_filter_supported{};
        bool diagonal_lod{};
        std::int16_t lod_bias_raw{};
        std::uint8_t max_anisotropy{};
        bool lod_bias_clamp{};
        std::uint8_t min_lod_raw{};
        std::uint8_t max_lod_raw{};

        std::uint16_t even_tmem_line{};
        std::uint16_t odd_tmem_line{};
        std::uint8_t even_cache_width{};
        std::uint8_t even_cache_height{};
        std::uint8_t odd_cache_width{};
        std::uint8_t odd_cache_height{};
        bool cache_manually_managed{};

        std::uint16_t tlut_tmem_offset{};
        std::uint8_t tlut_format_raw{};
        GxPaletteFormat tlut_format{GxPaletteFormat::IA8};
        bool tlut_format_supported{};
    };

    struct TevStage {
        std::uint32_t order_raw{};
        std::uint32_t color_environment_raw{};
        std::uint32_t alpha_environment_raw{};
        std::uint32_t konst_select_raw{};

        std::array<std::uint8_t, 4> color_inputs{}; // A, B, C, D selector IDs
        std::array<std::uint8_t, 4> alpha_inputs{}; // A, B, C, D selector IDs
        std::uint8_t texture_map{};
        std::uint8_t texture_coordinate{};
        bool texture_enabled{};
        std::uint8_t raster_channel{};
        std::uint8_t raster_swap_table{};
        std::uint8_t texture_swap_table{};
        std::uint8_t konst_color_selector{};
        std::uint8_t konst_alpha_selector{};

        std::uint8_t color_bias_raw{};
        std::uint8_t alpha_bias_raw{};
        bool color_subtract{};
        bool alpha_subtract{};
        bool color_clamp{};
        bool alpha_clamp{};
        std::uint8_t color_scale_raw{};
        std::uint8_t alpha_scale_raw{};
        std::uint8_t color_destination{};
        std::uint8_t alpha_destination{};
        bool color_compare_mode{};
        bool alpha_compare_mode{};
        std::uint8_t color_compare_format{};
        std::uint8_t alpha_compare_format{};
    };

    struct Stats {
        std::uint64_t snapshots{};
        std::uint32_t described_texture_units{};
        std::uint32_t active_texture_stages{};
        std::uint32_t compare_mode_stages{};
    };

    void Reset() noexcept;
    void Decode(const std::array<std::uint32_t, kRegisterCount>& registers,
                const GxTlutLoad* tlut_loads = nullptr,
                std::size_t tlut_load_count = 0u,
                const GxFifo::BpSet* changes = nullptr) noexcept;
    bool FindTlutLoad(std::uint16_t tmem_offset, GxTlutLoad& output) const noexcept;

    bool initialized() const noexcept { return initialized_; }
    std::uint8_t generator_count() const noexcept { return generator_count_; }
    std::uint8_t color_channel_count() const noexcept { return color_channel_count_; }
    std::uint8_t tev_stage_count() const noexcept { return tev_stage_count_; }
    std::uint8_t indirect_stage_count() const noexcept { return indirect_stage_count_; }
    std::uint8_t cull_mode() const noexcept { return cull_mode_; }
    std::uint32_t gen_mode_raw() const noexcept { return gen_mode_raw_; }
    GxRasterState raster_state() const noexcept;
    // BP 0x20/0x21 scissor rectangle and BP 0x59 scissor offset. XF viewport
    // output and the scissor registers share a biased coordinate space; the
    // offset (stored halved) converts it to EFB pixels.
    GxScissor scissor() const noexcept;

    const TextureUnit& texture_unit(std::size_t index) const noexcept;
    const TevStage& tev_stage(std::size_t index) const noexcept;
    const std::array<std::uint32_t, kRegisterCount>& registers() const noexcept {
        return registers_;
    }
    const std::array<std::uint32_t, kTevRegisterCount>& tev_register_words() const noexcept {
        return tev_register_words_;
    }
    const std::array<std::uint32_t, kTevRegisterCount>& konst_select_words() const noexcept {
        return konst_select_words_;
    }
    const Stats& stats() const noexcept { return stats_; }

    static constexpr std::uint8_t TextureMode0Register(std::size_t unit) noexcept {
        return static_cast<std::uint8_t>((unit < 4u ? 0x80u : 0xA0u) + (unit & 3u));
    }
    static constexpr std::uint8_t TextureMode1Register(std::size_t unit) noexcept {
        return static_cast<std::uint8_t>(TextureMode0Register(unit) + 4u);
    }
    static constexpr std::uint8_t TextureImage0Register(std::size_t unit) noexcept {
        return static_cast<std::uint8_t>(TextureMode0Register(unit) + 8u);
    }
    static constexpr std::uint8_t TextureImage1Register(std::size_t unit) noexcept {
        return static_cast<std::uint8_t>(TextureMode0Register(unit) + 12u);
    }
    static constexpr std::uint8_t TextureImage2Register(std::size_t unit) noexcept {
        return static_cast<std::uint8_t>(TextureMode0Register(unit) + 16u);
    }
    static constexpr std::uint8_t TextureImage3Register(std::size_t unit) noexcept {
        return static_cast<std::uint8_t>(TextureMode0Register(unit) + 20u);
    }
    static constexpr std::uint8_t TextureTlutRegister(std::size_t unit) noexcept {
        return static_cast<std::uint8_t>(TextureMode0Register(unit) + 24u);
    }

private:
    static bool IsSupportedTextureFormat(std::uint8_t format) noexcept;
    static GxWrapMode DecodeWrap(std::uint8_t value) noexcept;

    std::array<std::uint32_t, kRegisterCount> registers_{};
    std::array<TextureUnit, kTextureUnitCount> texture_units_{};
    std::array<TevStage, kTevStageCount> tev_stages_{};
    std::array<std::uint32_t, kTevRegisterCount> tev_register_words_{};
    std::array<std::uint32_t, kTevRegisterCount> konst_select_words_{};
    std::array<GxTlutLoad, GxFifo::kTextureUnitCount> tlut_loads_{};
    std::size_t tlut_load_count_{};
    Stats stats_{};
    std::uint32_t gen_mode_raw_{};
    std::uint8_t generator_count_{};
    std::uint8_t color_channel_count_{};
    std::uint8_t tev_stage_count_{};
    std::uint8_t indirect_stage_count_{};
    std::uint8_t cull_mode_{};
    bool initialized_{};
};

} // namespace double_rock::gx
