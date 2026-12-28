#include "double_rock/gx_bp_state.hpp"

#include <algorithm>

namespace double_rock::gx {
namespace {
constexpr std::uint32_t kBpGenMode = 0x00u;
constexpr std::uint32_t kBpTevOrderBase = 0x28u;
constexpr std::uint32_t kBpTevColorEnvBase = 0xC0u;
constexpr std::uint32_t kBpTevAlphaEnvBase = 0xC1u;
constexpr std::uint32_t kBpTevRegisterBase = 0xE0u;
constexpr std::uint32_t kBpKonstSelectBase = 0xF6u;

std::int16_t SignExtend8(std::uint32_t value) noexcept
{
    const std::uint8_t byte = static_cast<std::uint8_t>(value & 0xFFu);
    return byte < 0x80u
        ? static_cast<std::int16_t>(byte)
        : static_cast<std::int16_t>(static_cast<std::int16_t>(byte) - 256);
}
} // namespace

void GxBpState::Reset() noexcept
{
    registers_.fill(0u);
    texture_units_.fill(TextureUnit{});
    tev_stages_.fill(TevStage{});
    tev_register_words_.fill(0u);
    konst_select_words_.fill(0u);
    tlut_loads_.fill(GxTlutLoad{});
    tlut_load_count_ = 0u;
    stats_ = {};
    gen_mode_raw_ = 0u;
    generator_count_ = 0u;
    color_channel_count_ = 0u;
    tev_stage_count_ = 0u;
    indirect_stage_count_ = 0u;
    cull_mode_ = 0u;
    initialized_ = false;
}

bool GxBpState::IsSupportedTextureFormat(std::uint8_t format) noexcept
{
    switch (format) {
    case static_cast<std::uint8_t>(GxTextureFormat::I4):
    case static_cast<std::uint8_t>(GxTextureFormat::I8):
    case static_cast<std::uint8_t>(GxTextureFormat::IA4):
    case static_cast<std::uint8_t>(GxTextureFormat::IA8):
    case static_cast<std::uint8_t>(GxTextureFormat::RGB565):
    case static_cast<std::uint8_t>(GxTextureFormat::RGB5A3):
    case static_cast<std::uint8_t>(GxTextureFormat::RGBA8):
    case static_cast<std::uint8_t>(GxTextureFormat::C4):
    case static_cast<std::uint8_t>(GxTextureFormat::C8):
    case static_cast<std::uint8_t>(GxTextureFormat::C14X2):
    case static_cast<std::uint8_t>(GxTextureFormat::CMPR):
        return true;
    default:
        return false;
    }
}

GxWrapMode GxBpState::DecodeWrap(std::uint8_t value) noexcept
{
    switch (value & 3u) {
    case 1u: return GxWrapMode::Repeat;
    case 2u: return GxWrapMode::Mirror;
    case 0u:
    case 3u: // Reserved encoding behaves as clamp on supported hardware.
    default: return GxWrapMode::Clamp;
    }
}

void GxBpState::Decode(
    const std::array<std::uint32_t, kRegisterCount>& registers,
    const GxTlutLoad* tlut_loads, std::size_t tlut_load_count,
    const GxFifo::BpSet* changes) noexcept
{
    // This runs for every draw, and most draws change neither bank: decode a
    // bank again only when one of the registers it is made from has changed.
    bool textures_changed = false, stages_changed = false;
    std::array<bool, kTextureUnitCount> unit_changed{};
    if (changes != nullptr && initialized_) {
        // The caller knows which registers those are.
        for (std::uint32_t word = 0u; word < changes->size(); ++word)
            for (std::uint32_t bits = (*changes)[word]; bits != 0u; bits &= bits - 1u) {
                const std::uint32_t reg =
                    word * 32u + static_cast<std::uint32_t>(__builtin_ctz(bits));
                registers_[reg] = registers[reg];
                if (reg >= 0x80u && reg < 0xC0u) {
                    textures_changed = true;
                    unit_changed[(reg & 3u) + (reg >= 0xA0u ? 4u : 0u)] = true;
                } else if (reg == 0x00u || (reg >= 0x28u && reg < 0x30u) || reg >= 0xC0u) {
                    stages_changed = true;
                }
            }
    } else {
        const auto changed = [&](std::size_t begin, std::size_t end) {
            return !std::equal(registers.begin() + begin, registers.begin() + end,
                               registers_.begin() + begin);
        };
        textures_changed = !initialized_ || changed(0x80u, 0xC0u);
        stages_changed = !initialized_ || changed(0x00u, 0x01u) || changed(0x28u, 0x30u) ||
                         changed(0xC0u, 0x100u);
        unit_changed.fill(textures_changed);
        registers_ = registers;
    }
    for (std::size_t i = tlut_loads != nullptr ? tlut_load_count : 0u;
         i < tlut_load_count_; ++i)
        tlut_loads_[i] = GxTlutLoad{};
    tlut_load_count_ = 0u;
    if (tlut_loads != nullptr) {
        tlut_load_count_ = std::min(tlut_load_count, tlut_loads_.size());
        for (std::size_t i = 0u; i < tlut_load_count_; ++i)
            tlut_loads_[i] = tlut_loads[i];
    }
    ++stats_.snapshots;

    gen_mode_raw_ = registers_[kBpGenMode] & 0x00FFFFFFu;
    generator_count_ = static_cast<std::uint8_t>(gen_mode_raw_ & 0x0Fu);
    color_channel_count_ = static_cast<std::uint8_t>((gen_mode_raw_ >> 4) & 0x07u);
    tev_stage_count_ = static_cast<std::uint8_t>(((gen_mode_raw_ >> 10) & 0x0Fu) + 1u);
    cull_mode_ = static_cast<std::uint8_t>((gen_mode_raw_ >> 14) & 0x03u);
    indirect_stage_count_ = static_cast<std::uint8_t>((gen_mode_raw_ >> 16) & 0x07u);

    for (std::size_t unit_index = 0; textures_changed && unit_index < kTextureUnitCount;
         ++unit_index) {
        if (!unit_changed[unit_index]) continue;
        TextureUnit& unit = texture_units_[unit_index];
        unit = TextureUnit{};
        unit.mode0_raw = registers_[TextureMode0Register(unit_index)];
        unit.mode1_raw = registers_[TextureMode1Register(unit_index)];
        unit.image0_raw = registers_[TextureImage0Register(unit_index)];
        unit.image1_raw = registers_[TextureImage1Register(unit_index)];
        unit.image2_raw = registers_[TextureImage2Register(unit_index)];
        unit.image3_raw = registers_[TextureImage3Register(unit_index)];
        unit.tlut_raw = registers_[TextureTlutRegister(unit_index)];

        unit.width = static_cast<std::uint16_t>((unit.image0_raw & 0x3FFu) + 1u);
        unit.height = static_cast<std::uint16_t>(((unit.image0_raw >> 10) & 0x3FFu) + 1u);
        unit.format_raw = static_cast<std::uint8_t>((unit.image0_raw >> 20) & 0x0Fu);
        unit.format = static_cast<GxTextureFormat>(unit.format_raw);
        unit.format_supported = IsSupportedTextureFormat(unit.format_raw);
        unit.image_address = (unit.image3_raw & 0x00FFFFFFu) << 5;

        unit.wrap_s_raw = static_cast<std::uint8_t>(unit.mode0_raw & 0x03u);
        unit.wrap_t_raw = static_cast<std::uint8_t>((unit.mode0_raw >> 2) & 0x03u);
        unit.wrap_s = DecodeWrap(unit.wrap_s_raw);
        unit.wrap_t = DecodeWrap(unit.wrap_t_raw);
        unit.mag_filter = ((unit.mode0_raw >> 4) & 1u) != 0u
            ? GxFilterMode::Bilinear : GxFilterMode::Nearest;
        unit.min_filter_raw = static_cast<std::uint8_t>((unit.mode0_raw >> 5) & 0x07u);
        // GX's three-bit BP field uses a hardware encoding distinct from
        // the public GX filter enum: 0/4 are no-mip point/linear,
        // 1/5 are point/linear with nearest mip selection, and 2/6 are
        // point/linear with linear mip selection. Codes 3 and 7 are reserved.
        unit.sampler_filter_supported = unit.min_filter_raw != 3u &&
                                        unit.min_filter_raw != 7u;
        unit.min_filter = (unit.min_filter_raw & 0x04u) != 0u
            ? GxFilterMode::Bilinear : GxFilterMode::Nearest;
        switch (unit.min_filter_raw) {
        case 1u:
        case 5u: unit.mipmap_filter = 1u; break;
        case 2u:
        case 6u: unit.mipmap_filter = 2u; break;
        default: unit.mipmap_filter = 0u; break;
        }
        unit.diagonal_lod = ((unit.mode0_raw >> 8) & 1u) != 0u;
        unit.lod_bias_raw = SignExtend8(unit.mode0_raw >> 9);
        unit.max_anisotropy = static_cast<std::uint8_t>((unit.mode0_raw >> 19) & 0x03u);
        unit.lod_bias_clamp = ((unit.mode0_raw >> 21) & 1u) != 0u;
        unit.min_lod_raw = static_cast<std::uint8_t>(unit.mode1_raw & 0xFFu);
        unit.max_lod_raw = static_cast<std::uint8_t>((unit.mode1_raw >> 8) & 0xFFu);

        unit.even_tmem_line = static_cast<std::uint16_t>(unit.image1_raw & 0x7FFFu);
        unit.even_cache_width = static_cast<std::uint8_t>((unit.image1_raw >> 15) & 0x07u);
        unit.even_cache_height = static_cast<std::uint8_t>((unit.image1_raw >> 18) & 0x07u);
        unit.cache_manually_managed = ((unit.image1_raw >> 21) & 1u) != 0u;
        unit.odd_tmem_line = static_cast<std::uint16_t>(unit.image2_raw & 0x7FFFu);
        unit.odd_cache_width = static_cast<std::uint8_t>((unit.image2_raw >> 15) & 0x07u);
        unit.odd_cache_height = static_cast<std::uint8_t>((unit.image2_raw >> 18) & 0x07u);

        unit.tlut_tmem_offset = static_cast<std::uint16_t>(unit.tlut_raw & 0x03FFu);
        unit.tlut_format_raw = static_cast<std::uint8_t>((unit.tlut_raw >> 10) & 0x03u);
        unit.tlut_format = static_cast<GxPaletteFormat>(unit.tlut_format_raw);
        unit.tlut_format_supported = unit.tlut_format_raw <= 2u;

    }
    if (textures_changed) {
        stats_.described_texture_units = 0u;
        for (const TextureUnit& unit : texture_units_)
            if (unit.format_supported && unit.width != 0u && unit.height != 0u &&
                (unit.image0_raw != 0u || unit.image3_raw != 0u))
                ++stats_.described_texture_units;
    }

    if (stages_changed) stats_.active_texture_stages = stats_.compare_mode_stages = 0u;
    for (std::size_t index = 0; stages_changed && index < kTevRegisterCount; ++index) {
        tev_register_words_[index] = registers_[kBpTevRegisterBase + index];
        konst_select_words_[index] = registers_[kBpKonstSelectBase + index];
    }

    for (std::size_t stage_index = 0; stages_changed && stage_index < kTevStageCount;
         ++stage_index) {
        TevStage& stage = tev_stages_[stage_index];
        stage = TevStage{};
        const std::uint32_t order = registers_[kBpTevOrderBase + (stage_index / 2u)];
        const std::uint32_t order_shift = (stage_index & 1u) != 0u ? 12u : 0u;
        const std::uint32_t order_field = (order >> order_shift) & 0x7FFu;
        stage.order_raw = order;
        stage.texture_map = static_cast<std::uint8_t>(order_field & 0x07u);
        stage.texture_coordinate = static_cast<std::uint8_t>((order_field >> 3) & 0x07u);
        stage.texture_enabled = ((order_field >> 6) & 1u) != 0u;
        stage.raster_channel = static_cast<std::uint8_t>((order_field >> 7) & 0x07u);
        if (stage_index < tev_stage_count_ && stage.texture_enabled)
            ++stats_.active_texture_stages;

        const std::uint32_t color = registers_[kBpTevColorEnvBase + stage_index * 2u];
        const std::uint32_t alpha = registers_[kBpTevAlphaEnvBase + stage_index * 2u];
        const std::uint32_t ksel = registers_[kBpKonstSelectBase + (stage_index / 2u)];
        stage.color_environment_raw = color;
        stage.alpha_environment_raw = alpha;
        stage.konst_select_raw = ksel;
        stage.color_inputs = {
            static_cast<std::uint8_t>((color >> 12) & 0x0Fu),
            static_cast<std::uint8_t>((color >> 8) & 0x0Fu),
            static_cast<std::uint8_t>((color >> 4) & 0x0Fu),
            static_cast<std::uint8_t>(color & 0x0Fu)};
        stage.alpha_inputs = {
            static_cast<std::uint8_t>((alpha >> 13) & 0x07u),
            static_cast<std::uint8_t>((alpha >> 10) & 0x07u),
            static_cast<std::uint8_t>((alpha >> 7) & 0x07u),
            static_cast<std::uint8_t>((alpha >> 4) & 0x07u)};

        stage.color_bias_raw = static_cast<std::uint8_t>((color >> 16) & 0x03u);
        stage.alpha_bias_raw = static_cast<std::uint8_t>((alpha >> 16) & 0x03u);
        stage.color_subtract = ((color >> 18) & 1u) != 0u;
        stage.alpha_subtract = ((alpha >> 18) & 1u) != 0u;
        stage.color_clamp = ((color >> 19) & 1u) != 0u;
        stage.alpha_clamp = ((alpha >> 19) & 1u) != 0u;
        stage.color_scale_raw = static_cast<std::uint8_t>((color >> 20) & 0x03u);
        stage.alpha_scale_raw = static_cast<std::uint8_t>((alpha >> 20) & 0x03u);
        stage.color_destination = static_cast<std::uint8_t>((color >> 22) & 0x03u);
        stage.alpha_destination = static_cast<std::uint8_t>((alpha >> 22) & 0x03u);
        stage.color_compare_mode = stage.color_bias_raw == 3u;
        stage.alpha_compare_mode = stage.alpha_bias_raw == 3u;
        stage.color_compare_format = stage.color_scale_raw;
        stage.alpha_compare_format = stage.alpha_scale_raw;
        stage.raster_swap_table = static_cast<std::uint8_t>(alpha & 0x03u);
        stage.texture_swap_table = static_cast<std::uint8_t>((alpha >> 2) & 0x03u);
        if (stage_index < tev_stage_count_ &&
            (stage.color_compare_mode || stage.alpha_compare_mode))
            ++stats_.compare_mode_stages;

        if ((stage_index & 1u) == 0u) {
            stage.konst_color_selector = static_cast<std::uint8_t>((ksel >> 4) & 0x1Fu);
            stage.konst_alpha_selector = static_cast<std::uint8_t>((ksel >> 9) & 0x1Fu);
        } else {
            stage.konst_color_selector = static_cast<std::uint8_t>((ksel >> 14) & 0x1Fu);
            stage.konst_alpha_selector = static_cast<std::uint8_t>((ksel >> 19) & 0x1Fu);
        }
    }

    initialized_ = true;
}

bool GxBpState::FindTlutLoad(std::uint16_t tmem_offset,
                                GxTlutLoad& output) const noexcept
{
    for (std::size_t i = 0u; i < tlut_load_count_; ++i) {
        if (tlut_loads_[i].tmem_offset == tmem_offset) {
            output = tlut_loads_[i];
            return output.entry_count != 0u;
        }
    }
    return false;
}

GxRasterState GxBpState::raster_state() const noexcept
{
    GxRasterState state{};
    if (!initialized_)
        return state;

    // PE_ZMODE (BP 0x40): Z enable, compare function, and Z update enable.
    const std::uint32_t zmode = registers_[0x40u];
    state.depth_test = (zmode & 0x01u) != 0u;
    state.depth_compare = static_cast<GxDepthCompare>((zmode >> 1u) & 0x07u);
    state.depth_write = (zmode & 0x10u) != 0u;

    // PE_CMODE0 (BP 0x41): logic/blend selection and channel update masks.
    const std::uint32_t cmode0 = registers_[0x41u];
    state.logic_op_enabled = (cmode0 & 0x02u) != 0u;
    state.alpha_blend = (cmode0 & 0x01u) != 0u && !state.logic_op_enabled;
    state.color_update = (cmode0 & 0x08u) != 0u;
    state.alpha_update = (cmode0 & 0x10u) != 0u;
    state.blend_destination = static_cast<GxBlendFactor>((cmode0 >> 5u) & 0x07u);
    state.blend_source = static_cast<GxBlendFactor>((cmode0 >> 8u) & 0x07u);
    state.blend_subtract = (cmode0 & 0x0800u) != 0u;
    state.logic_op = static_cast<GxLogicOp>((cmode0 >> 12u) & 0x0Fu);

    // GENMODE cull encodings: 0 none, 1 back, 2 front, 3 all. GXSetCullMode
    // swaps its front (1) and back (2) API constants when writing the register.
    state.cull_back_faces = cull_mode_ == 1u;
    state.cull_front_faces = cull_mode_ == 2u;
    state.cull_all_faces = cull_mode_ == 3u;
    return state;
}

GxScissor GxBpState::scissor() const noexcept
{
    GxScissor result{};
    if (!initialized_)
        return result;
    const std::uint32_t offset = registers_[0x59u];
    result.offset_x = static_cast<std::int32_t>((offset & 0x3FFu) << 1u);
    result.offset_y = static_cast<std::int32_t>(((offset >> 10u) & 0x3FFu) << 1u);
    const std::uint32_t top_left = registers_[0x20u];
    const std::uint32_t bottom_right = registers_[0x21u];
    // Both registers are zero only before the title programs a scissor.
    result.enabled = top_left != 0u || bottom_right != 0u;
    result.top = static_cast<std::int32_t>(top_left & 0x7FFu) - result.offset_y;
    result.left = static_cast<std::int32_t>((top_left >> 12u) & 0x7FFu) - result.offset_x;
    result.bottom = static_cast<std::int32_t>(bottom_right & 0x7FFu) - result.offset_y;
    result.right = static_cast<std::int32_t>((bottom_right >> 12u) & 0x7FFu) - result.offset_x;
    return result;
}

const GxBpState::TextureUnit& GxBpState::texture_unit(std::size_t index) const noexcept
{
    static const TextureUnit empty{};
    return index < texture_units_.size() ? texture_units_[index] : empty;
}

const GxBpState::TevStage& GxBpState::tev_stage(std::size_t index) const noexcept
{
    static const TevStage empty{};
    return index < tev_stages_.size() ? tev_stages_[index] : empty;
}

} // namespace double_rock::gx
