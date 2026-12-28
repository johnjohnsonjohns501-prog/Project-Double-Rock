#include "double_rock/gx_pass.hpp"

#include "double_rock/gx_texture.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

namespace double_rock::gx {
namespace {

constexpr std::int32_t kEfbWidth = 640, kEfbHeight = 528;
constexpr std::uint16_t kNoSlot = 0xFFFFu;
constexpr float kFarDepth = 16777215.0f;
// As in the software renderer: a pixel centre on the edge of a texel.
constexpr float kNearestBias = 1.0f / 64.0f;

constexpr std::uint32_t Pack(std::uint32_t r, std::uint32_t g, std::uint32_t b,
                             std::uint32_t a) noexcept
{
    return r << 24u | g << 16u | b << 8u | a;
}

// Where pixel (x, y) of an 8x8 tile is stored.
constexpr std::uint32_t Curve(std::uint32_t x, std::uint32_t y) noexcept
{
    return (x & 1u) | (y & 1u) << 1u | (x & 2u) << 1u | (y & 2u) << 2u |
           (x & 4u) << 2u | (y & 4u) << 3u;
}

std::uint32_t PowerOfTwo(std::uint32_t value) noexcept
{
    std::uint32_t size = 8u;
    while (size < value) size <<= 1u;
    return size;
}

bool Near(float a, float b) noexcept { return std::fabs(a - b) < 1.0e-3f; }

std::int32_t CeilToInt(float value) noexcept
{
    const auto whole = static_cast<std::int32_t>(value);
    return static_cast<float>(whole) < value ? whole + 1 : whole;
}

std::int32_t FloorToInt(float value) noexcept
{
    const auto whole = static_cast<std::int32_t>(value);
    return static_cast<float>(whole) > value ? whole - 1 : whole;
}

} // namespace

bool GxPassRecorder::Initialize(GxPassBackend* backend, const GxBpState* state,
                                void* memory_context, MemoryRead read,
                                MemoryWrite write) noexcept
{
    backend_ = backend;
    state_ = state;
    memory_context_ = memory_context;
    read_ = read;
    write_ = write;
    if (!quads_) quads_.reset(new (std::nothrow) GxPassQuad[kMaxQuads]);
    if (!batches_) batches_.reset(new (std::nothrow) GxPassBatch[kMaxBatches]);
    if (!slots_) slots_.reset(new (std::nothrow) Slot[GxPassBackend::kAtlasTiles]);
    buckets_.fill(kNoSlot);
    clear_ = {0u, 0u, 0u, 255u};
    drawing_ = backend_ != nullptr && state_ != nullptr && read_ != nullptr && quads_ &&
               batches_ && slots_;
    return drawing_;
}

void GxPassRecorder::SetDrawing(bool drawing) noexcept
{
    drawing_ = drawing;
    quad_count_ = batch_count_ = depth_count_ = 0u;
    pass_quads_ = 0u;
    needs_depth_ = false;
    left_ = top_ = right_ = bottom_ = 0;
}

void GxPassRecorder::Forget() noexcept
{
    for (Texture& texture : textures_) texture = Texture{};
    if (slots_)
        for (std::uint32_t i = 0u; i < GxPassBackend::kAtlasTiles; ++i) slots_[i] = Slot{};
    buckets_.fill(kNoSlot);
    next_slot_ = 0u;
    palette_valid_ = judged_valid_ = false;
    spill_ = {};
    shown_ = Shown::Nothing;
    refused_ = 0u;
    visible_ = 0u;
    ++epoch_;
    SetDrawing(drawing_);
}

void GxPassRecorder::Refuse(std::uint32_t line) noexcept
{
    if (refused_ == 0u) ++stats_.refused;
    stats_.refused_why = line;
    if (!keep_going_) refused_ = line;
}

bool GxPassRecorder::CheckState() noexcept
{
    const auto& r = state_->registers();
    const std::array<std::uint32_t, 10> now{r[0x00u], r[0x20u], r[0x21u], r[0x28u], r[0x40u],
                                            r[0x41u], r[0x59u], r[0xC0u], r[0xC1u], r[0xF3u]};
    if (judged_valid_ && now == judged_) return judged_ok_;
    judged_ = now;
    judged_valid_ = true;
    judged_ok_ = false;
    if (!state_->initialized() || state_->tev_stage_count() != 1u ||
        state_->indirect_stage_count() != 0u)
        return false;
    const GxBpState::TevStage& stage = state_->tev_stage(0u);
    if (!stage.texture_enabled || stage.texture_coordinate != 0u ||
        stage.raster_swap_table != 0u || stage.texture_swap_table != 0u)
        return false;
    // The two ways the games combine a texel and a colour.
    if (now[7] == 0x08FFF8u && now[8] == 0x08FFC0u) {
        shade_ = GxPassShade::Plain;
    } else if (now[7] == 0x08F8AFu && now[8] == 0x08F2F0u && stage.raster_channel == 0u) {
        shade_ = GxPassShade::Modulate;
    } else {
        return false;
    }
    const GxRasterState raster = state_->raster_state();
    if (raster.logic_op_enabled || !raster.color_update || !raster.alpha_update ||
        raster.blend_subtract || raster.cull_all_faces)
        return false;
    // Blending by the source's alpha or not at all; depth less or equal.
    if (raster.alpha_blend && ((now[5] >> 5u) & 0x3Fu) != 0x25u) return false;
    if ((now[4] & 0x1Fu) != 0x17u) return false;
    // Alpha compare: both sides always true, joined by and/or.
    if ((now[9] >> 16u & 0x3Fu) != 0x3Fu || (now[9] >> 22u & 3u) > 1u) return false;
    blend_ = raster.alpha_blend;
    scissor_ = state_->scissor();
    judged_ok_ = true;
    return true;
}

void GxPassRecorder::SubmitQuad(const GxVertex (&vertices)[4]) noexcept
{
    if (refused_ != 0u) return;
    if (!CheckState()) return Refuse(__LINE__);
    const auto& p = vertices;
    for (std::size_t i = 0u; i < 4u; ++i)
        if (!p[i].has_screen_position || !p[i].has_clip_position ||
            p[i].screen_position[2] != p[0].screen_position[2] ||
            p[i].clip_position[3] != p[0].clip_position[3] ||
            p[i].color_mask != p[0].color_mask ||
            (shade_ == GxPassShade::Modulate && p[i].colors[0] != p[0].colors[0]))
            return Refuse(__LINE__);
    const auto same = [&](std::size_t a, std::size_t b, std::size_t axis) {
        return p[a].screen_position[axis] == p[b].screen_position[axis] &&
               std::fabs(p[a].texcoords[0][axis] - p[b].texcoords[0][axis]) < 1.0e-6f;
    };
    if (!(same(0u, 1u, 0u) && same(1u, 2u, 1u) && same(2u, 3u, 0u) && same(3u, 0u, 1u)) &&
        !(same(0u, 1u, 1u) && same(1u, 2u, 0u) && same(2u, 3u, 1u) && same(3u, 0u, 0u)))
        return Refuse(__LINE__);
    const float area = (p[2].screen_position[0] - p[0].screen_position[0]) *
                           (p[1].screen_position[1] - p[0].screen_position[1]) -
                       (p[2].screen_position[1] - p[0].screen_position[1]) *
                           (p[1].screen_position[0] - p[0].screen_position[0]);
    const std::uint32_t cull = state_->cull_mode();
    if ((cull == 1u && area >= 0.0f) || (cull == 2u && area < 0.0f)) return;
    const auto corner = [&](std::size_t i) {
        return Corner{p[i].screen_position[0] - static_cast<float>(scissor_.offset_x),
                      p[i].screen_position[1] - static_cast<float>(scissor_.offset_y),
                      p[i].texcoords[0][0], p[i].texcoords[0][1]};
    };
    Submit(corner(0u), corner(2u), p[0].screen_position[2],
           (p[0].color_mask & 1u) != 0u ? p[0].colors[0]
                                        : std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f},
           false);
}

// Depth: remember each value once, and whether it can matter.
bool GxPassRecorder::NoteDepth(float z) noexcept
{
    std::size_t rank = 0u;
    while (rank < depth_count_ && depths_[rank] != z) ++rank;
    if (rank == depth_count_) {
        if (depth_count_ == kMaxDepths || z > kFarDepth) return false;
        for (std::size_t i = 0u; i < depth_count_; ++i)
            needs_depth_ = needs_depth_ || z > depths_[i];
        depths_[depth_count_++] = z;
    } else {
        for (std::size_t i = 0u; i < depth_count_ && !needs_depth_; ++i)
            needs_depth_ = z > depths_[i];
    }
    return true;
}

std::size_t GxPassRecorder::SubmitTiles(const std::uint8_t* rectangles, std::size_t count,
                                        const GxTileView& view) noexcept
{
    if (refused_ != 0u || !drawing_ || !CheckState()) return 0u;
    const GxBpState::TextureUnit& unit = state_->texture_unit(state_->tev_stage(0u).texture_map);
    if (unit.format != GxTextureFormat::C4 || !unit.format_supported || unit.width == 0u ||
        unit.height == 0u || ((unit.width | unit.height) & 7u) != 0u ||
        unit.mipmap_filter != 0u || unit.wrap_s_raw > 2u || unit.wrap_t_raw > 2u ||
        unit.mag_filter == GxFilterMode::Bilinear || unit.min_filter == GxFilterMode::Bilinear)
        return 0u;
    std::int32_t area[4] = {0, 0, kEfbWidth, kEfbHeight};
    if (scissor_.enabled) {
        area[0] = std::max(area[0], scissor_.left);
        area[1] = std::max(area[1], scissor_.top);
        area[2] = std::min(area[2], scissor_.right + 1);
        area[3] = std::min(area[3], scissor_.bottom + 1);
    }
    const auto columns = static_cast<std::int32_t>(unit.width / 8u);
    const auto rows = static_cast<std::int32_t>(unit.height / 8u);
    const float across = view.texture_scale * static_cast<float>(unit.width);
    const float down = view.texture_scale * static_cast<float>(unit.height);
    const float offset_x = static_cast<float>(scissor_.offset_x);
    const float offset_y = static_cast<float>(scissor_.offset_y);
    const float z = view.Z();
    // Which tile eight texels from `from` to `to` are, and whether backwards.
    const auto tile_of = [](float from, float to, std::int32_t tiles, std::uint8_t wrap,
                            bool& back) -> std::int32_t {
        back = to < from;
        const float low = back ? to : from;
        if ((back ? from - to : to - from) != 8.0f || !(std::fabs(low) < 65536.0f)) return -1;
        const auto texel = static_cast<std::int32_t>(low);
        if (static_cast<float>(texel) != low || (texel & 7) != 0) return -1;
        std::int32_t tile = texel / 8;
        if (wrap == 0u) return tile >= 0 && tile < tiles ? tile : -1;
        const std::int32_t period = wrap == 2u ? tiles * 2 : tiles;
        tile %= period;
        if (tile < 0) tile += period;
        if (tile >= tiles) {
            tile = period - 1 - tile;
            back = !back;
        }
        return tile;
    };
    std::size_t taken = 0u;
    for (; taken < count; ++taken, rectangles += 32) {
        std::int16_t v[16];
        for (std::size_t i = 0u; i < 16u; ++i)
            v[i] = static_cast<std::int16_t>(rectangles[i * 2u] << 8u | rectangles[i * 2u + 1u]);
        // Corners in the order left low, left, right, right low.
        if (v[4] != v[0] || v[12] != v[8] || v[9] != v[5] || v[13] != v[1] || v[6] != v[2] ||
            v[14] != v[10] || v[11] != v[7] || v[15] != v[3])
            break;
        const float left = view.X(v[0]) - offset_x, right = view.X(v[8]) - offset_x;
        const float top = view.Y(v[5]) - offset_y, bottom = view.Y(v[1]) - offset_y;
        if (right - left != 8.0f || bottom - top != 8.0f ||
            !(left >= 0.0f && left < 1024.0f && top >= 0.0f && top < 1024.0f))
            break;
        const auto x = static_cast<std::int32_t>(left), y = static_cast<std::int32_t>(top);
        if (static_cast<float>(x) != left || static_cast<float>(y) != top || x < area[0] ||
            y < area[1] || x + 8 > area[2] || y + 8 > area[3])
            break;
        bool back = false, up = false;
        const std::int32_t column = tile_of(static_cast<float>(v[2]) * across,
                                            static_cast<float>(v[10]) * across, columns,
                                            unit.wrap_s_raw, back);
        const std::int32_t row = tile_of(static_cast<float>(v[7]) * down,
                                         static_cast<float>(v[3]) * down, rows,
                                         unit.wrap_t_raw, up);
        if (column < 0 || row < 0) break;
        if (taken == 0u) {
            // Seen from the front? As in SubmitQuad, for corners in this order.
            const std::uint32_t cull = state_->cull_mode();
            if (cull == 1u || cull == 2u) {
                const float seen = (right - left) * (top - bottom);
                if ((cull == 1u && seen >= 0.0f) || (cull == 2u && seen < 0.0f)) return 0u;
            }
            if (!LoadPalette(unit) || !NoteDepth(z)) return 0u;
        }
        const std::int32_t tile = FindTile(
            unit.image_address + static_cast<std::uint32_t>(row * columns + column) * 32u);
        if (tile < 0) break;
        if (right_ == 0) {
            left_ = x, top_ = y, right_ = x + 8, bottom_ = y + 8;
        } else {
            left_ = std::min(left_, x);
            top_ = std::min(top_, y);
            right_ = std::max(right_, x + 8);
            bottom_ = std::max(bottom_, y + 8);
        }
        constexpr std::uint32_t kAcross = GxPassBackend::kAtlasWidth / 8u;
        constexpr float kX = 1.0f / GxPassBackend::kAtlasWidth;
        constexpr float kY = 1.0f / GxPassBackend::kAtlasHeight;
        const float at_x = static_cast<float>(static_cast<std::uint32_t>(tile) % kAcross * 8u);
        const float at_y = static_cast<float>(static_cast<std::uint32_t>(tile) / kAcross * 8u);
        GxPassQuad quad{};
        quad.z = z;
        quad.color = 0xFFFFFFFFu;
        quad.x0 = static_cast<std::int16_t>(x), quad.x1 = static_cast<std::int16_t>(x + 8);
        quad.y0 = static_cast<std::int16_t>(y), quad.y1 = static_cast<std::int16_t>(y + 8);
        quad.u0 = (at_x + (back ? 8.0f : 0.0f)) * kX;
        quad.u1 = (at_x + (back ? 0.0f : 8.0f)) * kX;
        quad.v0 = 1.0f - (at_y + (up ? 8.0f : 0.0f)) * kY;
        quad.v1 = 1.0f - (at_y + (up ? 0.0f : 8.0f)) * kY;
        AddQuad(quad, 0u, 0u, shade_, false);
        if (refused_ != 0u) return taken + 1u;
    }
    return taken;
}

void GxPassRecorder::SubmitTriangle(const GxTriangle& triangle) noexcept
{
    if (refused_ != 0u) return;
    const std::uint8_t primitive = triangle.source_primitive & 0xF8u;
    if ((primitive != 0xA8u && primitive != 0xB0u) || !CheckState()) return Refuse(__LINE__);
    const GxVertex& a = triangle.vertices[0];
    const GxVertex& b = triangle.vertices[1];
    if (!a.has_screen_position || !b.has_screen_position || !a.has_clip_position ||
        !b.has_clip_position || a.clip_position[3] != b.clip_position[3] ||
        a.screen_position[2] != b.screen_position[2] ||
        a.screen_position[1] != b.screen_position[1] || a.color_mask != b.color_mask ||
        (shade_ == GxPassShade::Modulate && a.colors[0] != b.colors[0]))
        return Refuse(__LINE__);
    if (a.screen_position[0] == b.screen_position[0]) return;
    // The same edges as in GxEfbSurface::SubmitLine.
    const float width = static_cast<float>(state_->registers()[0x22u] & 0xFFu) / 6.0f;
    if (width <= 0.0f) return;
    constexpr float kSampleShift = 1.0f / 12.0f;
    const float y = a.screen_position[1] - static_cast<float>(scissor_.offset_y);
    const float offset = static_cast<float>(scissor_.offset_x);
    const Corner first{a.screen_position[0] - offset, y - width * 0.5f - kSampleShift,
                       a.texcoords[0][0], a.texcoords[0][1]};
    const Corner last{b.screen_position[0] - offset, y + width * 0.5f - kSampleShift,
                      b.texcoords[0][0], b.texcoords[0][1]};
    Submit(first, last, a.screen_position[2],
           (a.color_mask & 1u) != 0u ? a.colors[0]
                                     : std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f},
           true);
}

void GxPassRecorder::Submit(const Corner& a, const Corner& c, float z,
                            const std::array<float, 4>& color, bool constant_v) noexcept
{
    if (!(std::fabs(a.x) < 1.0e5f && std::fabs(a.y) < 1.0e5f && std::fabs(c.x) < 1.0e5f &&
          std::fabs(c.y) < 1.0e5f && std::fabs(a.u) < 1.0e4f && std::fabs(a.v) < 1.0e4f &&
          std::fabs(c.u) < 1.0e4f && std::fabs(c.v) < 1.0e4f))
        return Refuse(__LINE__);
    const bool flip_x = c.x < a.x, flip_y = c.y < a.y;
    const float left = flip_x ? c.x : a.x, right = flip_x ? a.x : c.x;
    const float top = flip_y ? c.y : a.y, bottom = flip_y ? a.y : c.y;
    // Pixels whose centre is inside.
    std::int32_t x0 = CeilToInt(left - 0.5f), x1 = CeilToInt(right - 0.5f);
    std::int32_t y0 = CeilToInt(top - 0.5f), y1 = CeilToInt(bottom - 0.5f);
    x0 = std::max(x0, std::int32_t{0});
    y0 = std::max(y0, std::int32_t{0});
    x1 = std::min(x1, kEfbWidth);
    y1 = std::min(y1, kEfbHeight);
    if (scissor_.enabled) {
        x0 = std::max(x0, scissor_.left);
        y0 = std::max(y0, scissor_.top);
        x1 = std::min(x1, scissor_.right + 1);
        y1 = std::min(y1, scissor_.bottom + 1);
    }
    if (x1 <= x0 || y1 <= y0) return;

    const GxBpState::TextureUnit& unit = state_->texture_unit(state_->tev_stage(0u).texture_map);
    if (unit.width == 0u || unit.height == 0u || !unit.format_supported)
        return Refuse(__LINE__);
    const float width = unit.width, height = unit.height;
    const float u_left = (flip_x ? c.u : a.u) * width, u_right = (flip_x ? a.u : c.u) * width;
    const float du = (u_right - u_left) / (right - left);
    const float u = u_left + (static_cast<float>(x0) + 0.5f - left) * du;
    float v, dv = 0.0f;
    if (constant_v) {
        // A line's t runs from one row of texels to the next, so all of its
        // pixels show one row.
        const float half = 0.25f * (c.v - a.v) / std::fabs(c.x - a.x);
        const float row = std::floor((a.v + half) * height);
        if (row != std::floor((c.v - half) * height)) return Refuse(__LINE__);
        v = row + 0.5f;
    } else {
        const float v_top = (flip_y ? c.v : a.v) * height;
        dv = ((flip_y ? a.v : c.v) * height - v_top) / (bottom - top);
        v = v_top + (static_cast<float>(y0) + 0.5f - top) * dv;
    }

    if (!NoteDepth(z)) return Refuse(__LINE__);
    if (right_ == 0) {
        left_ = x0, top_ = y0, right_ = x1, bottom_ = y1;
    } else {
        left_ = std::min(left_, x0);
        top_ = std::min(top_, y0);
        right_ = std::max(right_, x1);
        bottom_ = std::max(bottom_, y1);
    }

    const auto byte = [](float value) {
        return static_cast<std::uint32_t>(std::min(std::max(value, 0.0f), 1.0f) * 255.0f + 0.5f);
    };
    GxPassQuad quad{};
    quad.z = z;
    quad.x0 = static_cast<std::int16_t>(x0), quad.x1 = static_cast<std::int16_t>(x1);
    quad.y0 = static_cast<std::int16_t>(y0), quad.y1 = static_cast<std::int16_t>(y1);
    quad.color = shade_ == GxPassShade::Modulate
        ? byte(color[0]) | byte(color[1]) << 8u | byte(color[2]) << 16u | byte(color[3]) << 24u
        : 0xFFFFFFFFu;

    if (!drawing_) { // only judging, see SetDrawing
        const std::uint32_t c = quad.color;
        if ((c >> 24u) >= 32u && (c & 0xE0E0E0u) != 0u) ++visible_;
        return;
    }
    if (unit.width == 1u && unit.height == 1u) {
        // A colour in the shape of a texture.
        std::array<std::uint8_t, 64> bytes{};
        std::array<std::uint8_t, 4> texel{};
        const GxTextureInfo info{1u, 1u, unit.format};
        std::size_t size = 0u;
        const bool indexed = unit.format == GxTextureFormat::C4 ||
                             unit.format == GxTextureFormat::C8 ||
                             unit.format == GxTextureFormat::C14X2;
        if (indexed || !GxTextureDecoder::EncodedSize(info, size) || size > bytes.size() ||
            !read_(memory_context_, unit.image_address, bytes.data(), size) ||
            GxTextureDecoder::Decode(info, bytes.data(), size, GxPaletteFormat::IA8, nullptr, 0u,
                                     texel.data(), texel.size()) != GxTextureStatus::Ok)
            return Refuse(__LINE__);
        std::uint32_t mixed = 0u;
        for (std::uint32_t i = 0u; i < 4u; ++i)
            mixed |= ((quad.color >> (i * 8u) & 0xFFu) * texel[i] + 127u) / 255u << (i * 8u);
        quad.color = mixed;
        return AddQuad(quad, GxPassBatch::kNoTexture, 0u, GxPassShade::Flat, false);
    }

    const bool linear = unit.mag_filter == GxFilterMode::Bilinear ||
                        unit.min_filter == GxFilterMode::Bilinear;
    if (unit.format == GxTextureFormat::C4) {
        // Sixteen colours of a palette: made of 8x8 tiles, kept in colour.
        const bool plain = Near(std::fabs(du), 1.0f) &&
                           (dv == 0.0f || Near(std::fabs(dv), 1.0f)) && !linear;
        if (!plain || unit.mipmap_filter != 0u) return Refuse(__LINE__);
        if (!LoadPalette(unit)) return Refuse(__LINE__);
        std::array<Run, 88> across, down;
        std::size_t columns = 0u, rows = 0u;
        if (!Split(x0, x1, u, du < 0.0f ? -1.0f : 1.0f, unit.width, unit.wrap_s_raw,
                   across.data(), columns) ||
            !Split(y0, y1, v, dv == 0.0f ? 0.0f : dv < 0.0f ? -1.0f : 1.0f, unit.height,
                   unit.wrap_t_raw, down.data(), rows))
            return Refuse(__LINE__);
        const std::uint32_t tiles_across = (unit.width + 7u) / 8u;
        for (std::size_t row = 0u; row < rows; ++row)
            for (std::size_t column = 0u; column < columns; ++column) {
                const std::int32_t tile = FindTile(
                    unit.image_address +
                    (down[row].tile * tiles_across + across[column].tile) * 32u);
                if (tile < 0) return Refuse(__LINE__);
                constexpr std::uint32_t kAcross = GxPassBackend::kAtlasWidth / 8u;
                const float x = static_cast<float>(static_cast<std::uint32_t>(tile) % kAcross * 8u);
                const float y = static_cast<float>(static_cast<std::uint32_t>(tile) / kAcross * 8u);
                constexpr float kX = 1.0f / GxPassBackend::kAtlasWidth;
                constexpr float kY = 1.0f / GxPassBackend::kAtlasHeight;
                quad.x0 = static_cast<std::int16_t>(across[column].at);
                quad.x1 = static_cast<std::int16_t>(across[column].at + across[column].length);
                quad.y0 = static_cast<std::int16_t>(down[row].at);
                quad.y1 = static_cast<std::int16_t>(down[row].at + down[row].length);
                quad.u0 = (x + across[column].from) * kX;
                quad.u1 = (x + across[column].to) * kX;
                quad.v0 = 1.0f - (y + down[row].from) * kY;
                quad.v1 = 1.0f - (y + down[row].to) * kY;
                AddQuad(quad, 0u, 0u, shade_, false);
            }
        return;
    }

    const std::int32_t id = FindTexture(unit);
    if (id < 0) return Refuse(__LINE__);
    const Texture& texture = textures_[static_cast<std::size_t>(id)];
    const float columns = static_cast<float>(x1 - x0), rows = static_cast<float>(y1 - y0);
    const float bias = linear ? 0.0f : kNearestBias;
    const float u0 = u - 0.5f * du + bias, u1 = u0 + columns * du;
    const float v0 = v - 0.5f * dv + bias, v1 = v0 + rows * dv;
    // Positions beyond the edge need the chip's own repeat, which knows only
    // the stored size.
    const auto inside = [](float from, float to, float size) {
        return std::min(from, to) >= -0.01f && std::max(from, to) <= size + 0.02f;
    };
    if ((!inside(u0, u1, width) &&
         (texture.stored_width != unit.width || unit.wrap_s_raw > 2u)) ||
        (!inside(v0, v1, height) &&
         (texture.stored_height != unit.height || unit.wrap_t_raw > 2u)))
        return Refuse(__LINE__);
    const float across = 1.0f / static_cast<float>(texture.stored_width);
    const float down = 1.0f / static_cast<float>(texture.stored_height);
    quad.u0 = u0 * across, quad.u1 = u1 * across;
    quad.v0 = 1.0f - v0 * down, quad.v1 = 1.0f - v1 * down;
    // Rows are stored first to last, which the chip counts from the far end:
    // repeating is the same either way.
    AddQuad(quad, static_cast<std::uint8_t>(id),
            static_cast<std::uint8_t>(unit.wrap_s_raw | unit.wrap_t_raw << 2u |
                                      (linear ? 16u : 0u)),
            shade_, texture.kind == Texture::Kind::Target &&
                        texture.format == GxTextureFormat::RGB565);
}

// Splits pixels [from, to) wherever they enter another 8-texel tile. `start` is
// the texel position of the first pixel's centre.
bool GxPassRecorder::Split(std::int32_t from, std::int32_t to, float start, float step,
                           std::uint32_t size, std::uint8_t wrap, Run* runs,
                           std::size_t& count) noexcept
{
    count = 0u;
    std::int32_t texel = FloorToInt(start + kNearestBias);
    const auto length = static_cast<std::int32_t>(size);
    const std::int32_t direction = step == 0.0f ? 0 : step < 0.0f ? -1 : 1;
    for (std::int32_t at = from; at < to;) {
        std::int32_t t = texel, way = direction;
        std::int32_t room = to - at; // pixels before the texture repeats
        if (wrap == 0u) {
            if (t < 0 || t >= length) {
                // The edge texel, for as long as it lasts.
                const std::int32_t edge = t < 0 ? 0 : length - 1;
                if (way != 0 && (t < 0) == (way > 0)) room = std::min(room, t < 0 ? -t : t - length + 1);
                t = edge;
                way = 0;
            }
        } else {
            const std::int32_t period = wrap == 2u ? length * 2 : length;
            t %= period;
            if (t < 0) t += period;
            if (t >= length) {
                t = period - 1 - t;
                way = -way;
            }
        }
        const std::int32_t inside = t & 7;
        if (way > 0) room = std::min({room, 8 - inside, length - t});
        else if (way < 0) room = std::min(room, inside + 1);
        if (count == 88u) return false;
        Run& run = runs[count++];
        run.at = at;
        run.length = room;
        run.tile = static_cast<std::uint32_t>(t) / 8u;
        run.from = static_cast<float>(inside) + (way == 0 ? 0.5f : way < 0 ? 1.0f : 0.0f);
        run.to = run.from + static_cast<float>(way * room);
        at += room;
        texel += direction * room;
    }
    return true;
}

bool GxPassRecorder::LoadPalette(const GxBpState::TextureUnit& unit) noexcept
{
    GxTlutLoad load{};
    if (!unit.tlut_format_supported || !state_->FindTlutLoad(unit.tlut_tmem_offset, load) ||
        load.entry_count < 16u)
        return false;
    std::uint32_t words[8];
    if (!read_(memory_context_, load.source_address, words, sizeof(words))) return false;
    const auto format = static_cast<std::uint8_t>(unit.tlut_format);
    if (palette_valid_ && palette_tlut_raw_ == format &&
        std::memcmp(words, palette_words_, sizeof(words)) == 0)
        return true;
    std::memcpy(palette_words_, words, sizeof(words));
    palette_tlut_raw_ = format;
    palette_valid_ = true;
    std::uint32_t hash = format;
    for (const std::uint32_t word : words) hash = (hash ^ word) * 0x01000193u, hash ^= hash >> 15u;
    Palette* entry = nullptr;
    for (std::uint32_t i = 0u; i < 4u && entry == nullptr; ++i) {
        Palette& candidate = palettes_[(hash + i) & (palettes_.size() - 1u)];
        if (candidate.serial != 0u && candidate.format == format &&
            std::memcmp(candidate.words, words, sizeof(words)) == 0)
            entry = &candidate;
    }
    if (entry == nullptr) {
        // A palette's number is never given out twice, so nothing made with a
        // forgotten one can be mistaken for the new.
        entry = &palettes_[(hash + (palette_count_++ & 3u)) & (palettes_.size() - 1u)];
        std::memcpy(entry->words, words, sizeof(words));
        entry->format = format;
        entry->serial = ++palette_count_ * 4u + 1u;
    }
    palette_serial_ = entry->serial;
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(palette_words_);
    for (std::size_t i = 0u; i < 16u; ++i) {
        std::uint8_t c[4];
        if (!GxTextureDecoder::DecodePaletteEntry(bytes + i * 2u, unit.tlut_format, c)) {
            palette_valid_ = false;
            return false;
        }
        palette_colors_[i] = Pack(c[0], c[1], c[2], c[3]);
        palette_visible_ = (i != 0u && palette_visible_) ||
                           (c[3] >= 32u && std::max({c[0], c[1], c[2]}) >= 32u);
    }
    return true;
}

std::int32_t GxPassRecorder::FindTile(std::uint32_t address) noexcept
{
    const std::uint32_t bucket =
        ((address >> 5u) * 0x9E3779B1u ^ palette_serial_ * 0x85EBCA6Bu) >> 19u;
    std::uint16_t found = buckets_[bucket];
    while (found != kNoSlot && (slots_[found].address != address ||
                                slots_[found].palette != palette_serial_))
        found = slots_[found].next;
    std::uint32_t source[8];
    if (found != kNoSlot && slots_[found].checked == epoch_) {
        slots_[found].used = frame_;
        return found;
    }
    if (!read_(memory_context_, address, source, sizeof(source))) return -1;
    if (found != kNoSlot && std::memcmp(source, slots_[found].source, sizeof(source)) == 0) {
        slots_[found].checked = epoch_;
        slots_[found].used = frame_;
        return found;
    }

    const auto unlink = [this](std::uint16_t index) {
        std::uint16_t* link = &buckets_[slots_[index].bucket];
        while (*link != index) link = &slots_[*link].next;
        *link = slots_[index].next;
        slots_[index].filled = false;
    };
    if (found != kNoSlot) unlink(found); // the picture data was replaced
    // The next tile that neither this picture nor the ones before it use: the
    // chip may still be drawing those.
    std::uint32_t tries = 0u;
    while (slots_[next_slot_].used + 3u > frame_ && slots_[next_slot_].used != 0u) {
        next_slot_ = (next_slot_ + 1u) % GxPassBackend::kAtlasTiles;
        if (++tries == GxPassBackend::kAtlasTiles) return -1;
    }
    const std::uint32_t index = next_slot_;
    next_slot_ = (next_slot_ + 1u) % GxPassBackend::kAtlasTiles;
    Slot& slot = slots_[index];
    if (slot.filled) unlink(static_cast<std::uint16_t>(index));
    slot.address = address;
    slot.palette = palette_serial_;
    slot.used = frame_;
    slot.checked = epoch_;
    std::memcpy(slot.source, source, sizeof(source));
    slot.bucket = static_cast<std::uint16_t>(bucket);
    slot.next = buckets_[bucket];
    slot.filled = true;
    buckets_[bucket] = static_cast<std::uint16_t>(index);

    std::uint32_t* const out = backend_->AtlasTile(index);
    const auto* in = reinterpret_cast<const std::uint8_t*>(source);
    for (std::uint32_t y = 0u; y < 8u; ++y) {
        const std::uint32_t row = Curve(0u, y);
        for (std::uint32_t x = 0u; x < 8u; x += 2u) {
            const std::uint8_t pair = *in++;
            const std::uint32_t at = row + Curve(x, 0u);
            out[at] = palette_colors_[pair >> 4u];
            out[at + 1u] = palette_colors_[pair & 15u];
        }
    }
    backend_->AtlasChanged(index);
    ++stats_.tiles_made;
    return static_cast<std::int32_t>(index);
}

std::int32_t GxPassRecorder::FreeTexture() noexcept
{
    std::size_t best = 0u;
    for (std::size_t i = 1u; i < textures_.size(); ++i) {
        if (textures_[i].kind == Texture::Kind::None) return static_cast<std::int32_t>(i);
        if (best == 0u || textures_[i].used < textures_[best].used) best = i;
    }
    if (textures_[best].used == frame_) return -1;
    Forget(best);
    return static_cast<std::int32_t>(best);
}

// It may still be shown, but the game is to draw it again: see kGxSheetOutdated.
void GxPassRecorder::Outdate(Texture& texture) noexcept
{
    ++epoch_;
    if (write_ == nullptr || !TargetIntact(texture)) return;
    (void)write_(memory_context_, texture.address + 32u, kGxSheetOutdated, sizeof(kGxSheetOutdated));
}

void GxPassRecorder::Forget(std::size_t index) noexcept
{
    Texture& texture = textures_[index];
    if (texture.kind == Texture::Kind::Target) Outdate(texture);
    backend_->Drop(static_cast<std::uint8_t>(index));
    texture = Texture{};
}

bool GxPassRecorder::TargetIntact(Texture& texture) noexcept
{
    // Only the chip has this picture. If the game put something else in its
    // place, the mark left there is gone.
    if (texture.checked == epoch_) return true;
    std::uint32_t mark[8]{};
    const std::uint32_t middle = texture.address + (texture.height / 8u) * texture.stride;
    for (const std::uint32_t address : {texture.address, middle}) {
        if (!read_(memory_context_, address, mark, sizeof(mark))) return false;
        for (std::uint32_t i = 0u; i < 8u; ++i)
            if (mark[i] != texture.mark + i) return false;
    }
    texture.checked = epoch_;
    return true;
}

std::int32_t GxPassRecorder::FindTexture(const GxBpState::TextureUnit& unit) noexcept
{
    const bool indexed = unit.format == GxTextureFormat::C8 ||
                         unit.format == GxTextureFormat::C14X2;
    std::uint32_t palette = 0u;
    if (indexed) return -1;
    for (std::size_t i = 1u; i < textures_.size(); ++i) {
        Texture& texture = textures_[i];
        if (texture.kind == Texture::Kind::None || texture.address != unit.image_address ||
            texture.width != unit.width || texture.height != unit.height ||
            texture.format != unit.format || texture.palette != palette)
            continue;
        if (texture.kind == Texture::Kind::Target) {
            if (!TargetIntact(texture)) continue;
        } else if (!FillImage(texture, static_cast<std::uint8_t>(i), unit)) {
            return -1;
        }
        texture.used = frame_;
        return static_cast<std::int32_t>(i);
    }
    const std::int32_t id = FreeTexture();
    if (id < 0) return -1;
    Texture& texture = textures_[static_cast<std::size_t>(id)];
    texture.address = unit.image_address;
    texture.width = unit.width;
    texture.height = unit.height;
    texture.format = unit.format;
    texture.palette = palette;
    texture.stored_width = PowerOfTwo(unit.width);
    texture.stored_height = PowerOfTwo(unit.height);
    if (texture.stored_width > 1024u || texture.stored_height > 1024u) return -1;
    // Full-screen images are large. Make room by forgetting those not in use.
    while (!FillImage(texture, static_cast<std::uint8_t>(id), unit)) {
        std::size_t oldest = 0u;
        for (std::size_t i = 1u; i < textures_.size(); ++i)
            if (textures_[i].kind == Texture::Kind::Image && textures_[i].used != frame_ &&
                (oldest == 0u || textures_[i].used < textures_[oldest].used))
                oldest = i;
        if (oldest == 0u) {
            backend_->Drop(static_cast<std::uint8_t>(id));
            texture = Texture{};
            return -1;
        }
        backend_->Drop(static_cast<std::uint8_t>(oldest));
        textures_[oldest] = Texture{};
    }
    texture.kind = Texture::Kind::Image;
    texture.used = frame_;
    return id;
}

bool GxPassRecorder::FillImage(Texture& texture, std::uint8_t id,
                               const GxBpState::TextureUnit& unit) noexcept
{
    const bool made = texture.kind == Texture::Kind::Image;
    if (made && texture.checked == epoch_) return true;
    const GxTextureInfo whole{unit.width, unit.height, unit.format};
    const std::uint32_t rows = unit.format == GxTextureFormat::I4 ||
                               unit.format == GxTextureFormat::CMPR ? 8u : 4u;
    const GxTextureInfo strip{unit.width, rows, unit.format};
    std::size_t bytes = 0u, strip_bytes = 0u;
    if (!GxTextureDecoder::EncodedSize(whole, bytes) ||
        !GxTextureDecoder::EncodedSize(strip, strip_bytes) || strip_bytes == 0u)
        return false;
    // Compared with what the image was made from, a piece at a time.
    if (texture.source_size != bytes) {
        texture.source.reset(new (std::nothrow) std::uint8_t[bytes]());
        texture.source_size = texture.source ? bytes : 0u;
        if (!texture.source) return false;
    }
    std::uint32_t* pixels = made ? backend_->CreateImage(id, 0u, 0u)
        : backend_->CreateImage(id, texture.stored_width, texture.stored_height);
    if (pixels == nullptr) return false;
    bool changed = false;
    alignas(4) std::array<std::uint8_t, 1024> piece;
    for (std::size_t at = 0u; at < bytes; at += strip_bytes) {
        const std::size_t length = std::min(strip_bytes, bytes - at);
        bool differs = !made;
        for (std::size_t i = 0u; i < length; i += piece.size()) {
            const std::size_t part = std::min(piece.size(), length - i);
            if (!read_(memory_context_,
                       unit.image_address + static_cast<std::uint32_t>(at + i), piece.data(),
                       part))
                return false;
            if (std::memcmp(piece.data(), texture.source.get() + at + i, part) == 0) continue;
            std::memcpy(texture.source.get() + at + i, piece.data(), part);
            differs = true;
        }
        if (!differs) continue;
        if (!changed && made) {
            if (texture.used == frame_ && quad_count_ != 0u) return false;
            backend_->Finish();
        }
        changed = true;
        if (GxTextureDecoder::Decode(strip, texture.source.get() + at, length,
                                     GxPaletteFormat::IA8, nullptr, 0u, row_.data(),
                                     row_.size()) != GxTextureStatus::Ok)
            return false;
        const std::uint32_t top = static_cast<std::uint32_t>(at / strip_bytes) * rows;
        for (std::uint32_t y = 0u; y < rows && top + y < unit.height; ++y) {
            const std::uint32_t line = top + y;
            std::uint32_t* const tiles = pixels + (line / 8u) * texture.stored_width * 8u +
                                         Curve(0u, line & 7u);
            const std::uint8_t* c = row_.data() + y * unit.width * 4u;
            for (std::uint32_t x = 0u; x < unit.width; ++x, c += 4)
                tiles[(x & ~7u) * 8u + Curve(x & 7u, 0u)] = Pack(c[0], c[1], c[2], c[3]);
        }
    }
    if (changed) {
        backend_->ImageChanged(id);
        ++stats_.images_made;
    }
    texture.checked = epoch_;
    return true;
}

void GxPassRecorder::AddQuad(const GxPassQuad& quad, std::uint8_t texture, std::uint8_t sampler,
                             GxPassShade shade, bool opaque) noexcept
{
    if (!drawing_) return;
    ++pass_quads_;
    stats_.most_quads = std::max(stats_.most_quads, pass_quads_);
    // Version 9.1: a full list used to refuse the picture. The software renderer took
    // over, a few pictures a second, for as long as the scene went on. A few
    // rectangles missing at the very top are nothing against that.
    if (quad_count_ == kMaxQuads) {
#ifdef DR_TEST_REFUSE
        return Refuse(__LINE__); // as it was
#endif
        ++stats_.left_out;
        return;
    }
    const std::uint32_t c = quad.color;
    if ((texture != 0u || palette_visible_) && (c >> 24u) >= 32u &&
        (c & 0xE0E0E0u) != 0u)
        ++visible_;
    GxPassBatch wanted{};
    wanted.shade = shade;
    wanted.opaque = opaque;
    wanted.blend = blend_;
    GxPassBatch* batch = batch_count_ == 0u ? nullptr : &batches_[batch_count_ - 1u];
    std::size_t place = 2u;
    if (batch != nullptr && *batch == wanted) {
        for (std::size_t i = 0u; i < (shade == GxPassShade::Plain ? 2u : 1u) && place == 2u; ++i) {
            if (batch->texture[i] == GxPassBatch::kNoTexture && shade != GxPassShade::Flat) {
                batch->texture[i] = texture;
                batch->sampler[i] = sampler;
            }
            if (batch->texture[i] == texture && batch->sampler[i] == sampler) place = i;
        }
    }
    if (place == 2u) {
        if (batch_count_ == kMaxBatches) {
            ++stats_.left_out;
            return;
        }
        batch = &batches_[batch_count_++];
        *batch = wanted;
        batch->first = static_cast<std::uint32_t>(quad_count_);
        batch->texture[0] = texture;
        batch->sampler[0] = sampler;
        place = 0u;
    }
    GxPassQuad& out = quads_[quad_count_++];
    out = quad;
    out.second = place == 1u;
    ++batch->count;
}

bool GxPassRecorder::OnBpRegister(std::uint8_t reg, std::uint32_t value) noexcept
{
    // The decoded state is only brought up to date by a draw, and a copy's own
    // registers follow the last one.
    copy_registers_[reg] = value & 0x00FFFFFFu;
    if (reg != 0x45u && reg != 0x52u && reg != 0x66u) return false;
    // From here on the game may have replaced what textures are made from.
    ++epoch_;
    if (reg == 0x52u) {
        const std::uint32_t command = copy_registers_[reg];
        if (refused_ == 0u && !Copy(command) && keep_going_) {
            // This pass cannot be had. The picture ends all the same.
            if ((command & (1u << 14u)) != 0u && shown_ == Shown::Nothing) shown_ = Shown::Drawn;
            if ((command & (1u << 11u)) != 0u) SetDrawing(drawing_);
        }
        // Version 7: a picture that cannot be drawn here is still a picture. When
        // the refusal came before its first copy to the display, no picture was
        // ever reported complete, so nobody took notice of the refusal: it
        // stayed, and with it the last picture, for good.
        if (refused_ != 0u && (command & (1u << 14u)) != 0u && shown_ == Shown::Nothing)
            shown_ = Shown::Drawn;
        // A refused pass ends here as well.
        if (refused_ != 0u && (command & (1u << 11u)) != 0u) SetDrawing(drawing_);
        return false;
    }
    if (reg != 0x45u || (value & 0xFFu) != 2u) return false;
    // Finished. The games clear with an empty copy to the display before they
    // draw a picture there, so that copy is shown only if nothing followed it.
    const bool shown = shown_ != Shown::Nothing;
    if (shown_ == Shown::Blank && refused_ == 0u && drawing_) {
        GxPass pass{};
        pass.width = 640u;
        pass.height = 480u;
        pass.clear = clear_;
        pass.to_display = true;
        if (!backend_->Draw(pass)) Refuse(__LINE__);
    }
    shown_ = Shown::Nothing;
    if (!shown) return false;
    ++stats_.pictures;
    ++frame_;
    return true;
}

float GxPassRecorder::Front() const noexcept
{
    float front = 0.0f;
    for (std::size_t i = 0u; i < depth_count_; ++i) front = i == 0u ? depths_[0] : std::min(front, depths_[i]);
    return front;
}

void GxPassRecorder::AddFlat(std::int32_t x0, std::int32_t y0, std::int32_t x1, std::int32_t y1,
                             std::uint32_t color, float z) noexcept
{
    GxPassQuad quad{};
    quad.x0 = static_cast<std::int16_t>(x0);
    quad.x1 = static_cast<std::int16_t>(x1);
    quad.y0 = static_cast<std::int16_t>(y0);
    quad.y1 = static_cast<std::int16_t>(y1);
    quad.color = color;
    quad.z = z;
    AddQuad(quad, GxPassBatch::kNoTexture, 0u, GxPassShade::Flat, true);
}

// Player 2's health and weapon energy, as the game draws player 1's: 28 lines, from the
// bottom, 8 of the game's pixels wide. Its own are at 8 and 16; these at 26 and 35.
void GxPassRecorder::DrawBars() noexcept
{
    const float front = Front();
    constexpr std::uint32_t kDark = 0xFF000000u;
    constexpr std::int32_t kTop = (16 + 8) * 2, kBottom = kTop + 28 * 4;
    const auto bar = [&](std::int32_t left, std::int32_t parts, std::uint32_t color, std::uint32_t light) {
        const auto at = [left](std::int32_t x) { return (left + x) * 5 / 2; };
        AddFlat(at(0), kTop, at(8), kBottom, kDark, front);
        const std::int32_t top = kBottom - std::min<std::int32_t>(parts, 28) * 4;
        if (top == kBottom) return;
        AddFlat(at(1), top, at(7), kBottom, color, front);
        AddFlat(at(3), top, at(5), kBottom, light, front);
        for (std::int32_t y = top; y < kBottom; y += 4) AddFlat(at(1), y, at(7), y + 2, kDark, front);
    };
    bar(26, bar_health_, 0xFF1888F0u, 0xFF90E0FFu); // orange, as the mark above player 2
    if (bar_energy_ >= 0) bar(35, bar_energy_, 0xFFF0A030u, 0xFFFFFFFFu);
}

void GxPassRecorder::DrawMark() noexcept
{
    // In steps of the games' own pixels, which are 2.5 by 2 of these. Dark all round, so
    // that it can be seen before anything.
    const float front = Front();
    const auto row = [&](std::int32_t half, std::int32_t from, std::int32_t to, std::uint32_t color) {
        GxPassQuad quad{};
        quad.x0 = static_cast<std::int16_t>(mark_x_ - half * 5 / 2);
        quad.x1 = static_cast<std::int16_t>(mark_x_ + (half * 5 + 5) / 2);
        quad.y0 = static_cast<std::int16_t>(mark_y_ + from * 2);
        quad.y1 = static_cast<std::int16_t>(mark_y_ + to * 2);
        quad.color = color;
        quad.z = front;
        AddQuad(quad, GxPassBatch::kNoTexture, 0u, GxPassShade::Flat, true);
    };
    constexpr std::uint32_t kDark = 0xFF000000u, kLight = 0xFF30A8FFu; // orange
    row(4, -6, -3, kDark);
    row(3, -3, -2, kDark);
    row(2, -2, -1, kDark);
    row(1, -1, 1, kDark);
    row(3, -5, -4, kLight);
    row(2, -4, -3, kLight);
    row(1, -3, -2, kLight);
    row(0, -2, -1, kLight);
}

bool GxPassRecorder::Copy(std::uint32_t command) noexcept
{
    const auto& r = copy_registers_;
    const auto refuse = [this](std::uint32_t line) { Refuse(line); return false; };
    // Not quite what the game asked for, but close: noted, and drawn all the same when
    // the picture has to go on.
    const auto stop = [this](std::uint32_t line) { Refuse(line); return !keep_going_; };
    const bool display = (command & (1u << 14u)) != 0u;
    const bool clears = (command & (1u << 11u)) != 0u;
    const std::uint32_t width = std::min<std::uint32_t>((r[0x4Au] & 0x3FFu) + 1u, kEfbWidth);
    const std::uint32_t height =
        std::min<std::uint32_t>(((r[0x4Au] >> 10u) & 0x3FFu) + 1u, kEfbHeight);
    if ((r[0x49u] & 0xFFFFFu) != 0u && stop(__LINE__)) return false;
    if (clears) {
        if (((r[0x41u] & 0x18u) != 0x18u || (r[0x40u] & 0x10u) == 0u ||
             (r[0x51u] & 0xFFFFFFu) != 0xFFFFFFu) && stop(__LINE__))
            return false;
    }
    // Sprites may reach beyond the area that is copied and cleared. What is left
    // there must not be in sight of a later copy before a clear removes it.
    const auto right = static_cast<std::int32_t>(width);
    const auto bottom = static_cast<std::int32_t>(height);
    const bool blank = display && quad_count_ == 0u;
    if (spill_.right > spill_.left && spill_.left < right && spill_.top < bottom) {
        if (!blank && stop(__LINE__)) return false;
        if ((spill_.right > right || spill_.bottom > bottom || !clears) && stop(__LINE__))
            return false;
        spill_ = {};
    }
    if (clears && (right_ > right || bottom_ > bottom)) {
        if (((right_ > right && bottom_ > bottom) || spill_.right > spill_.left) &&
            stop(__LINE__))
            return false;
        spill_ = right_ > right ? Area{std::max(left_, right), top_, right_, bottom_}
                                : Area{left_, std::max(top_, bottom), right_, bottom_};
    }

    if (display && mark_ && drawing_ && quad_count_ != 0u) DrawMark();
    if (display && bar_health_ >= 0 && drawing_ && quad_count_ != 0u) DrawBars();
    GxPass pass{};
    pass.quads = quads_.get();
    pass.quad_count = quad_count_;
    pass.batches = batches_.get();
    pass.batch_count = batch_count_;
    pass.width = width;
    pass.height = height;
    pass.clear = clear_;
    pass.to_display = display;
    pass.needs_depth = needs_depth_;
    std::array<float, kMaxDepths> depths = depths_;
    std::sort(depths.begin(), depths.begin() + static_cast<std::ptrdiff_t>(depth_count_));
    pass.depths = depths.data();
    pass.depth_count = depth_count_;

    if (!display) {
        const std::uint32_t field = (command >> 3u) & 0x0Fu;
        const std::uint32_t format = field >> 1u | (field & 1u) << 3u;
        if ((command & (1u << 9u | 1u << 15u)) != 0u || (format != 4u && format != 5u))
            return refuse(__LINE__);
        if (!drawing_) {
            // Not drawn, so what the chip has of it is old: the game's side looks for the mark.
            for (std::size_t i = 1u; i < textures_.size(); ++i)
                if (textures_[i].kind == Texture::Kind::Target &&
                    textures_[i].address == r[0x4Bu] << 5u)
                    Outdate(textures_[i]);
            if (clears) SetDrawing(false);
            return true;
        }
        const std::uint32_t address = r[0x4Bu] << 5u;
        const std::uint32_t stride = (r[0x4Du] & 0x3FFu) << 5u;
        const std::uint32_t size = (height + 3u) / 4u * stride;
        std::int32_t id = -1;
        for (std::size_t i = 1u; i < textures_.size(); ++i) {
            Texture& texture = textures_[i];
            if (texture.kind != Texture::Kind::Target ||
                texture.address >= address + size ||
                address >= texture.address + (texture.height + 3u) / 4u * texture.stride)
                continue;
            for (std::size_t b = 0u; b < batch_count_; ++b)
                if (batches_[b].texture[0] == i || batches_[b].texture[1] == i)
                    return refuse(__LINE__);
            if (texture.address == address && texture.width == width && texture.height == height) {
                id = static_cast<std::int32_t>(i);
            } else {
                Forget(i);
            }
        }
        if (id < 0) {
            id = FreeTexture();
            if (id < 0) return refuse(__LINE__);
            Texture& texture = textures_[static_cast<std::size_t>(id)];
            texture.address = address;
            texture.width = width;
            texture.height = height;
            texture.stored_width = PowerOfTwo(width);
            texture.stored_height = PowerOfTwo(height);
            if (!backend_->CreateTarget(static_cast<std::uint8_t>(id), texture.stored_width,
                                        texture.stored_height))
                return refuse(__LINE__);
            texture.kind = Texture::Kind::Target;
        }
        Texture& texture = textures_[static_cast<std::size_t>(id)];
        texture.format = format == 4u ? GxTextureFormat::RGB565 : GxTextureFormat::RGB5A3;
        texture.stride = stride;
        texture.used = frame_;
        texture.checked = 0u;
        texture.mark = 0xD0B1E000u ^ (++marks_ << 3u);
        std::uint32_t mark[8];
        for (std::uint32_t i = 0u; i < 8u; ++i) mark[i] = texture.mark + i;
        for (const std::uint32_t at : {address, address + (height / 8u) * stride})
            if (write_ == nullptr ||
                !write_(memory_context_, at, reinterpret_cast<const std::uint8_t*>(mark),
                        sizeof(mark)))
                return refuse(__LINE__);
        const std::uint8_t fresh[4]{};
        if (!write_(memory_context_, address + 32u, fresh, sizeof(fresh))) return refuse(__LINE__);
        pass.target = static_cast<std::uint8_t>(id);
    }
    if (display) shown_ = blank ? Shown::Blank : Shown::Drawn;
    if (drawing_ && !blank && !backend_->Draw(pass)) return refuse(__LINE__);
    ++stats_.passes;
    stats_.quads += quad_count_;
    stats_.batches += batch_count_;
    stats_.depth_passes += needs_depth_ ? 1u : 0u;
    if (clears) {
        SetDrawing(drawing_);
        clear_ = {static_cast<std::uint8_t>(r[0x4Fu]), static_cast<std::uint8_t>(r[0x50u] >> 8u),
                  static_cast<std::uint8_t>(r[0x50u]), static_cast<std::uint8_t>(r[0x4Fu] >> 8u)};
    }
    return true;
}

bool GxPassRecorder::StoreTargets() noexcept
{
    bool stored = true;
    for (std::size_t i = 1u; i < textures_.size(); ++i) {
        Texture& texture = textures_[i];
        if (texture.kind != Texture::Kind::Target) continue;
        ++epoch_;
        const std::uint32_t tiles = (texture.width + 3u) / 4u;
        if (TargetIntact(texture) && tiles * 32u <= encoded_.size()) {
            for (std::uint32_t y = 0u; y < texture.height; ++y) {
                if (!backend_->ReadTargetRow(static_cast<std::uint8_t>(i), y, texture.width,
                                             row_.data())) {
                    stored = false;
                    break;
                }
                for (std::uint32_t x = 0u; x < texture.width; ++x) {
                    const std::uint8_t* p = row_.data() + x * 4u;
                    std::uint32_t texel;
                    if (texture.format == GxTextureFormat::RGB565)
                        texel = (p[0] >> 3u) << 11u | (p[1] >> 2u) << 5u | p[2] >> 3u;
                    else if (p[3] >= 0xE0u)
                        texel = 0x8000u | (p[0] >> 3u) << 10u | (p[1] >> 3u) << 5u | p[2] >> 3u;
                    else
                        texel = (p[3] >> 5u) << 12u | (p[0] >> 4u) << 8u | (p[1] >> 4u) << 4u |
                                p[2] >> 4u;
                    std::uint8_t* out = encoded_.data() + x / 4u * 32u +
                                        ((y & 3u) * 4u + (x & 3u)) * 2u;
                    out[0] = static_cast<std::uint8_t>(texel >> 8u);
                    out[1] = static_cast<std::uint8_t>(texel);
                }
                if ((y & 3u) == 3u || y + 1u == texture.height)
                    stored = write_(memory_context_, texture.address + y / 4u * texture.stride,
                                    encoded_.data(), tiles * 32u) && stored;
            }
        }
        backend_->Drop(static_cast<std::uint8_t>(i));
        texture = Texture{};
    }
    return stored;
}

} // namespace double_rock::gx
