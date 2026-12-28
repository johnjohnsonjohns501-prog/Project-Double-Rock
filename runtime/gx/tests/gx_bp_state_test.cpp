#include "double_rock/gx_bp_state.hpp"

#include <array>
#include <cstdint>
#include <cstdio>

using double_rock::gx::GxBpState;
using double_rock::gx::GxFilterMode;
using double_rock::gx::GxPaletteFormat;
using double_rock::gx::GxRasterState;
using double_rock::gx::GxTextureFormat;
using double_rock::gx::GxWrapMode;

namespace {
unsigned failures = 0u;

void Check(bool condition, const char* label)
{
    std::printf("[%s] %s\n", condition ? "PASS" : "FAIL", label);
    if (!condition)
        ++failures;
}
}

int main()
{
    GxBpState state;
    std::array<std::uint32_t, GxBpState::kRegisterCount> bp{};

    Check(!state.initialized(), "BP state starts uninitialized");
    state.Decode(bp);
    Check(state.initialized() && state.tev_stage_count() == 1u,
          "zeroed BP bank decodes the default one-stage TEV count");

    state.Reset();
    bp.fill(0u);
    bp[0x00u] = 3u | (2u << 4u) | (4u << 10u) | (2u << 14u) | (3u << 16u);
    bp[0x40u] = 1u | (6u << 1u) | (1u << 4u); // Z enable, GEQUAL, update.
    bp[0x41u] = 1u | (1u << 3u) | (1u << 4u) | (4u << 5u) |
                (5u << 8u) | (1u << 11u); // Blend, channel masks, factors, subtract.

    bp[GxBpState::TextureMode0Register(0u)] =
        1u | (2u << 2u) | (1u << 4u) | (6u << 5u) | (1u << 7u) |
        (0xFEu << 9u) | (2u << 19u) | (1u << 21u);
    bp[GxBpState::TextureMode1Register(0u)] = 0x80u | (0x10u << 8u);
    bp[GxBpState::TextureImage0Register(0u)] = 63u | (31u << 10u) |
        (static_cast<std::uint32_t>(GxTextureFormat::RGBA8) << 20u);
    bp[GxBpState::TextureImage1Register(0u)] = 0x1234u | (2u << 15u) |
        (3u << 18u) | (1u << 21u);
    bp[GxBpState::TextureImage2Register(0u)] = 0x2345u | (4u << 15u) | (5u << 18u);
    bp[GxBpState::TextureImage3Register(0u)] = 0x00123456u;
    bp[GxBpState::TextureTlutRegister(0u)] = 0x155u | (2u << 10u);

    // Unit 4 verifies the second BP texture register bank.
    bp[GxBpState::TextureImage0Register(4u)] = 7u | (7u << 10u) |
        (static_cast<std::uint32_t>(GxTextureFormat::CMPR) << 20u);
    bp[GxBpState::TextureImage3Register(4u)] = 0x00001000u;

    // Stage 0 uses the low TEV-order field and stage 1 the high field.
    bp[0x28u] = (2u) | (3u << 3u) | (1u << 6u) | (4u << 7u) |
               (5u << 12u) | (6u << 15u) | (1u << 18u) | (2u << 19u);
    bp[0xC0u] = (0xEu << 12u) | (0x8u << 8u) | (0x9u << 4u) | 0xFu |
               (1u << 16u) | (1u << 19u) | (2u << 20u) | (1u << 22u);
    bp[0xC1u] = (5u << 13u) | (4u << 10u) | (3u << 7u) | (2u << 4u) |
               (2u << 16u) | (1u << 18u) | (1u << 19u) |
               (3u << 20u) | (2u << 22u) | 2u | (1u << 2u);
    bp[0xF6u] = (7u << 4u) | (9u << 9u) | (11u << 14u) | (13u << 19u);
    bp[0xE0u] = 0x00123456u;

    // Stage 1 is deliberately encoded as compare mode; it must be preserved
    // as compare metadata rather than mistaken for an ordinary bias value.
    bp[0xC2u] = (3u << 16u) | (1u << 18u) | (2u << 20u);
    state.Decode(bp);

    const auto& unit0 = state.texture_unit(0u);
    Check(state.generator_count() == 3u && state.color_channel_count() == 2u &&
          state.tev_stage_count() == 5u && state.indirect_stage_count() == 3u &&
          state.cull_mode() == 2u,
          "GENMODE decodes texgens, color channels, TEV and indirect counts");
    const GxRasterState decoded_raster = state.raster_state();
    Check(decoded_raster.depth_test && decoded_raster.depth_write &&
          decoded_raster.depth_compare == double_rock::gx::GxDepthCompare::GreaterEqual,
          "PE_ZMODE decodes Z enable, GEQUAL compare and Z update");
    Check(decoded_raster.alpha_blend && decoded_raster.blend_subtract &&
          decoded_raster.blend_source == double_rock::gx::GxBlendFactor::InverseSourceAlpha &&
          decoded_raster.blend_destination == double_rock::gx::GxBlendFactor::SourceAlpha &&
          decoded_raster.color_update && decoded_raster.alpha_update,
          "PE_CMODE0 decodes blend factors, subtract and color/alpha update masks");
    Check(decoded_raster.cull_front_faces && !decoded_raster.cull_back_faces &&
          !decoded_raster.cull_all_faces,
          "GENMODE cull field 2 culls front faces");
    Check(unit0.width == 64u && unit0.height == 32u &&
          unit0.format == GxTextureFormat::RGBA8 && unit0.format_supported,
          "texture image descriptor decodes dimensions and RGBA8 format");
    Check(unit0.image_address == (0x00123456u << 5u),
          "texture image base is converted from 32-byte units");
    Check(unit0.wrap_s == GxWrapMode::Repeat && unit0.wrap_t == GxWrapMode::Mirror &&
          unit0.mag_filter == GxFilterMode::Bilinear &&
          unit0.min_filter == GxFilterMode::Bilinear &&
          unit0.min_filter_raw == 6u && unit0.sampler_filter_supported &&
          unit0.mipmap_filter == 2u,
          "texture sampler descriptor decodes wrap and filter modes");
    Check(unit0.lod_bias_raw == -2 && unit0.max_anisotropy == 2u &&
          unit0.lod_bias_clamp && unit0.min_lod_raw == 0x80u &&
          unit0.max_lod_raw == 0x10u,
          "texture sampler descriptor decodes signed LOD bias and LOD limits");
    Check(unit0.even_tmem_line == 0x1234u && unit0.odd_tmem_line == 0x2345u &&
          unit0.cache_manually_managed && unit0.tlut_tmem_offset == 0x155u &&
          unit0.tlut_format == GxPaletteFormat::RGB5A3 && unit0.tlut_format_supported,
          "texture memory and palette descriptors are retained");
    Check(state.texture_unit(4u).format == GxTextureFormat::CMPR &&
          state.texture_unit(4u).width == 8u,
          "texture units four through seven use the second BP register bank");
    Check(state.texture_unit(8u).width == 0u,
          "out-of-range texture lookup returns an empty descriptor");

    const auto& stage0 = state.tev_stage(0u);
    const auto& stage1 = state.tev_stage(1u);
    Check(stage0.texture_map == 2u && stage0.texture_coordinate == 3u &&
          stage0.texture_enabled && stage0.raster_channel == 4u,
          "even TEV order field decodes texture and raster routing");
    Check(stage1.texture_map == 5u && stage1.texture_coordinate == 6u &&
          stage1.texture_enabled && stage1.raster_channel == 2u,
          "odd TEV order field decodes texture and raster routing");
    Check(stage0.color_inputs[0] == 0xEu && stage0.color_inputs[1] == 0x8u &&
          stage0.color_inputs[2] == 0x9u && stage0.color_inputs[3] == 0xFu,
          "TEV color input selectors are decoded in A-B-C-D order");
    Check(stage0.alpha_inputs[0] == 5u && stage0.alpha_inputs[1] == 4u &&
          stage0.alpha_inputs[2] == 3u && stage0.alpha_inputs[3] == 2u,
          "TEV alpha input selectors are decoded in A-B-C-D order");
    Check(stage0.color_bias_raw == 1u && stage0.color_clamp &&
          stage0.color_scale_raw == 2u && stage0.color_destination == 1u &&
          !stage0.color_compare_mode,
          "TEV color bias, clamp, scale and destination are decoded");
    Check(stage0.alpha_bias_raw == 2u && stage0.alpha_subtract &&
          stage0.alpha_clamp && stage0.alpha_scale_raw == 3u &&
          stage0.alpha_destination == 2u && stage0.raster_swap_table == 2u &&
          stage0.texture_swap_table == 1u,
          "TEV alpha operation, output and swap tables are decoded");
    Check(stage0.konst_color_selector == 7u && stage0.konst_alpha_selector == 9u &&
          stage1.konst_color_selector == 11u && stage1.konst_alpha_selector == 13u,
          "even and odd TEV stages decode their separate KSEL fields");
    Check(stage1.color_compare_mode && stage1.color_subtract &&
          stage1.color_compare_format == 2u,
          "TEV compare-mode configuration is preserved explicitly");
    Check(state.tev_register_words()[0] == 0x00123456u &&
          state.konst_select_words()[0] == bp[0xF6u],
          "raw TEV register and KSEL banks remain available to later stages");
    Check(state.stats().snapshots == 1u && state.stats().described_texture_units == 2u &&
          state.stats().active_texture_stages == 2u &&
          state.stats().compare_mode_stages == 1u,
          "BP snapshot statistics count described textures and active stages");

    state.Reset();
    Check(!state.initialized() && state.stats().snapshots == 0u &&
          state.tev_stage_count() == 0u,
          "Reset clears decoded BP state and statistics");

    bp.fill(0u);
    bp[0x00u] = 3u << 14u;
    bp[0x41u] = (1u << 1u) | (1u << 3u) | (1u << 4u) | (6u << 12u);
    state.Decode(bp);
    const GxRasterState logic_raster = state.raster_state();
    Check(logic_raster.logic_op_enabled && !logic_raster.alpha_blend &&
          logic_raster.logic_op == double_rock::gx::GxLogicOp::Xor &&
          logic_raster.cull_all_faces,
          "PE_CMODE0 logic operation overrides blending and GENMODE all-cull is preserved");

    const double_rock::gx::GxTlutLoad tlut_load{0x2000u, 0x155u, 256u};
    state.Decode(bp, &tlut_load, 1u);
    double_rock::gx::GxTlutLoad found_tlut{};
    Check(state.FindTlutLoad(0x155u, found_tlut) &&
          found_tlut.source_address == 0x2000u &&
          found_tlut.entry_count == 256u &&
          !state.FindTlutLoad(0x156u, found_tlut),
          "BP snapshots preserve indexed-texture TLUT upload history by TMEM offset");

    if (failures != 0u) {
        std::printf("%u failure(s)\n", failures);
        return 1;
    }
    std::puts("GX BP state tests passed");
    return 0;
}
