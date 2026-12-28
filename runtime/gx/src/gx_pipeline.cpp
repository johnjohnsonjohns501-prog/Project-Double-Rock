#include "double_rock/gx_pipeline.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace double_rock::gx {
namespace {
float Clamp01(float v) noexcept { return std::max(0.0f, std::min(1.0f, v)); }

float BiasValue(GxTevBias bias) noexcept
{
    switch (bias) {
    case GxTevBias::AddHalf: return 0.5f;
    case GxTevBias::SubtractHalf: return -0.5f;
    case GxTevBias::Zero: default: return 0.0f;
    }
}

float ScaleValue(GxTevScale scale) noexcept
{
    switch (scale) {
    case GxTevScale::Two: return 2.0f;
    case GxTevScale::Four: return 4.0f;
    case GxTevScale::Half: return 0.5f;
    case GxTevScale::One: default: return 1.0f;
    }
}

bool ValidSource(GxTevSource source) noexcept
{
    return static_cast<std::uint8_t>(source) <=
           static_cast<std::uint8_t>(GxTevSource::Half);
}

const GxColor* ResolveSource(GxTevSource source,
                             const GxTevContext& context,
                             GxColor& constant) noexcept
{
    switch (source) {
    case GxTevSource::Previous: return &context.previous;
    case GxTevSource::Texture: return &context.texture;
    case GxTevSource::Raster: return &context.raster;
    case GxTevSource::Konst: return &context.konst;
    case GxTevSource::Register0: return &context.registers[0];
    case GxTevSource::Register1: return &context.registers[1];
    case GxTevSource::Register2: return &context.registers[2];
    case GxTevSource::Zero: constant = {0, 0, 0, 0}; return &constant;
    case GxTevSource::One: constant = {1, 1, 1, 1}; return &constant;
    case GxTevSource::Half: constant = {0.5f, 0.5f, 0.5f, 0.5f}; return &constant;
    default: return nullptr;
    }
}

float Combine(float a, float b, float c, float d,
              GxTevOperation operation, GxTevBias bias,
              GxTevScale scale, bool clamp) noexcept
{
    const float interpolation = a * (1.0f - c) + b * c;
    float result = operation == GxTevOperation::Subtract
        ? d - interpolation : d + interpolation;
    result = (result + BiasValue(bias)) * ScaleValue(scale);
    return clamp ? Clamp01(result) : result;
}

float WrapCoordinate(float v, GxWrapMode mode) noexcept
{
    switch (mode) {
    case GxWrapMode::Repeat:
        return v - std::floor(v);
    case GxWrapMode::Mirror: {
        const float period = v - std::floor(v / 2.0f) * 2.0f;
        return period <= 1.0f ? period : 2.0f - period;
    }
    case GxWrapMode::Clamp:
    default:
        return Clamp01(v);
    }
}

std::int64_t WrapIndex(std::int64_t i, std::uint32_t size,
                       GxWrapMode mode) noexcept
{
    const std::int64_t n = static_cast<std::int64_t>(size);
    if (mode == GxWrapMode::Clamp)
        return std::max<std::int64_t>(0, std::min<std::int64_t>(n - 1, i));
    if (mode == GxWrapMode::Repeat) {
        const std::int64_t m = i % n;
        return m < 0 ? m + n : m;
    }
    const std::int64_t period = n * 2;
    std::int64_t m = i % period;
    if (m < 0) m += period;
    return m < n ? m : period - 1 - m;
}

GxColor ReadPixel(const GxTextureView& texture, std::int64_t x,
                  std::int64_t y, GxWrapMode wrap_s,
                  GxWrapMode wrap_t) noexcept
{
    x = WrapIndex(x, texture.width, wrap_s);
    y = WrapIndex(y, texture.height, wrap_t);
    const std::uint8_t* p = texture.rgba8 +
        static_cast<std::size_t>(y) * texture.stride_bytes +
        static_cast<std::size_t>(x) * 4u;
    constexpr float kInv255 = 1.0f / 255.0f;
    return {p[0] * kInv255, p[1] * kInv255,
            p[2] * kInv255, p[3] * kInv255};
}

float Edge(float ax, float ay, float bx, float by,
           float px, float py) noexcept
{
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

} // namespace

bool DepthPass(float incoming, float stored, GxDepthCompare compare) noexcept
{
    switch (compare) {
    case GxDepthCompare::Never: return false;
    case GxDepthCompare::Less: return incoming < stored;
    case GxDepthCompare::Equal: return incoming == stored;
    case GxDepthCompare::LessEqual: return incoming <= stored;
    case GxDepthCompare::Greater: return incoming > stored;
    case GxDepthCompare::NotEqual: return incoming != stored;
    case GxDepthCompare::GreaterEqual: return incoming >= stored;
    case GxDepthCompare::Always: return true;
    default: return false;
    }
}

namespace {

float BlendFactorValue(GxBlendFactor factor, std::size_t channel,
                       const GxColor& source, const GxColor& destination) noexcept
{
    switch (factor) {
    case GxBlendFactor::Zero: return 0.0f;
    case GxBlendFactor::One: return 1.0f;
    case GxBlendFactor::SourceColor:
        return channel == 3u ? Clamp01(source.a) : Clamp01(channel == 0u ? source.r :
            (channel == 1u ? source.g : source.b));
    case GxBlendFactor::InverseSourceColor:
        return 1.0f - BlendFactorValue(GxBlendFactor::SourceColor, channel, source, destination);
    case GxBlendFactor::SourceAlpha: return Clamp01(source.a);
    case GxBlendFactor::InverseSourceAlpha: return 1.0f - Clamp01(source.a);
    case GxBlendFactor::DestinationAlpha: return Clamp01(destination.a);
    case GxBlendFactor::InverseDestinationAlpha: return 1.0f - Clamp01(destination.a);
    default: return 1.0f;
    }
}

std::uint8_t ApplyLogicOp(std::uint8_t source, std::uint8_t destination,
                          GxLogicOp operation) noexcept
{
    switch (operation) {
    case GxLogicOp::Clear: return 0u;
    case GxLogicOp::And: return static_cast<std::uint8_t>(source & destination);
    case GxLogicOp::AndReverse: return static_cast<std::uint8_t>(source & ~destination);
    case GxLogicOp::Copy: return source;
    case GxLogicOp::AndInverted: return static_cast<std::uint8_t>(~source & destination);
    case GxLogicOp::Noop: return destination;
    case GxLogicOp::Xor: return static_cast<std::uint8_t>(source ^ destination);
    case GxLogicOp::Or: return static_cast<std::uint8_t>(source | destination);
    case GxLogicOp::Nor: return static_cast<std::uint8_t>(~(source | destination));
    case GxLogicOp::Equivalence: return static_cast<std::uint8_t>(~(source ^ destination));
    case GxLogicOp::Invert: return static_cast<std::uint8_t>(~destination);
    case GxLogicOp::OrReverse: return static_cast<std::uint8_t>(source | ~destination);
    case GxLogicOp::CopyInverted: return static_cast<std::uint8_t>(~source);
    case GxLogicOp::OrInverted: return static_cast<std::uint8_t>(~source | destination);
    case GxLogicOp::Nand: return static_cast<std::uint8_t>(~(source & destination));
    case GxLogicOp::Set: return 0xFFu;
    default: return source;
    }
}

std::uint8_t ToByte(float value) noexcept
{
    const float scaled = Clamp01(value) * 255.0f;
    return static_cast<std::uint8_t>(scaled + 0.5f);
}

bool FiniteVertex(const GxScreenVertex& v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) &&
           std::isfinite(v.inverse_w) && std::isfinite(v.color.r) &&
           std::isfinite(v.color.g) && std::isfinite(v.color.b) &&
           std::isfinite(v.color.a) && std::isfinite(v.color1.r) &&
           std::isfinite(v.color1.g) && std::isfinite(v.color1.b) &&
           std::isfinite(v.color1.a) && std::isfinite(v.s) && std::isfinite(v.t) &&
           [&v]() noexcept {
               for (const auto& uv : v.texcoords)
                   if (!std::isfinite(uv[0]) || !std::isfinite(uv[1]))
                       return false;
               return true;
           }();
}
} // namespace

bool EvaluateTevStage(const GxTevStage& stage, GxTevContext& context) noexcept
{
    if (stage.destination > 3u) return false;
    for (GxTevSource source : stage.color_sources)
        if (!ValidSource(source)) return false;
    for (GxTevSource source : stage.alpha_sources)
        if (!ValidSource(source)) return false;
    if (static_cast<std::uint8_t>(stage.color_operation) > 1u ||
        static_cast<std::uint8_t>(stage.alpha_operation) > 1u ||
        static_cast<std::uint8_t>(stage.color_bias) > 2u ||
        static_cast<std::uint8_t>(stage.alpha_bias) > 2u ||
        static_cast<std::uint8_t>(stage.color_scale) > 3u ||
        static_cast<std::uint8_t>(stage.alpha_scale) > 3u)
        return false;

    GxColor c[4]{};
    for (std::size_t i = 0; i < 4u; ++i) {
        GxColor constant{};
        const GxColor* source = ResolveSource(stage.color_sources[i], context, constant);
        if (source == nullptr) return false;
        c[i] = *source;
    }
    GxColor a[4]{};
    for (std::size_t i = 0; i < 4u; ++i) {
        GxColor constant{};
        const GxColor* source = ResolveSource(stage.alpha_sources[i], context, constant);
        if (source == nullptr) return false;
        a[i] = *source;
    }

    GxColor result{};
    result.r = Combine(c[0].r, c[1].r, c[2].r, c[3].r,
                       stage.color_operation, stage.color_bias,
                       stage.color_scale, stage.clamp);
    result.g = Combine(c[0].g, c[1].g, c[2].g, c[3].g,
                       stage.color_operation, stage.color_bias,
                       stage.color_scale, stage.clamp);
    result.b = Combine(c[0].b, c[1].b, c[2].b, c[3].b,
                       stage.color_operation, stage.color_bias,
                       stage.color_scale, stage.clamp);
    result.a = Combine(a[0].a, a[1].a, a[2].a, a[3].a,
                       stage.alpha_operation, stage.alpha_bias,
                       stage.alpha_scale, stage.clamp);

    if (stage.destination == 0u) context.previous = result;
    else context.registers[stage.destination - 1u] = result;
    return true;
}

bool EvaluateTevPipeline(const GxTevStage* stages, std::size_t stage_count,
                         GxTevContext& context) noexcept
{
    if ((stages == nullptr && stage_count != 0u) || stage_count > 16u)
        return false;
    for (std::size_t i = 0u; i < stage_count; ++i)
        if (!EvaluateTevStage(stages[i], context)) return false;
    return true;
}

bool SampleTexture(const GxTextureView& texture, float s, float t,
                   GxWrapMode wrap_s, GxWrapMode wrap_t,
                   GxFilterMode filter, GxColor& output) noexcept
{
    if (texture.rgba8 == nullptr || texture.width == 0u || texture.height == 0u ||
        texture.width > 16384u || texture.height > 16384u ||
        static_cast<std::uint8_t>(wrap_s) > 2u ||
        static_cast<std::uint8_t>(wrap_t) > 2u ||
        static_cast<std::uint8_t>(filter) > 1u ||
        texture.width > std::numeric_limits<std::size_t>::max() / 4u ||
        texture.stride_bytes < static_cast<std::size_t>(texture.width) * 4u)
        return false;
    if (texture.height > 1u &&
        texture.stride_bytes > std::numeric_limits<std::size_t>::max() / texture.height)
        return false;
    if (!std::isfinite(s) || !std::isfinite(t)) return false;
    s = WrapCoordinate(s, wrap_s);
    t = WrapCoordinate(t, wrap_t);
    if (filter == GxFilterMode::Nearest) {
        const auto x = static_cast<std::int64_t>(std::floor(s * texture.width));
        const auto y = static_cast<std::int64_t>(std::floor(t * texture.height));
        output = ReadPixel(texture, x, y, wrap_s, wrap_t);
        return true;
    }

    const float fx = s * static_cast<float>(texture.width) - 0.5f;
    const float fy = t * static_cast<float>(texture.height) - 0.5f;
    const std::int64_t x0 = static_cast<std::int64_t>(std::floor(fx));
    const std::int64_t y0 = static_cast<std::int64_t>(std::floor(fy));
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);
    const GxColor p00 = ReadPixel(texture, x0, y0, wrap_s, wrap_t);
    const GxColor p10 = ReadPixel(texture, x0 + 1, y0, wrap_s, wrap_t);
    const GxColor p01 = ReadPixel(texture, x0, y0 + 1, wrap_s, wrap_t);
    const GxColor p11 = ReadPixel(texture, x0 + 1, y0 + 1, wrap_s, wrap_t);
    const auto lerp = [](float a, float b, float f) noexcept { return a + (b - a) * f; };
    output.r = lerp(lerp(p00.r, p10.r, tx), lerp(p01.r, p11.r, tx), ty);
    output.g = lerp(lerp(p00.g, p10.g, tx), lerp(p01.g, p11.g, tx), ty);
    output.b = lerp(lerp(p00.b, p10.b, tx), lerp(p01.b, p11.b, tx), ty);
    output.a = lerp(lerp(p00.a, p10.a, tx), lerp(p01.a, p11.a, tx), ty);
    return true;
}

bool RasterizeTriangle(const GxScreenVertex& a, const GxScreenVertex& b,
                       const GxScreenVertex& c, const GxRasterTarget& target,
                       const GxRasterState& state, void* shader_context,
                       GxFragmentShader shader, GxRasterStats& stats) noexcept
{
    stats = {};
    if (target.rgba8 == nullptr || target.width == 0u || target.height == 0u ||
        target.width > 16384u || target.height > 16384u || shader == nullptr ||
        !FiniteVertex(a) || !FiniteVertex(b) || !FiniteVertex(c) ||
        target.width > std::numeric_limits<std::size_t>::max() / 4u ||
        target.color_stride_bytes < static_cast<std::size_t>(target.width) * 4u ||
        ((state.depth_test || state.depth_write) && target.depth == nullptr) ||
        ((state.depth_test || state.depth_write) && target.depth_stride_floats < target.width))
        return false;

    const float area = Edge(a.x, a.y, b.x, b.y, c.x, c.y);
    if (std::fabs(area) < 1.0e-12f) return true;
    if (state.cull_all_faces ||
        (state.cull_back_faces && area >= 0.0f) ||
        (state.cull_front_faces && area < 0.0f)) return true;

    const float min_xf = std::min({a.x, b.x, c.x});
    const float min_yf = std::min({a.y, b.y, c.y});
    const float max_xf = std::max({a.x, b.x, c.x});
    const float max_yf = std::max({a.y, b.y, c.y});
    if (max_xf < 0.0f || max_yf < 0.0f ||
        min_xf >= static_cast<float>(target.width) ||
        min_yf >= static_cast<float>(target.height)) return true;
    const std::int32_t min_x = std::max(target.scissor_left,
        static_cast<std::int32_t>(std::max(0.0f, std::floor(min_xf))));
    const std::int32_t min_y = std::max(target.scissor_top,
        static_cast<std::int32_t>(std::max(0.0f, std::floor(min_yf))));
    const std::int32_t max_x = std::min(target.scissor_right,
        static_cast<std::int32_t>(std::min(
            static_cast<float>(target.width - 1u), std::ceil(max_xf))));
    const std::int32_t max_y = std::min(target.scissor_bottom,
        static_cast<std::int32_t>(std::min(
            static_cast<float>(target.height - 1u), std::ceil(max_yf))));

    const float inv_area = 1.0f / area;
    const bool perspective = a.inverse_w > 1.0e-20f && b.inverse_w > 1.0e-20f &&
                             c.inverse_w > 1.0e-20f;
    const bool flat_depth = a.z == b.z && b.z == c.z;
    const float dwa_dx = (c.y - b.y) * inv_area;
    const float dwb_dx = (a.y - c.y) * inv_area;
    const float dwc_dx = (b.y - a.y) * inv_area;
    const float dwa_dy = -(c.x - b.x) * inv_area;
    const float dwb_dy = -(a.x - c.x) * inv_area;
    const float dwc_dy = -(b.x - a.x) * inv_area;
    for (std::int32_t y = min_y; y <= max_y; ++y) {
        for (std::int32_t x = min_x; x <= max_x; ++x) {
            ++stats.candidate_pixels;
            const float px = static_cast<float>(x) + 0.5f;
            const float py = static_cast<float>(y) + 0.5f;
            const float wa = Edge(b.x, b.y, c.x, c.y, px, py) * inv_area;
            const float wb = Edge(c.x, c.y, a.x, a.y, px, py) * inv_area;
            const float wc = 1.0f - wa - wb;
            constexpr float kInsideEpsilon = -1.0e-6f;
            if (wa < kInsideEpsilon || wb < kInsideEpsilon || wc < kInsideEpsilon)
                continue;
            ++stats.covered_pixels;

            float pa = wa, pb = wb, pc = wc;
            if (perspective) {
                const float denominator = wa * a.inverse_w + wb * b.inverse_w + wc * c.inverse_w;
                if (std::fabs(denominator) < 1.0e-20f) continue;
                pa = wa * a.inverse_w / denominator;
                pb = wb * b.inverse_w / denominator;
                pc = wc * c.inverse_w / denominator;
            }
            // Interpolating a constant adds rounding noise, which would break
            // LEQUAL tests between coplanar 2D layers.
            const float depth = flat_depth ? a.z
                                           : wa * a.z + wb * b.z + wc * c.z;
            const std::size_t depth_index = static_cast<std::size_t>(y) *
                target.depth_stride_floats + static_cast<std::size_t>(x);
            if (state.depth_test &&
                !DepthPass(depth, target.depth[depth_index], state.depth_compare)) {
                ++stats.depth_rejected;
                continue;
            }

            GxFragment fragment{};
            fragment.x = static_cast<std::uint32_t>(x);
            fragment.y = static_cast<std::uint32_t>(y);
            fragment.depth = depth;
            fragment.color = {
                pa * a.color.r + pb * b.color.r + pc * c.color.r,
                pa * a.color.g + pb * b.color.g + pc * c.color.g,
                pa * a.color.b + pb * b.color.b + pc * c.color.b,
                pa * a.color.a + pb * b.color.a + pc * c.color.a};
            fragment.color1 = {
                pa * a.color1.r + pb * b.color1.r + pc * c.color1.r,
                pa * a.color1.g + pb * b.color1.g + pc * c.color1.g,
                pa * a.color1.b + pb * b.color1.b + pc * c.color1.b,
                pa * a.color1.a + pb * b.color1.a + pc * c.color1.a};
            for (std::size_t coord = 0u; coord < fragment.texcoords.size(); ++coord) {
                // The legacy s/t pair remains the canonical first texture
                // coordinate set. The extended arrays carry sets 1..7.
                const float au = coord == 0u ? a.s : a.texcoords[coord][0];
                const float bu = coord == 0u ? b.s : b.texcoords[coord][0];
                const float cu = coord == 0u ? c.s : c.texcoords[coord][0];
                const float av = coord == 0u ? a.t : a.texcoords[coord][1];
                const float bv = coord == 0u ? b.t : b.texcoords[coord][1];
                const float cv = coord == 0u ? c.t : c.texcoords[coord][1];
                fragment.texcoords[coord][0] = pa * au + pb * bu + pc * cu;
                fragment.texcoords[coord][1] = pa * av + pb * bv + pc * cv;

                if (perspective) {
                    const float wa_iw = wa * a.inverse_w;
                    const float wb_iw = wb * b.inverse_w;
                    const float wc_iw = wc * c.inverse_w;
                    const float denominator = wa_iw + wb_iw + wc_iw;
                    const float dden_dx = dwa_dx * a.inverse_w +
                        dwb_dx * b.inverse_w + dwc_dx * c.inverse_w;
                    const float dden_dy = dwa_dy * a.inverse_w +
                        dwb_dy * b.inverse_w + dwc_dy * c.inverse_w;
                    const float nu = wa_iw * au + wb_iw * bu + wc_iw * cu;
                    const float nv = wa_iw * av + wb_iw * bv + wc_iw * cv;
                    const float dnu_dx = dwa_dx * a.inverse_w * au +
                        dwb_dx * b.inverse_w * bu + dwc_dx * c.inverse_w * cu;
                    const float dnu_dy = dwa_dy * a.inverse_w * au +
                        dwb_dy * b.inverse_w * bu + dwc_dy * c.inverse_w * cu;
                    const float dnv_dx = dwa_dx * a.inverse_w * av +
                        dwb_dx * b.inverse_w * bv + dwc_dx * c.inverse_w * cv;
                    const float dnv_dy = dwa_dy * a.inverse_w * av +
                        dwb_dy * b.inverse_w * bv + dwc_dy * c.inverse_w * cv;
                    const float denominator_squared = denominator * denominator;
                    if (denominator_squared > 1.0e-30f) {
                        fragment.texcoord_ddx[coord][0] =
                            (dnu_dx * denominator - nu * dden_dx) / denominator_squared;
                        fragment.texcoord_ddy[coord][0] =
                            (dnu_dy * denominator - nu * dden_dy) / denominator_squared;
                        fragment.texcoord_ddx[coord][1] =
                            (dnv_dx * denominator - nv * dden_dx) / denominator_squared;
                        fragment.texcoord_ddy[coord][1] =
                            (dnv_dy * denominator - nv * dden_dy) / denominator_squared;
                    }
                } else {
                    fragment.texcoord_ddx[coord][0] =
                        dwa_dx * au + dwb_dx * bu + dwc_dx * cu;
                    fragment.texcoord_ddy[coord][0] =
                        dwa_dy * au + dwb_dy * bu + dwc_dy * cu;
                    fragment.texcoord_ddx[coord][1] =
                        dwa_dx * av + dwb_dx * bv + dwc_dx * cv;
                    fragment.texcoord_ddy[coord][1] =
                        dwa_dy * av + dwb_dy * bv + dwc_dy * cv;
                }
            }
            fragment.s = pa * a.s + pb * b.s + pc * c.s;
            fragment.t = pa * a.t + pb * b.t + pc * c.t;
            fragment.texcoords[0][0] = fragment.s;
            fragment.texcoords[0][1] = fragment.t;
            GxColor shaded{};
            if (!shader(shader_context, fragment, shaded)) {
                ++stats.shader_rejected_pixels;
                continue;
            }

            std::uint8_t* destination = target.rgba8 +
                static_cast<std::size_t>(y) * target.color_stride_bytes +
                static_cast<std::size_t>(x) * 4u;
            const GxColor destination_color{
                destination[0] / 255.0f, destination[1] / 255.0f,
                destination[2] / 255.0f, destination[3] / 255.0f};
            const std::uint8_t source_bytes[4] = {
                ToByte(shaded.r), ToByte(shaded.g),
                ToByte(shaded.b), ToByte(shaded.a)};
            if (source_bytes[0] == 0u && source_bytes[1] == 0u &&
                source_bytes[2] == 0u)
                ++stats.zero_rgb_fragments;
            else
                ++stats.nonzero_rgb_fragments;

            bool color_changed = false;
            bool alpha_changed = false;
            if (state.logic_op_enabled) {
                if (state.color_update) {
                    for (std::size_t channel = 0u; channel < 3u; ++channel) {
                        const std::uint8_t result = ApplyLogicOp(
                            source_bytes[channel], destination[channel], state.logic_op);
                        color_changed = color_changed || result != destination[channel];
                        destination[channel] = result;
                    }
                } else {
                    ++stats.color_write_suppressed_pixels;
                }
                if (state.alpha_update) {
                    const std::uint8_t result = ApplyLogicOp(
                        source_bytes[3], destination[3], state.logic_op);
                    alpha_changed = result != destination[3];
                    destination[3] = result;
                } else {
                    ++stats.alpha_write_suppressed_pixels;
                }
            } else {
                GxColor blended = shaded;
                if (state.alpha_blend) {
                    float source_components[4] = {
                        shaded.r, shaded.g, shaded.b, shaded.a};
                    float destination_components[4] = {
                        destination_color.r, destination_color.g,
                        destination_color.b, destination_color.a};
                    for (std::size_t channel = 0u; channel < 4u; ++channel) {
                        const float source_factor = BlendFactorValue(
                            state.blend_source, channel, shaded, destination_color);
                        const float destination_factor = BlendFactorValue(
                            state.blend_destination, channel, shaded, destination_color);
                        const float source_term = source_components[channel] * source_factor;
                        const float destination_term = destination_components[channel] * destination_factor;
                        source_components[channel] = state.blend_subtract
                            ? source_term - destination_term
                            : source_term + destination_term;
                    }
                    blended = {source_components[0], source_components[1],
                               source_components[2], source_components[3]};
                }
                const std::uint8_t blended_bytes[4] = {
                    ToByte(blended.r), ToByte(blended.g),
                    ToByte(blended.b), ToByte(blended.a)};
                if (state.color_update) {
                    for (std::size_t channel = 0u; channel < 3u; ++channel) {
                        color_changed = color_changed ||
                                        blended_bytes[channel] != destination[channel];
                        destination[channel] = blended_bytes[channel];
                    }
                } else {
                    ++stats.color_write_suppressed_pixels;
                }
                if (state.alpha_update) {
                    alpha_changed = blended_bytes[3] != destination[3];
                    destination[3] = blended_bytes[3];
                } else {
                    ++stats.alpha_write_suppressed_pixels;
                }
            }
            if (color_changed) ++stats.color_pixels_changed;
            if (alpha_changed) ++stats.alpha_pixels_changed;
            if (color_changed || alpha_changed) ++stats.pixels_changed;
            if (state.depth_write)
                target.depth[depth_index] = depth;
            ++stats.shaded_pixels;
        }
    }
    return true;
}

} // namespace double_rock::gx
