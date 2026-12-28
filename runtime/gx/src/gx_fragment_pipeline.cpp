#include "double_rock/gx_fragment_pipeline.hpp"

#include "double_rock/gx_texture.hpp"

#include <algorithm>
#include <cstring>
#include <cmath>
#include <limits>

namespace double_rock::gx {
namespace {
struct TileLayout {
    std::uint8_t width;
    std::uint8_t height;
    std::uint8_t bytes;
};

bool GetTileLayout(GxTextureFormat format, TileLayout& layout) noexcept
{
    switch (format) {
    case GxTextureFormat::I4: case GxTextureFormat::C4:
    case GxTextureFormat::CMPR: layout = {8u, 8u, 32u}; return true;
    case GxTextureFormat::I8: case GxTextureFormat::IA4:
    case GxTextureFormat::C8: layout = {8u, 4u, 32u}; return true;
    case GxTextureFormat::IA8: case GxTextureFormat::RGB565:
    case GxTextureFormat::RGB5A3: case GxTextureFormat::C14X2:
        layout = {4u, 4u, 32u}; return true;
    case GxTextureFormat::RGBA8: layout = {4u, 4u, 64u}; return true;
    default: return false;
    }
}

float Clamp01(float value) noexcept
{
    return std::max(0.0f, std::min(1.0f, value));
}

float FractionSelector(std::uint8_t selector) noexcept
{
    static constexpr float values[8] = {
        1.0f, 7.0f / 8.0f, 3.0f / 4.0f, 5.0f / 8.0f,
        1.0f / 2.0f, 3.0f / 8.0f, 1.0f / 4.0f, 1.0f / 8.0f};
    return selector < 8u ? values[selector] : 0.0f;
}

float Channel(const GxColor& color, std::uint8_t channel) noexcept
{
    switch (channel) {
    case 0u: return color.r;
    case 1u: return color.g;
    case 2u: return color.b;
    case 3u: return color.a;
    default: return 0.0f;
    }
}

GxColor Replicate(float value) noexcept
{
    return {value, value, value, value};
}

bool FiniteColor(const GxColor& color) noexcept
{
    return std::isfinite(color.r) && std::isfinite(color.g) &&
           std::isfinite(color.b) && std::isfinite(color.a);
}
} // namespace

void GxFragmentPipeline::Reset() noexcept
{
    state_ = nullptr;
    memory_context_ = nullptr;
    memory_reader_ = nullptr;
    tile_cache_ = {};
    palette_cache_ = {};
    stats_ = {};
}

void GxFragmentPipeline::Configure(const GxBpState* state,
                                   void* memory_context,
                                   GuestMemoryRead memory_reader) noexcept
{
    state_ = state;
    memory_context_ = memory_context;
    memory_reader_ = memory_reader;
    tile_cache_ = {};
    palette_cache_ = {};
    stats_ = {};
}

std::int64_t GxFragmentPipeline::WrapIndex(std::int64_t value,
                                           std::uint32_t size,
                                           GxWrapMode mode) noexcept
{
    const std::int64_t extent = static_cast<std::int64_t>(size);
    if (extent <= 0)
        return 0;
    if (mode == GxWrapMode::Clamp)
        return std::max<std::int64_t>(0, std::min<std::int64_t>(extent - 1, value));
    if (mode == GxWrapMode::Repeat) {
        const std::int64_t result = value % extent;
        return result < 0 ? result + extent : result;
    }
    const std::int64_t period = extent * 2;
    std::int64_t result = value % period;
    if (result < 0)
        result += period;
    return result < extent ? result : period - 1 - result;
}

bool GxFragmentPipeline::LoadTile(std::size_t unit_index,
                                  std::uint32_t tile_x,
                                  std::uint32_t tile_y) noexcept
{
    if (state_ == nullptr || memory_reader_ == nullptr ||
        unit_index >= tile_cache_.size())
        return false;

    const GxBpState::TextureUnit& unit = state_->texture_unit(unit_index);
    TileLayout layout{};
    if (!unit.format_supported || unit.width == 0u || unit.height == 0u ||
        !GetTileLayout(unit.format, layout)) {
        ++stats_.unsupported_textures;
        return false;
    }

    const bool indexed = unit.format == GxTextureFormat::C4 ||
                         unit.format == GxTextureFormat::C8 ||
                         unit.format == GxTextureFormat::C14X2;
    GxTlutLoad tlut{};
    const std::uint8_t* palette_data = nullptr;
    std::size_t palette_entries = 0u;
    std::uint32_t palette_source_address = 0u;
    std::uint16_t palette_entry_count = 0u;
    GxPaletteFormat palette_format = GxPaletteFormat::IA8;
    if (indexed) {
        if (!unit.tlut_format_supported ||
            !state_->FindTlutLoad(unit.tlut_tmem_offset, tlut) ||
            tlut.entry_count == 0u || tlut.entry_count > 16384u) {
            ++stats_.unsupported_textures;
            return false;
        }
        const std::size_t palette_bytes = static_cast<std::size_t>(tlut.entry_count) * 2u;
        if (static_cast<std::uint64_t>(tlut.source_address) + palette_bytes >
            static_cast<std::uint64_t>(UINT32_MAX) + 1u) {
            ++stats_.invalid_fragments;
            return false;
        }
        if (!palette_cache_.valid ||
            palette_cache_.source_address != tlut.source_address ||
            palette_cache_.tmem_offset != tlut.tmem_offset ||
            palette_cache_.entry_count != tlut.entry_count ||
            palette_cache_.format != unit.tlut_format) {
            palette_cache_.valid = false;
            if (!memory_reader_(memory_context_, tlut.source_address,
                                palette_cache_.bytes.data(), palette_bytes)) {
                ++stats_.guest_read_failures;
                return false;
            }
            palette_cache_.source_address = tlut.source_address;
            palette_cache_.tmem_offset = tlut.tmem_offset;
            palette_cache_.entry_count = tlut.entry_count;
            palette_cache_.format = unit.tlut_format;
            palette_cache_.valid = true;
        }
        palette_data = palette_cache_.bytes.data();
        palette_entries = palette_cache_.entry_count;
        palette_source_address = palette_cache_.source_address;
        palette_entry_count = palette_cache_.entry_count;
        palette_format = palette_cache_.format;
    }

    const std::uint32_t tiles_per_row =
        (static_cast<std::uint32_t>(unit.width) + layout.width - 1u) / layout.width;
    const std::uint32_t tiles_per_column =
        (static_cast<std::uint32_t>(unit.height) + layout.height - 1u) / layout.height;
    if (tile_x >= tiles_per_row || tile_y >= tiles_per_column) {
        ++stats_.invalid_fragments;
        return false;
    }
    const std::uint64_t tile_index64 =
        static_cast<std::uint64_t>(tile_y) * tiles_per_row + tile_x;
    const std::uint64_t address64 = static_cast<std::uint64_t>(unit.image_address) +
                                    tile_index64 * layout.bytes;
    if (address64 > UINT32_MAX || address64 + layout.bytes > UINT32_MAX + 1ull) {
        ++stats_.invalid_fragments;
        return false;
    }

    TileCache& cache = tile_cache_[unit_index];
    const std::uint32_t tile_index = static_cast<std::uint32_t>(tile_index64);
    if (cache.valid && cache.base_address == unit.image_address &&
        cache.tile_index == tile_index && cache.width == unit.width &&
        cache.height == unit.height && cache.format == unit.format &&
        cache.palette_source_address == palette_source_address &&
        cache.palette_tmem_offset == (indexed ? tlut.tmem_offset : 0u) &&
        cache.palette_entry_count == palette_entry_count &&
        cache.palette_format == palette_format)
        return true;

    cache.valid = false;
    cache.encoded.fill(0u);
    cache.decoded.fill(0u);
    if (!memory_reader_(memory_context_, static_cast<std::uint32_t>(address64),
                        cache.encoded.data(), layout.bytes)) {
        ++stats_.guest_read_failures;
        return false;
    }

    const GxTextureInfo tile_info{layout.width, layout.height, unit.format};
    const GxTextureStatus status = GxTextureDecoder::Decode(
        tile_info, cache.encoded.data(), layout.bytes, palette_format,
        palette_data, palette_entries, cache.decoded.data(), cache.decoded.size());
    if (status != GxTextureStatus::Ok) {
        ++stats_.unsupported_textures;
        return false;
    }

    cache.base_address = unit.image_address;
    cache.tile_index = tile_index;
    cache.width = unit.width;
    cache.height = unit.height;
    cache.format = unit.format;
    cache.palette_source_address = palette_source_address;
    cache.palette_tmem_offset = indexed ? tlut.tmem_offset : 0u;
    cache.palette_entry_count = palette_entry_count;
    cache.palette_format = palette_format;
    cache.encoded_bytes = layout.bytes;
    cache.tile_width = layout.width;
    cache.tile_height = layout.height;
    cache.valid = true;
    ++stats_.tile_cache_misses;
    return true;
}

bool GxFragmentPipeline::ReadTexel(std::size_t unit_index,
                                   std::int64_t x, std::int64_t y,
                                   GxColor& output) noexcept
{
    if (state_ == nullptr || unit_index >= tile_cache_.size())
        return false;
    const GxBpState::TextureUnit& unit = state_->texture_unit(unit_index);
    if (unit.width == 0u || unit.height == 0u)
        return false;

    x = WrapIndex(x, unit.width, unit.wrap_s);
    y = WrapIndex(y, unit.height, unit.wrap_t);
    TileLayout layout{};
    if (!GetTileLayout(unit.format, layout))
        return false;
    const std::uint32_t ux = static_cast<std::uint32_t>(x);
    const std::uint32_t uy = static_cast<std::uint32_t>(y);
    if (!LoadTile(unit_index, ux / layout.width, uy / layout.height))
        return false;

    const TileCache& cache = tile_cache_[unit_index];
    const std::uint32_t local_x = ux % layout.width;
    const std::uint32_t local_y = uy % layout.height;
    const std::size_t offset =
        (static_cast<std::size_t>(local_y) * layout.width + local_x) * 4u;
    constexpr float kInv255 = 1.0f / 255.0f;
    output = {cache.decoded[offset] * kInv255,
              cache.decoded[offset + 1u] * kInv255,
              cache.decoded[offset + 2u] * kInv255,
              cache.decoded[offset + 3u] * kInv255};
    return true;
}

bool GxFragmentPipeline::SampleUnit(std::size_t unit_index, float s, float t,
                                    const std::array<float, 2>& ddx,
                                    const std::array<float, 2>& ddy,
                                    GxColor& output) noexcept
{
    if (state_ == nullptr || unit_index >= GxBpState::kTextureUnitCount ||
        !std::isfinite(s) || !std::isfinite(t)) {
        ++stats_.invalid_fragments;
        return false;
    }
    const GxBpState::TextureUnit& unit = state_->texture_unit(unit_index);
    if (!unit.sampler_filter_supported || unit.width == 0u || unit.height == 0u) {
        ++stats_.unsupported_textures;
        return false;
    }

    ++stats_.texture_samples;
    const float rho_x = std::hypot(ddx[0] * static_cast<float>(unit.width),
                                   ddx[1] * static_cast<float>(unit.height));
    const float rho_y = std::hypot(ddy[0] * static_cast<float>(unit.width),
                                   ddy[1] * static_cast<float>(unit.height));
    const float rho = std::max(rho_x, rho_y);
    const float lod = std::log2(std::max(rho, 1.0e-8f));
    const GxFilterMode filter = lod <= 0.0f ? unit.mag_filter : unit.min_filter;
    if (lod > 0.0f && unit.mipmap_filter != 0u)
        ++stats_.base_level_mipmap_fallbacks;
    if (unit.lod_bias_raw != 0 || unit.min_lod_raw != 0u ||
        unit.max_lod_raw != 0u || unit.max_anisotropy != 0u || unit.diagonal_lod)
        ++stats_.ignored_lod_controls;
    if (filter == GxFilterMode::Nearest) {
        const auto x = static_cast<std::int64_t>(std::floor(s * unit.width + kNearestBias));
        const auto y = static_cast<std::int64_t>(std::floor(t * unit.height + kNearestBias));
        return ReadTexel(unit_index, x, y, output);
    }

    const float fx = s * static_cast<float>(unit.width) - 0.5f;
    const float fy = t * static_cast<float>(unit.height) - 0.5f;
    const std::int64_t x0 = static_cast<std::int64_t>(std::floor(fx));
    const std::int64_t y0 = static_cast<std::int64_t>(std::floor(fy));
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);
    GxColor p00{}, p10{}, p01{}, p11{};
    if (!ReadTexel(unit_index, x0, y0, p00) ||
        !ReadTexel(unit_index, x0 + 1, y0, p10) ||
        !ReadTexel(unit_index, x0, y0 + 1, p01) ||
        !ReadTexel(unit_index, x0 + 1, y0 + 1, p11))
        return false;
    const auto lerp = [](float a, float b, float f) noexcept {
        return a + (b - a) * f;
    };
    output = {
        lerp(lerp(p00.r, p10.r, tx), lerp(p01.r, p11.r, tx), ty),
        lerp(lerp(p00.g, p10.g, tx), lerp(p01.g, p11.g, tx), ty),
        lerp(lerp(p00.b, p10.b, tx), lerp(p01.b, p11.b, tx), ty),
        lerp(lerp(p00.a, p10.a, tx), lerp(p01.a, p11.a, tx), ty)};
    return true;
}

bool GxFragmentPipeline::DecodeTevRegister(std::size_t index,
                                          GxColor& output) const noexcept
{
    if (state_ == nullptr || index >= 4u)
        return false;
    const auto& words = state_->tev_register_words();
    const std::uint32_t low = words[index * 2u] & 0x00FFFFFFu;
    const std::uint32_t high = words[index * 2u + 1u] & 0x00FFFFFFu;
    const bool constant = ((low >> 23u) & 1u) != 0u;
    const bool high_constant = ((high >> 23u) & 1u) != 0u;
    if (constant != high_constant)
        return false;
    const auto component = [constant](std::uint32_t raw) noexcept {
        raw &= 0x7FFu;
        if (constant)
            return static_cast<float>(raw & 0xFFu) / 255.0f;
        std::int32_t signed_value = static_cast<std::int32_t>(raw);
        if ((raw & 0x400u) != 0u)
            signed_value -= 0x800;
        return static_cast<float>(signed_value) / 255.0f;
    };
    output = {component(low), component(high >> 12u),
              component(high), component(low >> 12u)};
    return FiniteColor(output);
}

bool GxFragmentPipeline::EvaluateKonst(
    std::uint8_t selector, bool alpha,
    const std::array<GxColor, 4>& registers,
    GxColor& output) const noexcept
{
    if (selector < 8u) {
        output = Replicate(FractionSelector(selector));
        return true;
    }
    if (alpha) {
        if (selector < 16u || selector > 31u)
            return false;
        const std::uint8_t channel = static_cast<std::uint8_t>((selector - 16u) / 4u);
        const std::uint8_t reg = static_cast<std::uint8_t>((selector - 16u) & 3u);
        output = Replicate(Channel(registers[reg], channel));
        return true;
    }
    if (selector >= 12u && selector <= 15u) {
        output = registers[selector - 12u];
        return true;
    }
    if (selector >= 16u && selector <= 31u) {
        const std::uint8_t channel = static_cast<std::uint8_t>((selector - 16u) / 4u);
        const std::uint8_t reg = static_cast<std::uint8_t>((selector - 16u) & 3u);
        output = Replicate(Channel(registers[reg], channel));
        return true;
    }
    return false;
}

float GxFragmentPipeline::Combine(float a, float b, float c, float d,
                                  bool subtract, std::uint8_t bias,
                                  std::uint8_t scale, bool clamp) noexcept
{
    float result = d + (subtract ? -1.0f : 1.0f) *
        (a * (1.0f - c) + b * c);
    if (bias == 1u) result += 0.5f;
    else if (bias == 2u) result -= 0.5f;
    switch (scale) {
    case 1u: result *= 2.0f; break;
    case 2u: result *= 4.0f; break;
    case 3u: result *= 0.5f; break;
    default: break;
    }
    return clamp ? Clamp01(result) : result;
}

const GxShadeTable* GxFragmentPipeline::BuildSingleStageTable(
    const GxColor& color, const GxColor& color1) noexcept
{
    if (state_ == nullptr || !state_->initialized() || state_->tev_stage_count() != 1u)
        return nullptr;
    const GxBpState::TevStage& stage = state_->tev_stage(0u);
    // Selector 9 feeds texel alpha into colour, which a per-channel table
    // cannot express. The final colour must also land in the PREV register.
    for (const std::uint8_t input : stage.color_inputs)
        if (input == 9u) return nullptr;
    if (stage.color_compare_mode || stage.alpha_compare_mode ||
        stage.raster_swap_table != 0u || stage.texture_swap_table != 0u ||
        state_->indirect_stage_count() != 0u)
        return nullptr;
    TableKey key{};
    key.words[0] = stage.color_environment_raw;
    key.words[1] = stage.alpha_environment_raw;
    key.words[2] = stage.raster_channel;
    key.words[3] = stage.konst_color_selector;
    key.words[4] = stage.konst_alpha_selector;
    std::copy_n(state_->tev_register_words().begin(), 8u, key.words.begin() + 5);
    key.colors = {color, color1};
    static_assert(sizeof(TableKey) == 13u * 4u + 2u * 16u, "no padding to compare");
    if (table_valid_ && std::memcmp(&key, &table_key_, sizeof(key)) == 0) {
        return &cached_table_;
    }
    table_valid_ = false;
    GxShadeTable& table = cached_table_;
    std::array<GxColor, 4> registers{};
    for (std::size_t i = 0u; i < registers.size(); ++i)
        if (!DecodeTevRegister(i, registers[i])) return nullptr;
    GxFragment fragment{};
    fragment.color = color;
    fragment.color1 = color1;
    constexpr float kInv255 = 1.0f / 255.0f;
    for (std::uint32_t i = 0u; i < 256u; ++i) {
        const float value = static_cast<float>(i) * kInv255;
        std::array<GxColor, 4> scratch = registers;
        GxColor result{0.0f, 0.0f, 0.0f, 0.0f};
        if (!EvaluateStage(stage, GxColor{value, value, value, value}, fragment,
                           scratch, result) || !FiniteColor(result))
            return nullptr;
        const auto byte = [](float v) {
            return static_cast<std::uint8_t>(Clamp01(v) * 255.0f + 0.5f);
        };
        table[0][i] = byte(result.r);
        table[1][i] = byte(result.g);
        table[2][i] = byte(result.b);
        table[3][i] = byte(result.a);
    }
    table_key_ = key;
    table_identity_ = true;
    for (std::uint32_t i = 0u; i < 256u; ++i)
        for (const auto& channel : table)
            table_identity_ = table_identity_ && channel[i] == i;
    table_valid_ = true;
    return &cached_table_;
}

bool GxFragmentPipeline::Shade(const GxFragment& fragment,
                               GxColor& output) noexcept
{
    if (state_ == nullptr || !state_->initialized()) {
        output = fragment.color;
        ++stats_.fragments_shaded;
        return FiniteColor(output);
    }

    std::array<GxColor, 4> tev_registers{};
    for (std::size_t i = 0u; i < tev_registers.size(); ++i) {
        if (!DecodeTevRegister(i, tev_registers[i])) {
            ++stats_.unsupported_tev_states;
            return false;
        }
    }
    GxColor previous{0.0f, 0.0f, 0.0f, 0.0f};
    for (std::size_t stage_index = 0u;
         stage_index < state_->tev_stage_count(); ++stage_index) {
        const GxBpState::TevStage& stage = state_->tev_stage(stage_index);
        if (stage.color_compare_mode || stage.alpha_compare_mode ||
            stage.raster_swap_table != 0u || stage.texture_swap_table != 0u ||
            state_->indirect_stage_count() != 0u) {
            ++stats_.unsupported_tev_states;
            return false;
        }

        GxColor texture{0.0f, 0.0f, 0.0f, 0.0f};
        if (stage.texture_enabled) {
            if (stage.texture_coordinate >= fragment.texcoords.size() ||
                !SampleUnit(stage.texture_map,
                            fragment.texcoords[stage.texture_coordinate][0],
                            fragment.texcoords[stage.texture_coordinate][1],
                            fragment.texcoord_ddx[stage.texture_coordinate],
                            fragment.texcoord_ddy[stage.texture_coordinate],
                            texture))
                return false;
        }
        if (!EvaluateStage(stage, texture, fragment, tev_registers, previous))
            return false;
    }

    output = previous;
    if (!FiniteColor(output)) {
        ++stats_.invalid_fragments;
        return false;
    }
    ++stats_.fragments_shaded;
    return true;
}

bool GxFragmentPipeline::EvaluateStage(const GxBpState::TevStage& stage,
                                       const GxColor& texture,
                                       const GxFragment& fragment,
                                       std::array<GxColor, 4>& tev_registers,
                                       GxColor& previous) noexcept
{
        GxColor raster{0.0f, 0.0f, 0.0f, 0.0f};
        if (stage.raster_channel == 0u)
            raster = fragment.color;
        else if (stage.raster_channel == 1u)
            raster = fragment.color1;
        // GX_COLOR_ZERO (4) and GX_COLOR_NULL (7) are deterministic zero
        // raster inputs. Bump-alpha raster channels require the indirect
        // texture pipeline and are intentionally not guessed here.
        if (stage.raster_channel > 1u && stage.raster_channel != 4u &&
            stage.raster_channel != 7u) {
            ++stats_.unsupported_tev_states;
            return false;
        }
        GxColor konst_color{}, konst_alpha{};
        if (!EvaluateKonst(stage.konst_color_selector, false,
                           tev_registers, konst_color) ||
            !EvaluateKonst(stage.konst_alpha_selector, true,
                           tev_registers, konst_alpha)) {
            ++stats_.unsupported_tev_states;
            return false;
        }

        GxColor color_inputs[16]{};
        color_inputs[0] = previous;
        color_inputs[1] = Replicate(previous.a);
        color_inputs[2] = tev_registers[0];
        color_inputs[3] = Replicate(tev_registers[0].a);
        color_inputs[4] = tev_registers[1];
        color_inputs[5] = Replicate(tev_registers[1].a);
        color_inputs[6] = tev_registers[2];
        color_inputs[7] = Replicate(tev_registers[2].a);
        color_inputs[8] = texture;
        color_inputs[9] = Replicate(texture.a);
        color_inputs[10] = raster;
        color_inputs[11] = Replicate(raster.a);
        color_inputs[12] = Replicate(1.0f);
        color_inputs[13] = Replicate(0.5f);
        color_inputs[14] = konst_color;
        color_inputs[15] = Replicate(0.0f);

        const auto alpha_input = [&](std::uint8_t selector, float& value) noexcept {
            switch (selector) {
            case 0u: value = previous.a; return true;
            case 1u: value = tev_registers[0].a; return true;
            case 2u: value = tev_registers[1].a; return true;
            case 3u: value = tev_registers[2].a; return true;
            case 4u: value = texture.a; return true;
            case 5u: value = raster.a; return true;
            case 6u: value = konst_alpha.a; return true;
            case 7u: value = 0.0f; return true;
            default: return false;
            }
        };

        GxColor color_result{};
        const auto& ci = stage.color_inputs;
        if (ci[0] > 15u || ci[1] > 15u || ci[2] > 15u || ci[3] > 15u) {
            ++stats_.unsupported_tev_states;
            return false;
        }
        const GxColor& ca = color_inputs[ci[0]];
        const GxColor& cb = color_inputs[ci[1]];
        const GxColor& cc = color_inputs[ci[2]];
        const GxColor& cd = color_inputs[ci[3]];
        if (stage.color_bias_raw > 2u || stage.color_scale_raw > 3u) {
            ++stats_.unsupported_tev_states;
            return false;
        }
        color_result.r = Combine(ca.r, cb.r, cc.r, cd.r,
            stage.color_subtract, stage.color_bias_raw,
            stage.color_scale_raw, stage.color_clamp);
        color_result.g = Combine(ca.g, cb.g, cc.g, cd.g,
            stage.color_subtract, stage.color_bias_raw,
            stage.color_scale_raw, stage.color_clamp);
        color_result.b = Combine(ca.b, cb.b, cc.b, cd.b,
            stage.color_subtract, stage.color_bias_raw,
            stage.color_scale_raw, stage.color_clamp);

        float aa = 0.0f, ab = 0.0f, ac = 0.0f, ad = 0.0f;
        if (!alpha_input(stage.alpha_inputs[0], aa) ||
            !alpha_input(stage.alpha_inputs[1], ab) ||
            !alpha_input(stage.alpha_inputs[2], ac) ||
            !alpha_input(stage.alpha_inputs[3], ad) ||
            stage.alpha_bias_raw > 2u || stage.alpha_scale_raw > 3u) {
            ++stats_.unsupported_tev_states;
            return false;
        }
        color_result.a = Combine(aa, ab, ac, ad,
            stage.alpha_subtract, stage.alpha_bias_raw,
            stage.alpha_scale_raw, stage.alpha_clamp);

        const std::uint8_t color_dest = stage.color_destination;
        const std::uint8_t alpha_dest = stage.alpha_destination;
        if (color_dest > 3u || alpha_dest > 3u) {
            ++stats_.unsupported_tev_states;
            return false;
        }
        GxColor& color_target = color_dest == 0u ? previous : tev_registers[color_dest - 1u];
        color_target.r = color_result.r;
        color_target.g = color_result.g;
        color_target.b = color_result.b;
        GxColor& alpha_target = alpha_dest == 0u ? previous : tev_registers[alpha_dest - 1u];
        alpha_target.a = color_result.a;
        return true;
}

} // namespace double_rock::gx
