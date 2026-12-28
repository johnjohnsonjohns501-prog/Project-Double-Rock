#include "double_rock/gx_efb.hpp"

#include "double_rock/gx_texture.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace double_rock::gx {
namespace {
// For values inside the range of std::int32_t; no library call.
inline std::int32_t FloorToInt(float value) noexcept
{
    const auto whole = static_cast<std::int32_t>(value);
    return whole - (static_cast<float>(whole) > value ? 1 : 0);
}
inline std::int32_t CeilToInt(float value) noexcept
{
    const auto whole = static_cast<std::int32_t>(value);
    return whole + (static_cast<float>(whole) < value ? 1 : 0);
}

// Pixels and depths as words, whatever type their buffer has.
using PixelWord = std::uint32_t __attribute__((may_alias));
using DepthWord = std::int32_t __attribute__((may_alias));

struct SpanCounts {
    std::uint32_t rejected{}, nonzero{}, changed{};
};

using TexelWord = std::uint16_t __attribute__((may_alias));

// One of the four rows of each tile of a copy to a RGB565 or RGB5A3 texture.
template <bool kRgb565>
void EncodeTileRow(const PixelWord* in, TexelWord* out, std::uint32_t tiles) noexcept
{
    for (; tiles != 0u; --tiles, out += 12)
        for (std::uint32_t i = 0u; i < 4u; ++i) {
            const std::uint32_t v = *in++;
            std::uint32_t texel;
            if (kRgb565)
                texel = (v & 0xF8u) << 8u | (v >> 5u & 0x7E0u) | (v >> 19u & 0x1Fu);
            else if (v >= 0xE0000000u)
                texel = 0x8000u | (v & 0xF8u) << 7u | (v >> 6u & 0x3E0u) | (v >> 19u & 0x1Fu);
            else
                texel = (v >> 29u) << 12u | (v & 0xF0u) << 4u | (v >> 8u & 0xF0u) |
                        (v >> 20u & 0x0Fu);
            *out++ = __builtin_bswap16(static_cast<std::uint16_t>(texel));
        }
}

// Shades and stores one pixel that has passed the depth test.
template <bool kBlend, bool kShade>
inline void StorePixel(PixelWord* out, std::uint32_t after, const GxShadeTable& shades,
                       SpanCounts& counts) noexcept
{
    if (kShade)
        after = static_cast<std::uint32_t>(shades[0][after & 255u]) |
                static_cast<std::uint32_t>(shades[1][(after >> 8u) & 255u]) << 8u |
                static_cast<std::uint32_t>(shades[2][(after >> 16u) & 255u]) << 16u |
                static_cast<std::uint32_t>(shades[3][after >> 24u]) << 24u;
    if ((after << 8u) != 0u) ++counts.nonzero;
    const std::uint32_t alpha = after >> 24u;
    if (kBlend && alpha != 255u) {
        if (alpha == 0u) return; // blending leaves the pixel as it was
        const std::uint32_t before = *out, inverse = 255u - alpha;
        const auto mix = [&](std::uint32_t shift) {
            const std::uint32_t value = ((after >> shift) & 255u) * alpha +
                                        ((before >> shift) & 255u) * inverse + 128u;
            return ((value + (value >> 8u)) >> 8u) << shift;
        };
        after = mix(0u) | mix(8u) | mix(16u) | mix(24u);
    }
    if (after != *out) {
        ++counts.changed;
        *out = after;
    }
}

// What the pixels of one row have in common. u counts from the first decoded
// column; fy is the filter fraction between the two lines.
struct Span {
    PixelWord* out{};
    DepthWord* depth{};
    std::uint32_t count{};
    std::int32_t z{};
    bool write_depth{};
    const std::uint32_t* line0{};
    const std::uint32_t* line1{};
    std::uint32_t fy{};
    std::int32_t u{}, step{};
};

// One row of a triangle whose texels all lie inside the texture, writing every
// channel: the same result as the general loop. Depths are compared as
// integers, which orders them alike when z is not negative.
template <bool kFilter, bool kDepth, bool kBlend, bool kShade>
void DrawSpan(const Span& span, const GxShadeTable& shades, SpanCounts& total) noexcept
{
    SpanCounts counts;
    PixelWord* out = span.out;
    DepthWord* depth = span.depth;
    const std::uint32_t* const line0 = span.line0;
    const std::uint32_t* const line1 = span.line1;
    const std::int32_t z = span.z, step = span.step;
    const std::uint32_t fy = span.fy;
    std::int32_t u = kFilter ? span.u + 128 : span.u;
    for (PixelWord* const end = out + span.count; out != end; ++out, ++depth, u += step) {
        if (kDepth && z > *depth) {
            ++counts.rejected;
            continue;
        }
        const std::uint32_t* const at = line0 + (u >> 16);
        std::uint32_t texel = at[0];
        if (kFilter) {
            const std::uint32_t fx = static_cast<std::uint32_t>(u >> 8) & 255u;
            const std::uint32_t* const below = line1 + (u >> 16);
            const std::uint32_t p1 = at[1], p2 = below[0], p3 = below[1];
            if (texel != p1 || texel != p2 || texel != p3) {
                // Two channels a word: 255 * 256 fits half of one.
                constexpr std::uint32_t kPair = 0x00FF00FFu;
                const std::uint32_t gx = 256u - fx;
                const std::uint32_t rb = (texel & kPair) * gx + (p1 & kPair) * fx;
                const std::uint32_t ga =
                    (texel >> 8u & kPair) * gx + (p1 >> 8u & kPair) * fx;
                if (fy == 0u) {
                    texel = ((rb + 0x00800080u) >> 8u & kPair) |
                            ((ga + 0x00800080u) & ~kPair);
                } else {
                    const std::uint32_t rb1 = (p2 & kPair) * gx + (p3 & kPair) * fx;
                    const std::uint32_t ga1 =
                        (p2 >> 8u & kPair) * gx + (p3 >> 8u & kPair) * fx;
                    const std::uint32_t gy = 256u - fy;
                    const auto low = [&](std::uint32_t a, std::uint32_t b) {
                        return ((a & 0xFFFFu) * gy + (b & 0xFFFFu) * fy + 32768u) >> 16u;
                    };
                    const auto high = [&](std::uint32_t a, std::uint32_t b) {
                        return ((a >> 16u) * gy + (b >> 16u) * fy + 32768u) >> 16u;
                    };
                    texel = low(rb, rb1) | low(ga, ga1) << 8u | high(rb, rb1) << 16u |
                            high(ga, ga1) << 24u;
                }
            }
        }
        if (span.write_depth) *depth = z;
        StorePixel<kBlend, kShade>(out, texel, shades, counts);
    }
    total.rejected += counts.rejected;
    total.nonzero += counts.nonzero;
    total.changed += counts.changed;
}

using SpanFunction = void (*)(const Span&, const GxShadeTable&, SpanCounts&) noexcept;
constexpr SpanFunction kSpans[16] = {
    &DrawSpan<false, false, false, false>, &DrawSpan<false, false, false, true>,
    &DrawSpan<false, false, true, false>,  &DrawSpan<false, false, true, true>,
    &DrawSpan<false, true, false, false>,  &DrawSpan<false, true, false, true>,
    &DrawSpan<false, true, true, false>,   &DrawSpan<false, true, true, true>,
    &DrawSpan<true, false, false, false>,  &DrawSpan<true, false, false, true>,
    &DrawSpan<true, false, true, false>,   &DrawSpan<true, false, true, true>,
    &DrawSpan<true, true, false, false>,   &DrawSpan<true, true, false, true>,
    &DrawSpan<true, true, true, false>,    &DrawSpan<true, true, true, true>};
} // namespace


bool GxEfbSurface::Initialize(std::uint8_t* rgba8, std::size_t rgba8_size,
                              float* depth, std::size_t depth_count,
                              std::uint32_t width,
                              std::uint32_t height) noexcept
{
    Reset();
    if (rgba8 == nullptr || depth == nullptr || width == 0u || height == 0u ||
        width > 4096u || height > 4096u ||
        width > std::numeric_limits<std::size_t>::max() / 4u)
        return false;

    const std::size_t row_bytes = static_cast<std::size_t>(width) * 4u;
    if (height > std::numeric_limits<std::size_t>::max() / row_bytes)
        return false;
    const std::size_t required_color = row_bytes * height;
    if (height > std::numeric_limits<std::size_t>::max() / width)
        return false;
    const std::size_t required_depth = static_cast<std::size_t>(width) * height;
    if (rgba8_size < required_color || depth_count < required_depth)
        return false;

    rgba8_ = rgba8;
    depth_ = depth;
    rgba8_size_ = rgba8_size;
    depth_count_ = depth_count;
    width_ = width;
    height_ = height;
    initialized_ = true;
    Clear();
    return true;
}

void GxEfbSurface::Reset() noexcept
{
    rgba8_ = nullptr;
    depth_ = nullptr;
    rgba8_size_ = 0u;
    depth_count_ = 0u;
    width_ = 0u;
    height_ = 0u;
    raster_state_ = GxRasterState{};
    bp_state_ = nullptr;
    use_bp_raster_state_ = false;
    fragment_pipeline_.Reset();
    stats_ = {};
    copy_registers_.fill(0u);
    copy_writer_context_ = nullptr;
    copy_writer_ = nullptr;
    display_rect_ = {};
    display_ready_ = false;
    clear_pending_ = false;
    applied_clear_valid_ = false;
    dirty_ = {};
    deferred_count_ = 0u;
    deferred_state_count_ = 0u;
    new_draw_ = true;
    half_rgba8_ = nullptr;
    half_depth_ = nullptr;
    display_half_ = false;
    initialized_ = false;
}

void GxEfbSurface::Clear(std::uint8_t r, std::uint8_t g,
                         std::uint8_t b, std::uint8_t a,
                         float depth_value) noexcept
{
    stats_ = {};
    if (!initialized_)
        return;
    clear_pending_ = false;
    applied_clear_valid_ = false;
    deferred_count_ = 0u;
    deferred_state_count_ = 0u;
    new_draw_ = true;
    display_half_ = false;
    display_rect_ = {};
    display_ready_ = false;

    const std::size_t pixels = static_cast<std::size_t>(width_) * height_;
    for (std::size_t i = 0u; i < pixels; ++i) {
        std::uint8_t* pixel = rgba8_ + i * 4u;
        pixel[0] = r;
        pixel[1] = g;
        pixel[2] = b;
        pixel[3] = a;
        depth_[i] = depth_value;
    }
}

void GxEfbSurface::Add(std::uint64_t& destination,
                       std::uint64_t value) noexcept
{
    if (value > std::numeric_limits<std::uint64_t>::max() - destination)
        destination = std::numeric_limits<std::uint64_t>::max();
    else
        destination += value;
}

bool GxEfbSurface::ShadeFragment(void* context, const GxFragment& fragment,
                                 GxColor& output) noexcept
{
    if (context == nullptr)
        return false;
    auto* surface = static_cast<GxEfbSurface*>(context);
    return surface->fragment_pipeline_.Shade(fragment, output);
}

bool GxEfbSurface::ToScreen(const GxVertex& vertex, const GxScissor& scissor,
                            GxScreenVertex& screen) noexcept
{
    if (!vertex.has_position || !vertex.has_screen_position)
        return false;
    screen.x = vertex.screen_position[0] - static_cast<float>(scissor.offset_x);
    screen.y = vertex.screen_position[1] - static_cast<float>(scissor.offset_y);
    screen.z = vertex.screen_position[2];
    screen.inverse_w = 1.0f;
    if (vertex.has_clip_position &&
        std::fabs(vertex.clip_position[3]) > 1.0e-20f)
        screen.inverse_w = 1.0f / vertex.clip_position[3];

    screen.color = (vertex.color_mask & 0x01u) != 0u
        ? GxColor{vertex.colors[0][0], vertex.colors[0][1],
                  vertex.colors[0][2], vertex.colors[0][3]}
        : GxColor{1.0f, 1.0f, 1.0f, 1.0f};
    screen.color1 = (vertex.color_mask & 0x02u) != 0u
        ? GxColor{vertex.colors[1][0], vertex.colors[1][1],
                  vertex.colors[1][2], vertex.colors[1][3]}
        : screen.color;

    for (std::size_t coord = 0u; coord < vertex.texcoords.size(); ++coord) {
        if ((vertex.texcoord_mask & (1u << coord)) != 0u) {
            screen.texcoords[coord][0] = vertex.texcoords[coord][0];
            screen.texcoords[coord][1] = vertex.texcoords[coord][1];
        }
    }
    screen.s = screen.texcoords[0][0];
    screen.t = screen.texcoords[0][1];
    return true;
}

bool GxEfbSurface::SubmitQuad(const GxVertex (&vertices)[4]) noexcept
{
    if (!initialized_ || !fast_path_enabled_ || !use_bp_raster_state_ ||
        bp_state_ == nullptr || !bp_state_->initialized())
        return false;
    // Leaving before anything is changed: the triangles follow instead.
    const auto& p = vertices;
    const auto same = [&](std::size_t a, std::size_t b, std::size_t axis) {
        return p[a].screen_position[axis] == p[b].screen_position[axis];
    };
    if (!((same(0u, 1u, 0u) && same(1u, 2u, 1u) && same(2u, 3u, 0u) && same(3u, 0u, 1u)) ||
          (same(0u, 1u, 1u) && same(1u, 2u, 0u) && same(2u, 3u, 1u) && same(3u, 0u, 0u))))
        return false;
    const GxScissor scissor = bp_state_->scissor();
    GxScreenVertex corners[4]{};
    for (std::size_t i = 0u; i < 4u; ++i)
        if (!ToScreen(vertices[i], scissor, corners[i]))
            return false;
    raster_state_ = bp_state_->raster_state();
    if (!DrawRectangle(corners, scissor))
        return false;
    Add(stats_.triangles_submitted, 2u);
    return true;
}

bool GxEfbSurface::QuadCallbackThunk(void* context,
                                     const GxVertex (&vertices)[4]) noexcept
{
    return context != nullptr && static_cast<GxEfbSurface*>(context)->SubmitQuad(vertices);
}

// corners: consecutive corners of an upright rectangle.
bool GxEfbSurface::DrawRectangle(const GxScreenVertex (&corners)[4],
                                 const GxScissor& scissor) noexcept
{
    const GxScreenVertex& a = corners[0];
    const GxScreenVertex& d = corners[3];
    const auto same_color = [](const GxColor& x, const GxColor& y) {
        return x.r == y.r && x.g == y.g && x.b == y.b && x.a == y.a;
    };
    // DrawFlatTriangle looks at the first three; the fourth has to agree.
    if (d.z != a.z || d.inverse_w != a.inverse_w || !same_color(d.color, a.color) ||
        !same_color(d.color1, a.color1))
        return false;
    for (std::size_t map = 0u; map < a.texcoords.size(); ++map)
        for (std::size_t axis = 0u; axis < 2u; ++axis)
            if (!(std::fabs(a.texcoords[map][axis] + corners[2].texcoords[map][axis] -
                            corners[1].texcoords[map][axis] - d.texcoords[map][axis]) <
                  1.0e-6f))
                return false;
    const GxScreenVertex half[3] = {corners[0], corners[1], corners[2]};
    const Rect area = Coverage(half, scissor);
    // Large ones are held back until the copy, see Defer.
    if (static_cast<std::uint64_t>(area.width) * area.height * 2u >=
        static_cast<std::uint64_t>(width_) * height_)
        return false;
    display_ready_ = false;
    Materialize();
    FlushPendingClear();
    MarkDirty(area);
    return DrawNow(half, FullTarget(scissor), false, true);
}

void GxEfbSurface::MarkDirty(const Rect& area) noexcept
{
    if (dirty_.width == 0u || dirty_.height == 0u) {
        dirty_ = area;
    } else if (area.width != 0u) {
        const std::uint32_t right = std::max(dirty_.x + dirty_.width, area.x + area.width);
        const std::uint32_t bottom = std::max(dirty_.y + dirty_.height, area.y + area.height);
        dirty_.x = std::min(dirty_.x, area.x);
        dirty_.y = std::min(dirty_.y, area.y);
        dirty_.width = right - dirty_.x;
        dirty_.height = bottom - dirty_.y;
    }
}

void GxEfbSurface::SubmitTriangle(const GxTriangle& triangle) noexcept
{
    if (!initialized_)
        return;
    display_ready_ = false;
    Add(stats_.triangles_submitted, 1u);

    const bool use_bp_state = use_bp_raster_state_ && bp_state_ != nullptr &&
                              bp_state_->initialized();
    const GxScissor scissor = use_bp_state ? bp_state_->scissor() : GxScissor{};

    GxScreenVertex screen[3]{};
    for (std::size_t i = 0u; i < 3u; ++i)
        if (!ToScreen(triangle.vertices[i], scissor, screen[i])) {
            Add(stats_.triangles_without_viewport, 1u);
            return;
        }

    if (use_bp_state)
        raster_state_ = bp_state_->raster_state();

    const std::uint8_t primitive = triangle.source_primitive & 0xF8u;
    if (primitive == 0xA8u || primitive == 0xB0u) {
        SubmitLine(screen, scissor);
        return;
    }
    DrawScreenTriangle(screen, scissor);
}

void GxEfbSurface::SubmitLine(const GxScreenVertex (&ends)[3],
                              const GxScissor& scissor) noexcept
{
    // BP 0x22 bits 0-7: width in sixths of a pixel. A line covers half its
    // width on each side, measured along its minor axis.
    const float width = use_bp_raster_state_ && bp_state_ != nullptr
        ? static_cast<float>(bp_state_->registers()[0x22u] & 0xFFu) / 6.0f : 1.0f;
    GxScreenVertex a = ends[0], b = ends[1];
    const float dx = b.x - a.x, dy = b.y - a.y;
    if (width <= 0.0f || !std::isfinite(dx) || !std::isfinite(dy) ||
        (dx == 0.0f && dy == 0.0f))
        return;
    const bool horizontal = std::fabs(dx) >= std::fabs(dy);
    if (fast_path_enabled_ && horizontal && std::fabs(dx) >= 1.0f)
        FlattenLineTexture(a, b);
    // Hardware samples a pixel 7/12 of the way across it and this rasterizer
    // half-way, which decides the row of a one-pixel line on a whole number.
    constexpr float kSampleShift = 1.0f / 12.0f;
    const float low = -width * 0.5f - kSampleShift, high = width * 0.5f - kSampleShift;
    GxScreenVertex quad[4] = {a, b, b, a};
    for (std::size_t i = 0u; i < 4u; ++i)
        (horizontal ? quad[i].y : quad[i].x) += i < 2u ? low : high;
    // Lines have no facing, so culling does not apply to them.
    const GxRasterState saved = raster_state_;
    raster_state_.cull_all_faces = false;
    raster_state_.cull_back_faces = false;
    raster_state_.cull_front_faces = false;
    const bool upright = horizontal ? quad[0].y == quad[1].y : quad[0].x == quad[1].x;
    if (!(upright && fast_path_enabled_ && use_bp_raster_state_ && bp_state_ != nullptr &&
          bp_state_->initialized() && DrawRectangle(quad, scissor))) {
        const GxScreenVertex first[3] = {quad[0], quad[1], quad[2]};
        const GxScreenVertex second[3] = {quad[0], quad[2], quad[3]};
        DrawScreenTriangle(first, scissor);
        DrawScreenTriangle(second, scissor);
    }
    raster_state_ = saved;
}

void GxEfbSurface::FlattenLineTexture(GxScreenVertex& a, GxScreenVertex& b) noexcept
{
    // MM9 draws each scanline as a line whose t runs from texel row n to n+1,
    // so that every pixel samples row n. With nearest filtering a constant t
    // inside that row is the same picture, and suits the fast path.
    if (bp_state_ == nullptr || bp_state_->tev_stage_count() != 1u)
        return;
    const GxBpState::TevStage& stage = bp_state_->tev_stage(0u);
    if (!stage.texture_enabled || stage.texture_coordinate >= 8u ||
        stage.texture_map >= GxBpState::kTextureUnitCount ||
        a.inverse_w != b.inverse_w)
        return;
    const GxBpState::TextureUnit& unit = bp_state_->texture_unit(stage.texture_map);
    if (unit.mag_filter == GxFilterMode::Bilinear ||
        unit.min_filter == GxFilterMode::Bilinear || unit.height == 0u)
        return;
    const float height = static_cast<float>(unit.height);
    float& ta = a.texcoords[stage.texture_coordinate][1];
    float& tb = b.texcoords[stage.texture_coordinate][1];
    // Pixel centres lie at least this far inside either end.
    const float half = 0.25f * (tb - ta) / std::fabs(b.x - a.x);
    const float row = std::floor((ta + half) * height);
    if (!std::isfinite(row) || row != std::floor((tb - half) * height))
        return;
    ta = tb = (row + 0.5f) / height;
    if (stage.texture_coordinate == 0u)
        a.t = b.t = ta;
}

GxRasterTarget GxEfbSurface::FullTarget(const GxScissor& scissor) const noexcept
{
    GxRasterTarget target{};
    target.rgba8 = rgba8_;
    target.depth = depth_;
    target.width = width_;
    target.height = height_;
    target.color_stride_bytes = static_cast<std::size_t>(width_) * 4u;
    target.depth_stride_floats = width_;
    if (scissor.enabled) {
        target.scissor_left = scissor.left;
        target.scissor_top = scissor.top;
        target.scissor_right = scissor.right;
        target.scissor_bottom = scissor.bottom;
    }
    return target;
}

GxEfbSurface::Rect GxEfbSurface::Coverage(const GxScreenVertex (&v)[3],
                                          const GxScissor& scissor) const noexcept
{
    // Pixels whose centre can lie inside; the whole EFB if a coordinate is unusable.
    float left = v[0].x, right = v[0].x, top = v[0].y, bottom = v[0].y;
    for (const GxScreenVertex& p : v) {
        if (!(std::fabs(p.x) < 1.0e6f && std::fabs(p.y) < 1.0e6f))
            return {0u, 0u, width_, height_};
        left = std::min(left, p.x);
        right = std::max(right, p.x);
        top = std::min(top, p.y);
        bottom = std::max(bottom, p.y);
    }
    std::int32_t x0 = FloorToInt(left);
    std::int32_t y0 = FloorToInt(top);
    std::int32_t x1 = CeilToInt(right);
    std::int32_t y1 = CeilToInt(bottom);
    if (scissor.enabled) {
        x0 = std::max(x0, scissor.left);
        y0 = std::max(y0, scissor.top);
        x1 = std::min(x1, scissor.right + 1);
        y1 = std::min(y1, scissor.bottom + 1);
    }
    x0 = std::max(x0, std::int32_t{0});
    y0 = std::max(y0, std::int32_t{0});
    x1 = std::min(x1, static_cast<std::int32_t>(width_));
    y1 = std::min(y1, static_cast<std::int32_t>(height_));
    if (x1 <= x0 || y1 <= y0)
        return {};
    return {static_cast<std::uint32_t>(x0), static_cast<std::uint32_t>(y0),
            static_cast<std::uint32_t>(x1 - x0), static_cast<std::uint32_t>(y1 - y0)};
}

void GxEfbSurface::DrawScreenTriangle(const GxScreenVertex (&screen)[3],
                                      const GxScissor& scissor) noexcept
{
    if (Defer(screen, scissor))
        return;
    Materialize();
    FlushPendingClear();
    MarkDirty(Coverage(screen, scissor));
    (void)DrawNow(screen, FullTarget(scissor), true);
}

bool GxEfbSurface::Defer(const GxScreenVertex (&screen)[3],
                         const GxScissor& scissor) noexcept
{
    if (half_rgba8_ == nullptr || half_depth_ == nullptr || !fast_path_enabled_ ||
        !use_bp_raster_state_ || bp_state_ == nullptr || !bp_state_->initialized() ||
        deferred_count_ == deferred_.size() ||
        (new_draw_ && deferred_state_count_ == deferred_states_.size()))
        return false;
    const Rect area = Coverage(screen, scissor);
    if (static_cast<std::uint64_t>(area.width) * area.height * 2u <
        static_cast<std::uint64_t>(width_) * height_)
        return false;
    if (new_draw_ || deferred_state_count_ == 0u) {
        deferred_states_[deferred_state_count_++] = *bp_state_;
        new_draw_ = false;
    }
    DeferredTriangle& entry = deferred_[deferred_count_++];
    std::copy_n(screen, 3u, entry.v);
    entry.scissor = scissor;
    entry.raster = raster_state_;
    entry.coverage = area;
    entry.state = static_cast<std::uint8_t>(deferred_state_count_ - 1u);
    return true;
}

void GxEfbSurface::UseState(const GxBpState* state) noexcept
{
    bp_state_ = state;
    fragment_pipeline_.SetState(state);
    fragment_pipeline_.InvalidateTextureCache();
    rows_valid_ = false;
}

void GxEfbSurface::Materialize() noexcept
{
    const std::size_t count = deferred_count_;
    if (count == 0u)
        return;
    FlushPendingClear();
    dirty_ = {0u, 0u, width_, height_};
    const GxBpState* live_state = bp_state_;
    const GxRasterState live_raster = raster_state_;
    for (std::size_t i = 0u; i < count; ++i) {
        const DeferredTriangle& entry = deferred_[i];
        if (i == 0u || entry.state != deferred_[i - 1u].state)
            UseState(&deferred_states_[entry.state]);
        raster_state_ = entry.raster;
        (void)DrawNow(entry.v, FullTarget(entry.scissor), true);
        if (yield_ != nullptr) yield_(yield_context_);
    }
    UseState(live_state);
    raster_state_ = live_raster;
    deferred_count_ = 0u;
    deferred_state_count_ = 0u;
    new_draw_ = true;
}

// True if triangles index and index+1 form an opaque rectangle over the whole
// display that passes the depth test against everything before it.
bool GxEfbSurface::HidesEarlier(std::size_t index, float nearest_earlier) noexcept
{
    if (index + 1u >= deferred_count_)
        return false;
    const DeferredTriangle* pair = &deferred_[index];
    const GxRasterState& state = pair[0].raster;
    const GxScissor& scissor = pair[0].scissor;
    constexpr float kRight = static_cast<float>(kHalfWidth * 2u);
    constexpr float kBottom = static_cast<float>(kHalfHeight * 2u);
    if (pair[0].state != pair[1].state || !state.color_update ||
        !state.depth_test || !state.depth_write ||
        (state.depth_compare != GxDepthCompare::LessEqual &&
         state.depth_compare != GxDepthCompare::Always) ||
        state.logic_op_enabled || state.cull_all_faces ||
        (state.depth_compare == GxDepthCompare::LessEqual &&
         pair[0].v[0].z > nearest_earlier) ||
        (scissor.enabled && (scissor.left > 0 || scissor.top > 0 ||
                             scissor.right < static_cast<std::int32_t>(kHalfWidth * 2u) - 1 ||
                             scissor.bottom < static_cast<std::int32_t>(kHalfHeight * 2u) - 1)))
        return false;
    float left = pair[0].v[0].x, right = left, top = pair[0].v[0].y, bottom = top;
    for (const GxScreenVertex& p : pair[0].v) {
        left = std::min(left, p.x);
        right = std::max(right, p.x);
        top = std::min(top, p.y);
        bottom = std::max(bottom, p.y);
    }
    if (!(left <= 0.0f && top <= 0.0f && right >= kRight && bottom >= kBottom))
        return false;
    // Each half must hold three corners of the box, and miss opposite ones.
    unsigned missing[2]{};
    for (std::size_t t = 0u; t < 2u; ++t) {
        unsigned corners = 0u;
        for (const GxScreenVertex& p : pair[t].v) {
            if ((p.x != left && p.x != right) || (p.y != top && p.y != bottom) ||
                p.z != pair[0].v[0].z || p.color.a != pair[0].v[0].color.a ||
                p.color1.a != pair[0].v[0].color1.a)
                return false;
            corners |= 1u << ((p.x == right ? 1u : 0u) | (p.y == bottom ? 2u : 0u));
        }
        missing[t] = 15u & ~corners;
        if (missing[t] == 0u || (missing[t] & (missing[t] - 1u)) != 0u)
            return false;
        const GxScreenVertex* v = pair[t].v;
        const float area = (v[2].x - v[0].x) * (v[1].y - v[0].y) -
                           (v[2].y - v[0].y) * (v[1].x - v[0].x);
        if ((state.cull_back_faces && area >= 0.0f) ||
            (state.cull_front_faces && area < 0.0f))
            return false;
    }
    if ((missing[0] | missing[1]) != 9u && (missing[0] | missing[1]) != 6u)
        return false;
    if (!state.alpha_blend)
        return true;
    // Blending: only textures without alpha are known to be opaque.
    const GxBpState& bp = deferred_states_[pair[0].state];
    const GxBpState::TevStage& stage = bp.tev_stage(0u);
    if (bp.tev_stage_count() != 1u || !stage.texture_enabled ||
        stage.texture_map >= GxBpState::kTextureUnitCount ||
        bp.texture_unit(stage.texture_map).format != GxTextureFormat::RGB565 ||
        state.blend_subtract || state.blend_source != GxBlendFactor::SourceAlpha ||
        state.blend_destination != GxBlendFactor::InverseSourceAlpha)
        return false;
    fragment_pipeline_.SetState(&bp);
    const GxShadeTable* table = fragment_pipeline_.BuildSingleStageTable(
        pair[0].v[0].color, pair[0].v[0].color1);
    return table != nullptr && (*table)[3][255] == 255u;
}

bool GxEfbSurface::RenderHalf(const Rect& rect) noexcept
{
    constexpr std::uint32_t kPixels = kHalfWidth * kHalfHeight;
    if (rect.x != 0u || rect.y != 0u || rect.width != kHalfWidth * 2u ||
        rect.height != kHalfHeight * 2u)
        return false;
    for (std::size_t i = 0u; i < deferred_count_; ++i) {
        const Rect& area = deferred_[i].coverage;
        if (area.x + area.width > rect.width || area.y + area.height > rect.height)
            return false; // would survive this copy's clear
    }
    // Bring the EFB up to date first; after a clear only drawn pixels change.
    FlushPendingClear();
    const PendingClear& clear = applied_clear_;
    const bool uniform = applied_clear_valid_ && clear.rect.x == 0u && clear.rect.y == 0u &&
        clear.rect.width >= rect.width && clear.rect.height >= rect.height &&
        (dirty_.width == 0u || dirty_.height == 0u);

    const GxBpState* live_state = bp_state_;
    const GxRasterState live_raster = raster_state_;
    std::size_t first = 0u;
    if (uniform) {
        float nearest = clear.depth;
        for (std::size_t i = 0u; i < deferred_count_; ++i) {
            if (HidesEarlier(i, nearest)) first = i;
            for (const GxScreenVertex& p : deferred_[i].v)
                nearest = std::min(nearest, p.z);
        }
        std::uint32_t color = 0u;
        std::memcpy(&color, clear.rgba.data(), 4u);
        auto* out = reinterpret_cast<std::uint32_t*>(half_rgba8_);
        std::fill_n(out, kPixels, color);
        std::fill_n(half_depth_, kPixels, clear.depth);
    } else {
        for (std::uint32_t y = 0u; y < kHalfHeight; ++y)
            for (std::uint32_t x = 0u; x < kHalfWidth; ++x) {
                const std::size_t from = static_cast<std::size_t>(y) * 2u * width_ + x * 2u;
                const std::size_t to = static_cast<std::size_t>(y) * kHalfWidth + x;
                std::memcpy(half_rgba8_ + to * 4u, rgba8_ + from * 4u, 4u);
                half_depth_[to] = depth_[from];
            }
    }

    bool drawn = true;
    pixel_step_ = 2.0f;
    for (std::size_t i = first; i < deferred_count_ && drawn; ++i) {
        const DeferredTriangle& entry = deferred_[i];
        if (i == first || entry.state != deferred_[i - 1u].state)
            UseState(&deferred_states_[entry.state]);
        raster_state_ = entry.raster;
        // Target pixel n stands for EFB pixel 2n, centre included.
        GxScreenVertex half[3] = {entry.v[0], entry.v[1], entry.v[2]};
        for (GxScreenVertex& p : half) {
            p.x = (p.x - 0.5f) * 0.5f + 0.5f;
            p.y = (p.y - 0.5f) * 0.5f + 0.5f;
        }
        GxRasterTarget target{};
        target.rgba8 = half_rgba8_;
        target.depth = half_depth_;
        target.width = kHalfWidth;
        target.height = kHalfHeight;
        target.color_stride_bytes = kHalfWidth * 4u;
        target.depth_stride_floats = kHalfWidth;
        if (entry.scissor.enabled) {
            target.scissor_left = (std::max(entry.scissor.left, std::int32_t{0}) + 1) / 2;
            target.scissor_top = (std::max(entry.scissor.top, std::int32_t{0}) + 1) / 2;
            target.scissor_right = entry.scissor.right < 0 ? -1 : entry.scissor.right / 2;
            target.scissor_bottom = entry.scissor.bottom < 0 ? -1 : entry.scissor.bottom / 2;
        }
        // DR-151: draw tall triangles in bands and let the host run between
        // them, so a full-screen draw cannot starve the sound or miss input.
        const float top = std::min(half[0].y, std::min(half[1].y, half[2].y));
        const float bottom = std::max(half[0].y, std::max(half[1].y, half[2].y));
        const std::int32_t end = std::min(target.scissor_bottom,
                                          static_cast<std::int32_t>(kHalfHeight) - 1);
        if (yield_ != nullptr && bottom - top > static_cast<float>(kBandRows)) {
            for (std::int32_t y = 0; y <= end && drawn; y += kBandRows) {
                if (static_cast<float>(y) > bottom + 1.0f ||
                    static_cast<float>(y + kBandRows) < top - 1.0f ||
                    y + kBandRows <= target.scissor_top)
                    continue;
                GxRasterTarget band = target;
                band.scissor_top = std::max(target.scissor_top, y);
                band.scissor_bottom = std::min(end, y + kBandRows - 1);
                drawn = DrawNow(half, band, false);
                yield_(yield_context_);
            }
        } else {
            drawn = DrawNow(half, target, false);
            if (yield_ != nullptr) yield_(yield_context_);
        }
    }
    pixel_step_ = 1.0f;
    UseState(live_state);
    raster_state_ = live_raster;
    if (!drawn)
        return false; // nothing but the scratch buffers changed
    Add(stats_.half_pictures, 1u);
    Add(stats_.occluded_triangles, first);
    deferred_count_ = 0u;
    deferred_state_count_ = 0u;
    new_draw_ = true;
    return true;
}

bool GxEfbSurface::DrawNow(const GxScreenVertex (&screen)[3],
                           const GxRasterTarget& target,
                           bool allow_reference, bool rectangle) noexcept
{
    const bool use_bp_state = use_bp_raster_state_ && bp_state_ != nullptr &&
                              bp_state_->initialized();
    GxRasterStats raster_stats{};
    if (fast_path_enabled_ && use_bp_state &&
        DrawFlatTriangle(screen, target, raster_stats, rectangle)) {
        Add(stats_.fast_triangles, rectangle ? 2u : 1u);
    } else if (!allow_reference) {
        return false;
    } else if (!RasterizeTriangle(screen[0], screen[1], screen[2], target,
                           raster_state_, this, &ShadeFragment,
                           raster_stats)) {
        Add(stats_.rasterizer_failures, 1u);
        return true;
    }

    Add(stats_.triangles_rasterized, rectangle ? 2u : 1u);
    Add(stats_.candidate_pixels, raster_stats.candidate_pixels);
    Add(stats_.covered_pixels, raster_stats.covered_pixels);
    Add(stats_.depth_rejected, raster_stats.depth_rejected);
    Add(stats_.shaded_pixels, raster_stats.shaded_pixels);
    Add(stats_.shader_rejected_pixels, raster_stats.shader_rejected_pixels);
    Add(stats_.color_write_suppressed_pixels,
        raster_stats.color_write_suppressed_pixels);
    Add(stats_.alpha_write_suppressed_pixels,
        raster_stats.alpha_write_suppressed_pixels);
    Add(stats_.zero_rgb_fragments, raster_stats.zero_rgb_fragments);
    Add(stats_.nonzero_rgb_fragments, raster_stats.nonzero_rgb_fragments);
    Add(stats_.color_pixels_changed, raster_stats.color_pixels_changed);
    Add(stats_.alpha_pixels_changed, raster_stats.alpha_pixels_changed);
    Add(stats_.pixels_changed, raster_stats.pixels_changed);
    const GxFragmentPipeline::Stats& fragment_stats = fragment_pipeline_.stats();
    stats_.texture_samples = fragment_stats.texture_samples;
    stats_.texture_failures = fragment_stats.guest_read_failures +
                              fragment_stats.unsupported_textures;
    stats_.base_level_mipmap_fallbacks =
        fragment_stats.base_level_mipmap_fallbacks;
    stats_.ignored_lod_controls = fragment_stats.ignored_lod_controls;
    stats_.unsupported_tev_states = fragment_stats.unsupported_tev_states;
    return true;
}

void GxEfbSurface::TriangleCallbackThunk(void* context,
                                        const GxTriangle& triangle) noexcept
{
    if (context != nullptr)
        static_cast<GxEfbSurface*>(context)->SubmitTriangle(triangle);
}

void GxEfbSurface::EventCallbackThunk(void* context, const GxEvent& event) noexcept
{
    if (context == nullptr)
        return;
    // Reported once the draw's vertices have been submitted.
    if (event.type == GxEventType::Draw)
        static_cast<GxEfbSurface*>(context)->EndDraw();
    if (event.type == GxEventType::BpRegister)
        static_cast<GxEfbSurface*>(context)->OnBpRegister(event.register_index,
                                                         event.value);
}

void GxEfbSurface::EndDraw() noexcept
{
    new_draw_ = true;
    fragment_pipeline_.InvalidateTextureCache();
}

const std::uint32_t* GxEfbSurface::TextureRow(std::uint32_t row) noexcept
{
    for (std::size_t i = 0u; i < 2u; ++i)
        if (rows_.row[i] == row)
            return row_decoded_[i].data();
    const GxBpState::TextureUnit& unit = *rows_.unit;
    const std::size_t bytes = static_cast<std::size_t>(rows_.tile_count) * rows_.tile_bytes;
    const std::uint32_t slot = rows_.next;
    rows_.next ^= 1u;
    rows_.row[slot] = kNoRow;
    if (!fragment_pipeline_.ReadGuest(unit.image_address +
                                          (row * rows_.tiles + rows_.first_tile) *
                                              rows_.tile_bytes,
                                      row_encoded_.data(), bytes))
        return nullptr;
    std::uint32_t* out = row_decoded_[slot].data();
    const std::uint32_t stride = rows_.tile_count * rows_.tile_width;
    if (unit.format == GxTextureFormat::RGB565 || unit.format == GxTextureFormat::RGB5A3) {
        const bool rgb565 = unit.format == GxTextureFormat::RGB565;
        const std::uint8_t* in = row_encoded_.data();
        const auto expand5 = [](std::uint32_t v) { v &= 31u; return (v << 3u) | (v >> 2u); };
        for (std::uint32_t tile = 0u; tile < rows_.tile_count; ++tile)
            for (std::uint32_t i = 0u; i < 16u; ++i, in += 2u) {
                const std::uint32_t v = (static_cast<std::uint32_t>(in[0]) << 8u) | in[1];
                std::uint32_t r, g, b, a = 255u;
                if (rgb565) {
                    const std::uint32_t g6 = (v >> 5u) & 63u;
                    r = expand5(v >> 11u);
                    g = (g6 << 2u) | (g6 >> 4u);
                    b = expand5(v);
                } else if ((v & 0x8000u) != 0u) {
                    r = expand5(v >> 10u); g = expand5(v >> 5u); b = expand5(v);
                } else {
                    const std::uint32_t a3 = (v >> 12u) & 7u;
                    a = (a3 << 5u) | (a3 << 2u) | (a3 >> 1u);
                    r = ((v >> 8u) & 15u) * 17u;
                    g = ((v >> 4u) & 15u) * 17u;
                    b = (v & 15u) * 17u;
                }
                out[(i >> 2u) * stride + tile * 4u + (i & 3u)] =
                    r | (g << 8u) | (b << 16u) | (a << 24u);
            }
    } else if ((unit.format == GxTextureFormat::C4 && rows_.palette_entries >= 16u) ||
               (unit.format == GxTextureFormat::C8 && rows_.palette_entries >= 256u)) {
        const std::uint8_t* in = row_encoded_.data();
        const auto color = [&](std::uint32_t index) {
            const std::uint32_t bit = 1u << (index & 31u);
            if ((palette_known_[index >> 5u] & bit) == 0u) {
                (void)GxTextureDecoder::DecodePaletteEntry(
                    palette_bytes_.data() + index * 2u, palette_format_,
                    reinterpret_cast<std::uint8_t*>(&palette_rgba_[index]));
                palette_known_[index >> 5u] |= bit;
            }
            return palette_rgba_[index];
        };
        const bool c4 = unit.format == GxTextureFormat::C4;
        for (std::uint32_t tile = 0u; tile < rows_.tile_count; ++tile)
            for (std::uint32_t y = 0u; y < rows_.tile_height; ++y) {
                std::uint32_t* to = out + y * stride + tile * 8u;
                if (c4)
                    for (std::uint32_t x = 0u; x < 4u; ++x, to += 2) {
                        const std::uint32_t pair = *in++;
                        to[0] = color(pair >> 4u);
                        to[1] = color(pair & 15u);
                    }
                else
                    for (std::uint32_t x = 0u; x < 8u; ++x) to[x] = color(*in++);
            }
    } else if (GxTextureDecoder::Decode(
                   GxTextureInfo{static_cast<std::uint16_t>(stride),
                                 static_cast<std::uint16_t>(rows_.tile_height),
                                 unit.format},
                   row_encoded_.data(), bytes, unit.tlut_format, rows_.palette,
                   rows_.palette_entries, reinterpret_cast<std::uint8_t*>(out),
                   static_cast<std::size_t>(stride) * rows_.tile_height * 4u) !=
               GxTextureStatus::Ok) {
        return nullptr;
    }
    rows_.row[slot] = row;
    return out;
}

bool GxEfbSurface::DrawFlatTriangle(const GxScreenVertex (&v)[3],
                                    const GxRasterTarget& target,
                                    GxRasterStats& raster_stats,
                                    bool rectangle) noexcept
{
    // rectangle: v holds three consecutive corners of an upright one, and all of
    // it is drawn.
    const GxBpState& bp = *bp_state_;
    const GxRasterState& state = raster_state_;
    // State: one plain TEV stage, at most source-alpha blending.
    if (bp.tev_stage_count() != 1u || bp.indirect_stage_count() != 0u ||
        state.logic_op_enabled ||
        (state.alpha_blend &&
         (state.blend_subtract || state.blend_source != GxBlendFactor::SourceAlpha ||
          state.blend_destination != GxBlendFactor::InverseSourceAlpha)))
        return false;
    const GxBpState::TevStage& stage = bp.tev_stage(0u);
    if (!stage.texture_enabled || stage.texture_coordinate >= 8u ||
        stage.texture_map >= GxBpState::kTextureUnitCount)
        return false;

    // Geometry: constant depth, no perspective, constant vertex colours.
    const auto same_color = [](const GxColor& a, const GxColor& b) {
        return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
    };
    for (std::size_t i = 0u; i < 3u; ++i) {
        const GxScreenVertex& p = v[i];
        // The bound keeps the fixed-point texture coordinates in range.
        if (!(std::fabs(p.x) < 8192.0f && std::fabs(p.y) < 8192.0f) ||
            !std::isfinite(p.z) || p.z != v[0].z || p.inverse_w != v[0].inverse_w ||
            !same_color(p.color, v[0].color) || !same_color(p.color1, v[0].color1))
            return false;
    }
    const float area = (v[2].x - v[0].x) * (v[1].y - v[0].y) -
                       (v[2].y - v[0].y) * (v[1].x - v[0].x);
    if (std::fabs(area) < 1.0e-3f)
        return false;
    if (state.cull_all_faces || (state.cull_back_faces && area >= 0.0f) ||
        (state.cull_front_faces && area < 0.0f))
        return true;

    const GxBpState::TextureUnit& unit = bp.texture_unit(stage.texture_map);
    if (!unit.format_supported || !unit.sampler_filter_supported ||
        unit.width > 1024u || unit.height > 1024u)
        return false;
    const float inv_area = 1.0f / area;
    const float width = static_cast<float>(unit.width);
    const float height = static_cast<float>(unit.height);
    float s[3], t[3];
    for (std::size_t i = 0u; i < 3u; ++i) {
        s[i] = v[i].texcoords[stage.texture_coordinate][0] * width;
        t[i] = v[i].texcoords[stage.texture_coordinate][1] * height;
        if (!(std::fabs(s[i]) < 8192.0f && std::fabs(t[i]) < 8192.0f))
            return false;
    }
    // Plane equations for the barycentric weights and texture coordinates.
    const float wa_dx = (v[2].y - v[1].y) * inv_area, wa_dy = (v[1].x - v[2].x) * inv_area;
    const float wb_dx = (v[0].y - v[2].y) * inv_area, wb_dy = (v[2].x - v[0].x) * inv_area;
    const float wc_dx = -wa_dx - wb_dx, wc_dy = -wa_dy - wb_dy;
    const float ds_dx = wa_dx * s[0] + wb_dx * s[1] + wc_dx * s[2];
    const float ds_dy = wa_dy * s[0] + wb_dy * s[1] + wc_dy * s[2];
    const float dt_dx = wa_dx * t[0] + wb_dx * t[1] + wc_dx * t[2];
    const float dt_dy = wa_dy * t[0] + wb_dy * t[1] + wc_dy * t[2];
    if (std::fabs(dt_dx) > 1.0e-5f || !(std::fabs(ds_dx) < 1024.0f))
        return false;
    // The filter depends on the scale only when the two filters differ.
    GxFilterMode filter = unit.mag_filter;
    if (unit.mag_filter != unit.min_filter &&
        !(std::max(std::hypot(ds_dx, dt_dx), std::hypot(ds_dy, dt_dy)) / pixel_step_ <= 1.0f))
        filter = unit.min_filter;
    const bool bilinear = filter == GxFilterMode::Bilinear;

    // With one stage and constant vertex colours each output channel depends
    // on one texel channel, or on texel alpha. Tabulate the reference shader.
    shade_table_ = fragment_pipeline_.BuildSingleStageTable(v[0].color, v[0].color1);
    if (shade_table_ == nullptr)
        return false;
    const GxShadeTable& shades = *shade_table_;

    GxTlutLoad tlut{};
    const bool indexed = unit.format == GxTextureFormat::C4 ||
                         unit.format == GxTextureFormat::C8 ||
                         unit.format == GxTextureFormat::C14X2;
    if (indexed && (!unit.tlut_format_supported ||
                    !bp.FindTlutLoad(unit.tlut_tmem_offset, tlut) ||
                    tlut.entry_count > row_palette_.size() / 2u))
        return false;
    if (rows_valid_ && indexed && palette_loaded_) {
        // Often the same colours again. If not, start over.
        const std::size_t used = tlut.entry_count * 2u;
        rows_valid_ = rows_tlut_.entry_count == tlut.entry_count &&
            fragment_pipeline_.ReadGuest(tlut.source_address, row_palette_.data(), used) &&
            std::memcmp(palette_bytes_.data(), row_palette_.data(), used) == 0;
        palette_loaded_ = !rows_valid_;
    }
    if (!rows_valid_ || rows_tlut_raw_ != (indexed ? unit.tlut_raw : 0u) ||
        rows_.unit != &unit || rows_image0_ != unit.image0_raw ||
        rows_image3_ != unit.image3_raw ||
        rows_tlut_.source_address != tlut.source_address ||
        rows_tlut_.entry_count != tlut.entry_count) {
        rows_valid_ = false;
        rows_ = {};
        rows_.unit = &unit;
        rows_.row = {kNoRow, kNoRow};
        const bool wide = unit.format == GxTextureFormat::I4 ||
                          unit.format == GxTextureFormat::C4 ||
                          unit.format == GxTextureFormat::CMPR ||
                          unit.format == GxTextureFormat::I8 ||
                          unit.format == GxTextureFormat::IA4 ||
                          unit.format == GxTextureFormat::C8;
        const bool tall = unit.format == GxTextureFormat::I4 ||
                          unit.format == GxTextureFormat::C4 ||
                          unit.format == GxTextureFormat::CMPR;
        rows_.tile_width = wide ? 8u : 4u;
        rows_.tile_height = tall ? 8u : 4u;
        rows_.tile_bytes = unit.format == GxTextureFormat::RGBA8 ? 64u : 32u;
        rows_.tiles = (unit.width + rows_.tile_width - 1u) / rows_.tile_width;
        if (indexed) {
            if (!fragment_pipeline_.ReadGuest(tlut.source_address, row_palette_.data(),
                                              tlut.entry_count * 2u))
                return false;
            const std::size_t used = tlut.entry_count * 2u;
            if (palette_format_ != unit.tlut_format || palette_bytes_used_ < used ||
                std::memcmp(palette_bytes_.data(), row_palette_.data(), used) != 0) {
                std::memcpy(palette_bytes_.data(), row_palette_.data(), used);
                palette_bytes_used_ = used;
                palette_format_ = unit.tlut_format;
                palette_known_.fill(0u);
            }
            rows_.palette = row_palette_.data();
            rows_.palette_entries = tlut.entry_count;
        }
        rows_tlut_ = tlut;
        rows_tlut_raw_ = indexed ? unit.tlut_raw : 0u;
        palette_loaded_ = false;
        rows_image0_ = unit.image0_raw;
        rows_image3_ = unit.image3_raw;
        rows_.first_tile = 0u;
        rows_.tile_count = 0u;
        rows_valid_ = true;
    }
    const auto fmin3 = [](float a, float b, float c) { return std::min(a, std::min(b, c)); };
    const auto fmax3 = [](float a, float b, float c) { return std::max(a, std::max(b, c)); };
    std::int32_t min_x = std::max({std::int32_t{0}, target.scissor_left,
        FloorToInt(fmin3(v[0].x, v[1].x, v[2].x))});
    std::int32_t max_x = std::min({static_cast<std::int32_t>(target.width) - 1,
        target.scissor_right,
        CeilToInt(fmax3(v[0].x, v[1].x, v[2].x))});
    std::int32_t min_y = std::max({std::int32_t{0}, target.scissor_top,
        FloorToInt(fmin3(v[0].y, v[1].y, v[2].y))});
    std::int32_t max_y = std::min({static_cast<std::int32_t>(target.height) - 1,
        target.scissor_bottom,
        CeilToInt(fmax3(v[0].y, v[1].y, v[2].y))});

    if (rectangle) {
        // The pixels whose centre lies inside, with the epsilon used below.
        const float x0 = fmin3(v[0].x, v[1].x, v[2].x), x1 = fmax3(v[0].x, v[1].x, v[2].x);
        const float y0 = fmin3(v[0].y, v[1].y, v[2].y), y1 = fmax3(v[0].y, v[1].y, v[2].y);
        const float more_x = (x1 - x0) * 1.0e-6f, more_y = (y1 - y0) * 1.0e-6f;
        min_x = std::max(min_x, CeilToInt(x0 - 0.5f - more_x));
        max_x = std::min(max_x, FloorToInt(x1 - 0.5f + more_x));
        min_y = std::max(min_y, CeilToInt(y0 - 0.5f - more_y));
        max_y = std::min(max_y, FloorToInt(y1 - 0.5f + more_y));
        if (min_x > max_x || min_y > max_y)
            return true;
    }

    // DR-151: decode only the tile columns this triangle can sample, with one
    // texel of margin. Repeating past an edge reaches the other side: use all.
    {
        std::int32_t low = FloorToInt(std::min(s[0], std::min(s[1], s[2]))) - 1;
        std::int32_t high = CeilToInt(std::max(s[0], std::max(s[1], s[2]))) + 1;
        if (rectangle && !bilinear && ds_dy == 0.0f) {
            // Every row samples the same columns: those of the outer pixels.
            const float at = s[0] + kNearestBias +
                             ds_dx * (static_cast<float>(min_x) + 0.5f - v[0].x);
            const float to = at + ds_dx * static_cast<float>(max_x - min_x);
            low = FloorToInt(std::min(at, to) - 0.01f);
            high = FloorToInt(std::max(at, to) + 0.01f);
        }
        const std::int32_t last_column = static_cast<std::int32_t>(unit.width) - 1;
        std::uint32_t first_tile = 0u, end_tile = rows_.tiles;
        if (low >= -1 && high <= last_column + 2 &&
            (unit.wrap_s != GxWrapMode::Repeat || (low >= 0 && high <= last_column))) {
            first_tile = static_cast<std::uint32_t>(std::max(low, std::int32_t{0})) /
                         rows_.tile_width;
            end_tile = static_cast<std::uint32_t>(std::min(high, last_column)) /
                       rows_.tile_width + 1u;
        }
        if (first_tile < rows_.first_tile ||
            end_tile > rows_.first_tile + rows_.tile_count) {
            rows_.first_tile = first_tile;
            rows_.tile_count = end_tile - first_tile;
            rows_.row = {kNoRow, kNoRow};
        }
    }
    // Probe a row now: later failures cannot fall back any more. Take one that
    // is about to be drawn.
    const std::uint32_t probe = static_cast<std::uint32_t>(GxFragmentPipeline::WrapIndex(
        FloorToInt(std::min(t[0], std::min(t[1], t[2])) + kNearestBias), unit.height,
        unit.wrap_t));
    if (TextureRow(probe / rows_.tile_height) == nullptr) {
        rows_valid_ = false;
        return false;
    }

    const float z = v[0].z;
    const std::int32_t step = static_cast<std::int32_t>(std::lround(ds_dx * 65536.0f));
    const bool test_depth = state.depth_test && state.depth_compare != GxDepthCompare::Always;
    const bool less_equal = state.depth_compare == GxDepthCompare::LessEqual;
    const bool copy_only = !state.alpha_blend && state.color_update && state.alpha_update;
    std::uint64_t covered = 0u, rejected = 0u, nonzero = 0u, changed = 0u;
    std::int32_t z_bits = 0;
    std::memcpy(&z_bits, &z, sizeof(z_bits));
    const SpanFunction span =
        state.color_update && state.alpha_update && z_bits >= 0 &&
                (!test_depth || less_equal)
            ? kSpans[(bilinear ? 8u : 0u) | (test_depth ? 4u : 0u) | (state.alpha_blend ? 2u : 0u) |
                     (fragment_pipeline_.shade_table_identity() ? 0u : 1u)]
            : nullptr;
    for (std::int32_t y = min_y; y <= max_y; ++y) {
        const float px = static_cast<float>(min_x) + 0.5f - v[0].x;
        const float py = static_cast<float>(y) + 0.5f - v[0].y;
        // Solve each weight for the covered span, with the reference epsilon.
        float left = 0.0f, right = static_cast<float>(max_x - min_x);
        const auto clip = [&](float w, float dw) {
            w += 1.0e-6f;
            if (dw > 0.0f) left = std::max(left, -w / dw);
            else if (dw < 0.0f) right = std::min(right, -w / dw);
            else if (w < 0.0f) right = -1.0f;
        };
        if (!rectangle) {
            clip(1.0f + wa_dx * px + wa_dy * py, wa_dx);
            clip(wb_dx * px + wb_dy * py, wb_dx);
            clip(wc_dx * px + wc_dy * py, wc_dx);
        }
        if (!(left <= right))
            continue;
        const std::int32_t first = min_x + CeilToInt(left);
        const std::int32_t last = min_x + FloorToInt(right);
        if (first > last)
            continue;
        covered += static_cast<std::uint64_t>(last - first + 1);

        const float bias = bilinear ? 0.5f : 0.0f;
        const float sx = s[0] + ds_dx * (static_cast<float>(first) + 0.5f - v[0].x) +
                         ds_dy * py - bias;
        const float ty = t[0] + dt_dx * px + dt_dy * py - bias;
        // Scaled draws can put pixel centres exactly on a texel boundary. The
        // bias settles those ties the same way in both halves of a quad.
        std::int32_t u = FloorToInt(
            sx * 65536.0f + (bilinear ? 0.5f : kNearestBias * 65536.0f));
        // Hardware keeps a coarse filter fraction.
        const std::int32_t tv = FloorToInt(ty * 256.0f + (bilinear ? 0.5f : kNearestBias * 256.0f));
        const std::uint32_t fy = bilinear ? static_cast<std::uint32_t>(tv & 255) : 0u;
        const std::uint32_t stride = rows_.tile_count * rows_.tile_width;
        const std::uint32_t skipped = rows_.first_tile * rows_.tile_width;
        const std::uint32_t row_shift = rows_.tile_height == 8u ? 3u : 2u;
        const auto line = [&](std::int32_t row) -> const std::uint32_t* {
            const std::uint32_t wrapped =
                static_cast<std::uint32_t>(row) < static_cast<std::uint32_t>(unit.height)
                ? static_cast<std::uint32_t>(row)
                : static_cast<std::uint32_t>(
                      GxFragmentPipeline::WrapIndex(row, unit.height, unit.wrap_t));
            const std::uint32_t* data = TextureRow(wrapped >> row_shift);
            return data == nullptr ? nullptr
                                   : data + (wrapped & (rows_.tile_height - 1u)) * stride;
        };
        const std::uint32_t* line0 = line(tv >> 8);
        const std::uint32_t* line1 = fy != 0u ? line((tv >> 8) + 1) : line0;
        if (line0 == nullptr || line1 == nullptr) {
            raster_stats.shader_rejected_pixels +=
                static_cast<std::uint64_t>(last - first + 1);
            continue;
        }

        const std::size_t start = static_cast<std::size_t>(y) * target.width +
                                  static_cast<std::size_t>(first);
        std::uint8_t* out = target.rgba8 + start * 4u;
        float* depth = target.depth + start;
        const std::int32_t extent = static_cast<std::int32_t>(unit.width);
        if (span != nullptr) {
            // A filtered pixel also reads the column to its right.
            const std::int64_t begin = bilinear ? u + 128 : u;
            const std::int64_t end = begin + static_cast<std::int64_t>(step) * (last - first);
            const std::int64_t limit =
                static_cast<std::int64_t>(bilinear ? extent - 1 : extent) << 16;
            if (begin >= 0 && begin < limit && end >= 0 && end < limit) {
                SpanCounts counts;
                span({reinterpret_cast<PixelWord*>(out), reinterpret_cast<DepthWord*>(depth),
                      static_cast<std::uint32_t>(last - first + 1), z_bits, state.depth_write,
                      line0, line1, fy, u - static_cast<std::int32_t>(skipped << 16u), step},
                     shades, counts);
                rejected += counts.rejected;
                nonzero += counts.nonzero;
                changed += counts.changed;
                continue;
            }
        }
        const auto column = [&](std::int32_t x) {
            return (static_cast<std::uint32_t>(x) < static_cast<std::uint32_t>(extent)
                ? static_cast<std::uint32_t>(x)
                : static_cast<std::uint32_t>(
                      GxFragmentPipeline::WrapIndex(x, unit.width, unit.wrap_s))) - skipped;
        };
        for (std::int32_t x = first; x <= last; ++x, u += step, out += 4u, ++depth) {
            // Nearly every draw compares LessEqual or Always: no call for those.
            if (test_depth && !(less_equal ? z <= *depth
                                           : DepthPass(z, *depth, state.depth_compare))) {
                ++rejected;
                continue;
            }
            std::uint32_t texel;
            const std::uint32_t fx = bilinear
                ? static_cast<std::uint32_t>(((u + 128) >> 8) & 255) : 0u;
            const std::int32_t ix = bilinear ? (u + 128) >> 16 : u >> 16;
            const std::uint32_t c0 = column(ix);
            if ((fx | fy) == 0u) {
                texel = line0[c0];
            } else {
                const std::uint32_t c1 = column(ix + 1);
                const std::uint32_t p[4] = {line0[c0], line0[c1], line1[c0], line1[c1]};
                if (p[0] == p[1] && p[0] == p[2] && p[0] == p[3]) {
                    texel = p[0]; // the weights add up to exactly one
                } else if (fx == 0u || fy == 0u) {
                    // Two texels: the same rounding fits two channels a word.
                    const std::uint32_t q = fy == 0u ? p[1] : p[2];
                    const std::uint32_t f = fy == 0u ? fx : fy;
                    texel = ((((p[0] & 0x00FF00FFu) * (256u - f) +
                               (q & 0x00FF00FFu) * f + 0x00800080u) >> 8u) & 0x00FF00FFu) |
                            ((((p[0] >> 8u) & 0x00FF00FFu) * (256u - f) +
                              ((q >> 8u) & 0x00FF00FFu) * f + 0x00800080u) & 0xFF00FF00u);
                } else {
                const std::uint32_t w[4] = {(256u - fx) * (256u - fy), fx * (256u - fy),
                                            (256u - fx) * fy, fx * fy};
                texel = 0u;
                for (std::uint32_t shift = 0u; shift < 32u; shift += 8u)
                    texel |= ((((p[0] >> shift) & 255u) * w[0] +
                               ((p[1] >> shift) & 255u) * w[1] +
                               ((p[2] >> shift) & 255u) * w[2] +
                               ((p[3] >> shift) & 255u) * w[3] + 32768u) >> 16u) << shift;
                }
            }
            const std::uint32_t r = shades[0][texel & 255u];
            const std::uint32_t g = shades[1][(texel >> 8u) & 255u];
            const std::uint32_t b = shades[2][(texel >> 16u) & 255u];
            const std::uint32_t a = shades[3][texel >> 24u];
            nonzero += (r | g | b) != 0u ? 1u : 0u;
            if (state.depth_write)
                *depth = z;
            std::uint32_t before;
            std::memcpy(&before, out, 4u);
            std::uint32_t after = r | (g << 8u) | (b << 16u) | (a << 24u);
            if (!copy_only) {
                if (state.alpha_blend && a != 255u) {
                    const std::uint32_t inverse = 255u - a;
                    const auto mix = [&](std::uint32_t source, std::uint32_t shift) {
                        const std::uint32_t value =
                            source * a + ((before >> shift) & 255u) * inverse + 128u;
                        return ((value + (value >> 8u)) >> 8u) << shift;
                    };
                    after = mix(r, 0u) | mix(g, 8u) | mix(b, 16u) | mix(a, 24u);
                }
                const std::uint32_t mask = (state.color_update ? 0x00FFFFFFu : 0u) |
                                           (state.alpha_update ? 0xFF000000u : 0u);
                after = (after & mask) | (before & ~mask);
            }
            if (after != before) {
                ++changed;
                std::memcpy(out, &after, 4u);
            }
        }
    }
    raster_stats.candidate_pixels = covered;
    raster_stats.covered_pixels = covered;
    raster_stats.depth_rejected = rejected;
    raster_stats.shaded_pixels = covered - rejected - raster_stats.shader_rejected_pixels;
    raster_stats.nonzero_rgb_fragments = nonzero;
    raster_stats.zero_rgb_fragments = raster_stats.shaded_pixels - nonzero;
    raster_stats.pixels_changed = changed;
    raster_stats.color_pixels_changed = changed;
    if (!state.color_update)
        raster_stats.color_write_suppressed_pixels = raster_stats.shaded_pixels;
    if (!state.alpha_update)
        raster_stats.alpha_write_suppressed_pixels = raster_stats.shaded_pixels;
    fragment_pipeline_.CountSamples(raster_stats.shaded_pixels);
    return true;
}

void GxEfbSurface::OnBpRegister(std::uint8_t reg, std::uint32_t value) noexcept
{
    copy_registers_[reg] = value & 0x00FFFFFFu;
    if (reg == 0x45u || reg == 0x52u || reg == 0x66u)
        rows_valid_ = false;
    if (reg == 0x65u)
        palette_loaded_ = true;
    // A finished draw list lets the guest reuse its textures.
    if (reg == 0x45u)
        Materialize();
    if (reg == 0x52u && initialized_)
        ExecuteCopy(copy_registers_[reg]);
}

void GxEfbSurface::ExecuteCopy(std::uint32_t command) noexcept
{
    // An earlier copy's clear happens before this copy reads the EFB.
    display_ready_ = false;
    display_half_ = false;

    // PE_COPY source: BP 0x49 is the top-left corner, BP 0x4A the size less one.
    const std::uint32_t origin = copy_registers_[0x49u];
    const std::uint32_t size = copy_registers_[0x4Au];
    Rect rect{};
    rect.x = std::min(origin & 0x3FFu, width_);
    rect.y = std::min((origin >> 10u) & 0x3FFu, height_);
    rect.width = std::min((size & 0x3FFu) + 1u, width_ - rect.x);
    rect.height = std::min(((size >> 10u) & 0x3FFu) + 1u, height_ - rect.y);

    const bool to_display = (command & (1u << 14u)) != 0u;
    const bool clears_all = (command & (1u << 11u)) != 0u &&
                            (copy_registers_[0x41u] & 0x18u) == 0x18u &&
                            (copy_registers_[0x40u] & 0x10u) != 0u;
    if (deferred_count_ != 0u && to_display && clears_all && RenderHalf(rect)) {
        display_half_ = true;
    } else {
        Materialize();
        FlushPendingClear();
    }

    if (to_display) {
        Add(stats_.display_copies, 1u);
        display_rect_ = rect;
        display_ready_ = true;
    } else if (CopyToTexture(rect, command)) {
        Add(stats_.texture_copies, 1u);
    }

    if ((command & (1u << 11u)) != 0u) {
        // BP 0x4F holds alpha/red, 0x50 green/blue and 0x51 the 24-bit depth.
        // The clear obeys the PE colour, alpha and depth update enables.
        const std::uint32_t ar = copy_registers_[0x4Fu];
        const std::uint32_t gb = copy_registers_[0x50u];
        pending_clear_.rect = rect;
        pending_clear_.rgba = {static_cast<std::uint8_t>(ar),
                               static_cast<std::uint8_t>(gb >> 8u),
                               static_cast<std::uint8_t>(gb),
                               static_cast<std::uint8_t>(ar >> 8u)};
        pending_clear_.depth = static_cast<float>(copy_registers_[0x51u]);
        pending_clear_.update_color = (copy_registers_[0x41u] & 0x08u) != 0u;
        pending_clear_.update_alpha = (copy_registers_[0x41u] & 0x10u) != 0u;
        pending_clear_.update_depth = (copy_registers_[0x40u] & 0x10u) != 0u;
        clear_pending_ = true;
    }
}

bool GxEfbSurface::CopyToTexture(const Rect& rect, std::uint32_t command) noexcept
{
    if (copy_writer_ == nullptr) {
        Add(stats_.copy_write_failures, 1u);
        return false;
    }
    // Bits 3-6 hold the format with its high bit stored lowest.
    const std::uint32_t field = (command >> 3u) & 0x0Fu;
    const std::uint32_t format = (field >> 1u) | ((field & 1u) << 3u);
    const bool half_scale = (command & (1u << 9u)) != 0u;
    const bool intensity = (command & (1u << 15u)) != 0u;
    const bool rgba8 = format == 6u;
    if (half_scale || intensity || (format != 4u && format != 5u && !rgba8)) {
        Add(stats_.unsupported_copies, 1u);
        return false;
    }

    const std::uint32_t address = copy_registers_[0x4Bu] << 5u;
    const std::uint32_t stride = (copy_registers_[0x4Du] & 0x3FFu) << 5u;
    const std::uint32_t tile_bytes = rgba8 ? 64u : 32u;
    const std::uint32_t tiles_x = (rect.width + 3u) / 4u;
    if (tiles_x * tile_bytes > copy_row_.size()) {
        Add(stats_.unsupported_copies, 1u);
        return false;
    }
    const bool whole_tiles = !rgba8 && ((rect.width | rect.height) & 3u) == 0u;
    for (std::uint32_t ty = 0u; ty < (rect.height + 3u) / 4u; ++ty) {
        if (whole_tiles) {
            // The same as below without its edge cases.
            const auto* in = reinterpret_cast<const PixelWord*>(rgba8_) +
                static_cast<std::size_t>(rect.y + ty * 4u) * width_ + rect.x;
            auto* tile = reinterpret_cast<TexelWord*>(copy_row_.data());
            for (std::uint32_t row = 0u; row < 4u; ++row, in += width_, tile += 4)
                if (format == 4u) EncodeTileRow<true>(in, tile, tiles_x);
                else EncodeTileRow<false>(in, tile, tiles_x);
        }
        for (std::uint32_t tx = 0u; tx < tiles_x && !whole_tiles; ++tx) {
            std::uint8_t* tile = copy_row_.data() + tx * tile_bytes;
            for (std::uint32_t i = 0u; i < 16u; ++i) {
                const std::uint32_t x = rect.x + std::min(tx * 4u + (i & 3u), rect.width - 1u);
                const std::uint32_t y = rect.y + std::min(ty * 4u + (i >> 2u), rect.height - 1u);
                const std::uint8_t* p = rgba8_ +
                    (static_cast<std::size_t>(y) * width_ + x) * 4u;
                if (rgba8) {
                    tile[i * 2u] = p[3];
                    tile[i * 2u + 1u] = p[0];
                    tile[32u + i * 2u] = p[1];
                    tile[33u + i * 2u] = p[2];
                    continue;
                }
                std::uint32_t texel;
                if (format == 4u)
                    texel = ((p[0] >> 3u) << 11u) | ((p[1] >> 2u) << 5u) | (p[2] >> 3u);
                else if (p[3] >= 0xE0u)
                    texel = 0x8000u | ((p[0] >> 3u) << 10u) | ((p[1] >> 3u) << 5u) | (p[2] >> 3u);
                else
                    texel = ((p[3] >> 5u) << 12u) | ((p[0] >> 4u) << 8u) |
                            ((p[1] >> 4u) << 4u) | (p[2] >> 4u);
                tile[i * 2u] = static_cast<std::uint8_t>(texel >> 8u);
                tile[i * 2u + 1u] = static_cast<std::uint8_t>(texel);
            }
        }
        if (!copy_writer_(copy_writer_context_, address + ty * stride,
                          copy_row_.data(), tiles_x * tile_bytes)) {
            Add(stats_.copy_write_failures, 1u);
            return false;
        }
    }
    return true;
}

void GxEfbSurface::FlushPendingClear() noexcept
{
    if (!clear_pending_)
        return;
    clear_pending_ = false;
    Add(stats_.copy_clears, 1u);
    PendingClear clear = pending_clear_;
    const PendingClear& known = applied_clear_;
    const auto inside = [](const Rect& a, const Rect& b) {
        return a.x >= b.x && a.y >= b.y && a.x + a.width <= b.x + b.width &&
               a.y + a.height <= b.y + b.height;
    };
    if (applied_clear_valid_ && clear.update_color && clear.update_alpha &&
        clear.update_depth && clear.rgba == known.rgba && clear.depth == known.depth &&
        inside(clear.rect, known.rect)) {
        // Untouched pixels still hold these values.
        const std::uint32_t x0 = std::max(clear.rect.x, dirty_.x);
        const std::uint32_t y0 = std::max(clear.rect.y, dirty_.y);
        const std::uint32_t x1 = std::min(clear.rect.x + clear.rect.width, dirty_.x + dirty_.width);
        const std::uint32_t y1 = std::min(clear.rect.y + clear.rect.height, dirty_.y + dirty_.height);
        const bool all = inside(dirty_, clear.rect);
        clear.rect = x1 > x0 && y1 > y0 ? Rect{x0, y0, x1 - x0, y1 - y0} : Rect{};
        if (all) dirty_ = {};
    } else {
        applied_clear_ = clear;
        applied_clear_valid_ = clear.update_color && clear.update_alpha && clear.update_depth;
        dirty_ = {};
    }
    for (std::uint32_t y = 0u; y < clear.rect.height; ++y) {
        const std::size_t start = static_cast<std::size_t>(clear.rect.y + y) * width_ +
                                  clear.rect.x;
        std::uint8_t* pixel = rgba8_ + start * 4u;
        if (clear.update_color && clear.update_alpha) {
            std::uint32_t color = 0u;
            std::memcpy(&color, clear.rgba.data(), 4u);
            for (std::uint32_t x = 0u; x < clear.rect.width; ++x)
                std::memcpy(pixel + x * 4u, &color, 4u);
        } else for (std::uint32_t x = 0u; x < clear.rect.width; ++x, pixel += 4u) {
            if (clear.update_color)
                std::copy_n(clear.rgba.data(), 3u, pixel);
            if (clear.update_alpha)
                pixel[3] = clear.rgba[3];
        }
        if (clear.update_depth)
            std::fill_n(depth_ + start, clear.rect.width, clear.depth);
    }
}

GxRgbaFrameView GxEfbSurface::display_view() const noexcept
{
    if (!initialized_ || display_rect_.width == 0u || display_rect_.height == 0u)
        return frame_view();
    if (display_half_)
        return {half_rgba8_, kHalfWidth, kHalfHeight, kHalfWidth * 4u};
    const std::size_t stride = static_cast<std::size_t>(width_) * 4u;
    return {rgba8_ + display_rect_.y * stride + display_rect_.x * 4u,
            display_rect_.width, display_rect_.height, stride};
}

GxRgbaFrameView GxEfbSurface::frame_view() const noexcept
{
    if (!initialized_)
        return {};
    return {rgba8_, width_, height_, static_cast<std::size_t>(width_) * 4u};
}

} // namespace double_rock::gx
