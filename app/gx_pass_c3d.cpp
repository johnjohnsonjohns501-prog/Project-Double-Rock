#include "gx_pass_c3d.hpp"

#include "gx_pass_shbin.h"

#include <algorithm>
#include <cstring>

using double_rock::gx::GxPass;
using double_rock::gx::GxPassBatch;
using double_rock::gx::GxPassQuad;
using double_rock::gx::GxPassShade;

namespace {
constexpr u32 kToScreen = GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) |
    GX_TRANSFER_RAW_COPY(0) | GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |
    GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) | GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO);
constexpr float kScreenWidth = 400.0f, kScreenHeight = 240.0f;
constexpr u64 kTicksPerSecond = 268111856ull;
} // namespace

// libctru: what its event thread calls when the chip has finished something.
extern "C" void gxCmdQueueInterrupt(GSPGPU_Event irq);

bool GxPassC3d::Initialize() noexcept
{
    if (ready_) return true;
    c3d_ = C3D_Init(kCommandBytes);
    if (!c3d_) return false;
    code_ = DVLB_ParseFile(reinterpret_cast<u32*>(const_cast<u8*>(gx_pass_shbin)),
                           gx_pass_shbin_size);
    if (code_ == nullptr) { Shutdown(); return false; }
    shaderProgramInit(&program_);
    shaderProgramSetVsh(&program_, &code_->DVLE[0]);
    across_ = shaderInstanceGetUniformLocation(program_.vertexShader, "across");
    down_ = shaderInstanceGetUniformLocation(program_.vertexShader, "down");

    screen_ = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    const bool atlas = C3D_TexInit(&atlas_, kAtlasWidth, kAtlasHeight, GPU_RGBA8);
    vertices_ = static_cast<Vertex*>(linearAlloc(kMaxQuads * 4u * sizeof(Vertex)));
    indices_ = static_cast<u16*>(linearAlloc(kMaxQuads * 6u * sizeof(u16)));
    if (screen_ == nullptr || !atlas || vertices_ == nullptr || indices_ == nullptr) {
        Shutdown();
        return false;
    }
    std::memset(atlas_.data, 0, atlas_.size);
    C3D_TexFlush(&atlas_);
    C3D_TexSetFilter(&atlas_, GPU_NEAREST, GPU_NEAREST);
    C3D_RenderTargetSetOutput(screen_, GFX_TOP, GFX_LEFT, kToScreen);
    // The order of corners is the same for every rectangle.
    for (std::size_t i = 0u; i < kMaxQuads; ++i) {
        constexpr u16 kCorner[6] = {0u, 1u, 2u, 0u, 2u, 3u};
        for (std::size_t j = 0u; j < 6u; ++j)
            indices_[i * 6u + j] = static_cast<u16>(i * 4u + kCorner[j]);
    }
    GSPGPU_FlushDataCache(indices_, kMaxQuads * 6u * sizeof(u16));
    ready_ = true;
    failed_ = drawn_ = false;
    timeouts_in_row_ = good_frames_ = 0u;
    readback_id_ = 0xFFu;
    dirty_first_ = ~0u;
    dirty_last_ = 0u;
    return true;
}

void GxPassC3d::Shutdown() noexcept
{
    if (c3d_) {
        Close();
        ForceIdle(); // the library waits for the chip without a limit
    }
    for (std::size_t i = 0u; i < textures_.size(); ++i) Drop(static_cast<std::uint8_t>(i));
    if (atlas_.data != nullptr) C3D_TexDelete(&atlas_);
    atlas_ = {};
    if (screen_ != nullptr) C3D_RenderTargetDelete(screen_);
    screen_ = nullptr;
    if (vertices_ != nullptr) linearFree(vertices_);
    if (indices_ != nullptr) linearFree(indices_);
    if (readback_ != nullptr) linearFree(readback_);
    vertices_ = nullptr;
    indices_ = nullptr;
    readback_ = nullptr;
    if (code_ != nullptr) {
        shaderProgramFree(&program_);
        DVLB_Free(code_);
    }
    code_ = nullptr;
    if (c3d_) C3D_Fini();
    c3d_ = ready_ = false;
}

std::uint32_t* GxPassC3d::AtlasTile(std::uint32_t tile) noexcept
{
    return static_cast<std::uint32_t*>(atlas_.data) + tile * 64u;
}

void GxPassC3d::AtlasChanged(std::uint32_t tile) noexcept
{
    // New tiles are made side by side, so one range covers them, except where
    // it starts over.
    if (dirty_first_ != ~0u && (tile + 256u < dirty_first_ || tile > dirty_last_ + 256u))
        FlushAtlas();
    dirty_first_ = std::min(dirty_first_, tile);
    dirty_last_ = std::max(dirty_last_, tile);
}

void GxPassC3d::FlushAtlas() noexcept
{
    if (dirty_first_ == ~0u) return;
    GSPGPU_FlushDataCache(AtlasTile(dirty_first_), (dirty_last_ - dirty_first_ + 1u) * 256u);
    dirty_first_ = ~0u;
    dirty_last_ = 0u;
}

std::uint32_t* GxPassC3d::CreateImage(std::uint8_t id, std::uint32_t width,
                                      std::uint32_t height) noexcept
{
    Texture& texture = textures_[id];
    if (width != 0u) {
        Drop(id);
        if (!C3D_TexInit(&texture.tex, width, height, GPU_RGBA8)) return nullptr;
        texture.used = true;
        std::memset(texture.tex.data, 0, texture.tex.size);
    }
    return static_cast<std::uint32_t*>(texture.tex.data);
}

void GxPassC3d::ImageChanged(std::uint8_t id) noexcept { C3D_TexFlush(&textures_[id].tex); }

bool GxPassC3d::CreateTarget(std::uint8_t id, std::uint32_t width, std::uint32_t height) noexcept
{
    Drop(id);
    Texture& texture = textures_[id];
    if (!C3D_TexInitVRAM(&texture.tex, width, height, GPU_RGBA8)) return false;
    texture.used = true;
    texture.target = C3D_RenderTargetCreateFromTex(&texture.tex, GPU_TEXFACE_2D, 0,
                                                   GPU_RB_DEPTH24_STENCIL8);
    if (texture.target == nullptr) {
        Drop(id);
        return false;
    }
    return true;
}

void GxPassC3d::Drop(std::uint8_t id) noexcept
{
    Texture& texture = textures_[id];
    if (!texture.used) return;
    // Outside a frame: the library stops the program if a target is deleted in one.
    if (ready_) Close();
    if (failed_) ForceIdle();
    if (texture.target != nullptr) C3D_RenderTargetDelete(texture.target);
    C3D_TexDelete(&texture.tex);
    texture = {};
}

void GxPassC3d::Finish() noexcept
{
    if (!c3d_) return;
    const std::uint64_t start = svcGetSystemTick();
    // Beginning a frame waits until the chip has finished the one before.
    if (in_frame_) C3D_FrameEnd(0);
    in_frame_ = WaitForChip();
    used_quads_ = used_batches_ = used_passes_ = 0u;
    const std::uint64_t waited = svcGetSystemTick() - start;
    wait_ticks_ += waited;
    worst_wait_ = std::max(worst_wait_, waited);
}

// Version 7: C3D_FrameBegin waits for the chip for as long as it takes. If the
// chip's signal is lost, as can happen around a visit to the HOME Menu, that was
// for ever, and the picture stood still while everything else went on.
bool GxPassC3d::WaitForChip() noexcept
{
    if (failed_) return false;
    for (const std::uint64_t start = svcGetSystemTick();;) {
        if (C3D_FrameBegin(C3D_FRAME_NONBLOCK)) {
            if (++good_frames_ >= 60u) timeouts_in_row_ = 0u;
            return true;
        }
        if (svcGetSystemTick() - start > kTicksPerSecond * 2u / 5u) break;
        svcSleepThread(50000ll);
    }
    ++timeouts_;
    good_frames_ = 0u;
    failed_ = ++timeouts_in_row_ >= 2u;
    ForceIdle();
    return !failed_ && C3D_FrameBegin(C3D_FRAME_NONBLOCK);
}

// Counts what is still under way as done, until the queue is empty. Does nothing
// when it is.
void GxPassC3d::ForceIdle() noexcept
{
    for (unsigned i = 0u; i < 40u; ++i) gxCmdQueueInterrupt(GSPGPU_EVENT_P3D);
}

void GxPassC3d::Rest() noexcept
{
    if (!ready_) return;
    Close();
    drawn_ = false;
}

void GxPassC3d::Close() noexcept
{
    Finish();
    if (in_frame_) C3D_FrameEnd(0);
    in_frame_ = false;
}

bool GxPassC3d::Begin() noexcept
{
    if (!in_frame_) Finish();
    return in_frame_;
}

void GxPassC3d::UseBatch(const GxPassBatch& batch) noexcept
{
    constexpr GPU_TEXTURE_WRAP_PARAM kWrap[4] = {GPU_CLAMP_TO_EDGE, GPU_REPEAT,
                                                 GPU_MIRRORED_REPEAT, GPU_CLAMP_TO_EDGE};
    for (std::size_t i = 0u; i < 2u; ++i) {
        const std::uint8_t id = batch.texture[i];
        if (id == GxPassBatch::kNoTexture) {
            // Version 9: not left as it was. The unit stayed on with what it had
            // last, which may be the very texture the chip is drawing into, or one
            // that is deleted by now. Undefined on the console; the emulator does
            // not care. The library cannot take a unit off (it reads the texture it
            // is given), so it gets the one that is always there and never drawn to.
            C3D_TexBind(static_cast<int>(i), &atlas_);
            continue;
        }
        C3D_Tex* const texture = id == 0u ? &atlas_ : &textures_[id].tex;
        if (id != 0u) {
            const std::uint8_t sampler = batch.sampler[i];
            const GPU_TEXTURE_FILTER_PARAM filter = (sampler & 16u) != 0u ? GPU_LINEAR : GPU_NEAREST;
            C3D_TexSetFilter(texture, filter, filter);
            C3D_TexSetWrap(texture, kWrap[sampler & 3u], kWrap[sampler >> 2u & 3u]);
        }
        C3D_TexBind(static_cast<int>(i), texture);
    }
    C3D_TexEnv* const env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    if (batch.shade == GxPassShade::Flat) {
        C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR);
    } else if (batch.shade == GxPassShade::Modulate) {
        C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_PRIMARY_COLOR);
        C3D_TexEnvFunc(env, C3D_RGB, GPU_MODULATE);
        if (batch.opaque) {
            C3D_TexEnvSrc(env, C3D_Alpha, GPU_PRIMARY_COLOR);
        } else {
            C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE0, GPU_PRIMARY_COLOR);
            C3D_TexEnvFunc(env, C3D_Alpha, GPU_MODULATE);
        }
    } else {
        // The rectangle's colour, all ones or all zeros, picks the texture.
        if (batch.texture[1] == GxPassBatch::kNoTexture) {
            C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0);
        } else {
            C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_TEXTURE1, GPU_PRIMARY_COLOR);
            C3D_TexEnvFunc(env, C3D_Both, GPU_INTERPOLATE);
        }
        if (batch.opaque) {
            C3D_TexEnvColor(env, 0xFFFFFFFFu);
            C3D_TexEnvSrc(env, C3D_Alpha, GPU_CONSTANT);
            C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
        }
    }
    if (batch.blend)
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                       GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
    else
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
}

bool GxPassC3d::Draw(const GxPass& pass) noexcept
{
    if (!ready() || pass.batch_count > kMaxBatches) return false;
    if (!pass.to_display && textures_[pass.target].target == nullptr) return false;
    if (!Begin()) return false;
    if (used_quads_ + std::min(pass.quad_count, kMaxQuads) > kMaxQuads || used_passes_ >= kMaxPasses ||
        used_batches_ + pass.batch_count > kMaxBatches)
        Finish();
    if (!in_frame_) return false;
    FlushAtlas();

    C3D_RenderTarget* const target = pass.to_display ? screen_ : textures_[pass.target].target;
    // A picture is black outside the game's; a texture is clear in the pass's colour.
    const u32 clear = pass.to_display ? 0x000000FFu
        : static_cast<u32>(pass.clear[0]) << 24u | static_cast<u32>(pass.clear[1]) << 16u |
          static_cast<u32>(pass.clear[2]) << 8u | pass.clear[3];
    C3D_RenderTargetClear(target, C3D_CLEAR_ALL, clear, 0xFFFFFFu);
    if (!C3D_FrameDrawOn(target)) return false;
    drawn_ = drawn_ || pass.to_display;

    u32 window[4]{}; // set again for every part: starting on a target undoes it
    if (pass.to_display) {
        // Fitted to the screen's height without changing its shape. The chip looks
        // at a pixel's middle; the shift makes that the first of the picture's
        // pixels it stands for, as the software renderer shows it.
        const float width = static_cast<float>(pass.width), height = static_cast<float>(pass.height);
        const float scale = std::min(kScreenWidth / width, kScreenHeight / height);
        const float left = (kScreenWidth - width * scale) * 0.5f;
        const float top = (kScreenHeight - height * scale) * 0.5f;
        const float shift = std::max(0.0f, (1.0f - scale) * 0.5f);
        const float x = -2.0f * scale / kScreenWidth, y = -2.0f * scale / kScreenHeight;
        C3D_FVUnifSet(GPU_VERTEX_SHADER, across_, 0.0f, y, 0.0f,
                      1.0f - 2.0f * (top + shift) / kScreenHeight);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, down_, x, 0.0f, 0.0f,
                      1.0f - 2.0f * (left + shift) / kScreenWidth);
        // Rectangles may reach beyond the picture: keep the side bars black. The
        // window's axes are the screen's, counted from its lower right corner.
        const u32 bar_x = static_cast<u32>(left + 0.5f), bar_y = static_cast<u32>(top + 0.5f);
        window[0] = bar_y, window[1] = bar_x, window[2] = 240u - bar_y, window[3] = 400u - bar_x;
    } else {
        // First row first in memory, which is the far end for the chip.
        const float width = target->frameBuf.width, height = target->frameBuf.height;
        C3D_FVUnifSet(GPU_VERTEX_SHADER, across_, 2.0f / width, 0.0f, 0.0f, -1.0f);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, down_, 0.0f, -2.0f / height, 0.0f, 1.0f);
    }
    const auto set_window = [&] {
        C3D_SetScissor(pass.to_display ? GPU_SCISSOR_NORMAL : GPU_SCISSOR_DISABLE,
                       window[0], window[1], window[2], window[3]);
    };
    set_window();
    C3D_BindProgram(&program_);
    C3D_AttrInfo* const attributes = C3D_GetAttrInfo();
    AttrInfo_Init(attributes);
    AttrInfo_AddLoader(attributes, 0, GPU_SHORT, 4);
    AttrInfo_AddLoader(attributes, 1, GPU_FLOAT, 2);
    AttrInfo_AddLoader(attributes, 2, GPU_UNSIGNED_BYTE, 4);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_DepthMap(true, -1.0f, 0.0f);
    C3D_DepthTest(pass.needs_depth, GPU_LEQUAL,
                  pass.needs_depth ? GPU_WRITE_ALL : GPU_WRITE_COLOR);

    Vertex* first = vertices_ + used_quads_ * 4u;
    Vertex* out = first;
    float depth = -1.0f;
    s16 rank = 0;
    bool two = false;
    std::size_t batch_at = 0u;
    std::uint32_t batch_end = 0u;
    // Version 9.1: a pass with more rectangles than there is room for is drawn in
    // parts, each finished before the next one takes its place in memory.
    std::size_t part = 0u, drawn_batch = 0u;
    const auto draw_part = [&](std::size_t end) {
        if (end == part) return;
        GSPGPU_FlushDataCache(first, (end - part) * 4u * sizeof(Vertex));
        C3D_BufInfo* const buffers = C3D_GetBufInfo();
        BufInfo_Init(buffers);
        BufInfo_Add(buffers, first, sizeof(Vertex), 3, 0x210);
        for (; drawn_batch < pass.batch_count; ++drawn_batch) {
            const GxPassBatch& batch = pass.batches[drawn_batch];
            const std::size_t from = std::max<std::size_t>(batch.first, part);
            const std::size_t to = std::min<std::size_t>(batch.first + batch.count, end);
            if (from < to) {
                UseBatch(batch);
                C3D_DrawElements(GPU_TRIANGLES, static_cast<int>((to - from) * 6u),
                                 C3D_UNSIGNED_SHORT, indices_ + (from - part) * 6u);
            }
            if (batch.first + batch.count > end) break; // goes on in the next part
        }
    };
    for (std::size_t i = 0u; i < pass.quad_count; ++i, out += 4) {
        if (i - part == kMaxQuads) {
            draw_part(i);
            target->used = false; // not to be shown yet
            Finish();
            if (!in_frame_ || !C3D_FrameDrawOn(target)) return false;
            set_window();
            part = i;
            out = first = vertices_;
        }
        while (i >= batch_end && batch_at < pass.batch_count) {
            const GxPassBatch& batch = pass.batches[batch_at++];
            batch_end = batch.first + batch.count;
            two = batch.texture[1] != GxPassBatch::kNoTexture;
        }
        const GxPassQuad& quad = pass.quads[i];
        if (pass.needs_depth && quad.z != depth) {
            depth = quad.z;
            rank = static_cast<s16>(std::lower_bound(pass.depths, pass.depths + pass.depth_count,
                                                     depth) - pass.depths);
        }
        // One texture ignores this colour; with two, it picks between them.
        const u32 color = two ? (quad.second ? 0u : 0xFFFFFFFFu) : quad.color;
        out[0] = {quad.x0, quad.y0, rank, 1, quad.u0, quad.v0, color};
        out[1] = {quad.x0, quad.y1, rank, 1, quad.u0, quad.v1, color};
        out[2] = {quad.x1, quad.y1, rank, 1, quad.u1, quad.v1, color};
        out[3] = {quad.x1, quad.y0, rank, 1, quad.u1, quad.v0, color};
    }
    draw_part(pass.quad_count);
    used_quads_ = static_cast<std::size_t>(first - vertices_) / 4u + pass.quad_count - part;
    used_batches_ += pass.batch_count;
    ++used_passes_;
    readback_id_ = 0xFFu;
    return true;
}

bool GxPassC3d::Present() noexcept
{
    const bool drawn = drawn_;
    drawn_ = false;
    if (drawn && in_frame_) {
        C3D_FrameEnd(0);
        in_frame_ = false;
    }
    return drawn;
}

bool GxPassC3d::ReadTargetRow(std::uint8_t id, std::uint32_t row, std::uint32_t width,
                              std::uint8_t* rgba8) noexcept
{
    const Texture& texture = textures_[id];
    if (texture.target == nullptr || !ready()) return false;
    const std::uint32_t stored = texture.tex.width, height = texture.tex.height;
    if (readback_id_ != id) {
        if (readback_ == nullptr) readback_ = static_cast<u32*>(linearAlloc(1024u * 512u * 4u));
        if (readback_ == nullptr || stored * height > 1024u * 512u) return false;
        Finish();
        if (!in_frame_) return false;
        // Linear, last row first: undone below.
        GSPGPU_InvalidateDataCache(readback_, stored * height * 4u);
        C3D_SyncDisplayTransfer(static_cast<u32*>(texture.tex.data), GX_BUFFER_DIM(stored, height),
            readback_, GX_BUFFER_DIM(stored, height),
            GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) |
            GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |
            GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGBA8) |
            GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO));
        // The transfer is queued with the frame when one is open.
        Finish();
        if (!in_frame_) return false;
        GSPGPU_InvalidateDataCache(readback_, stored * height * 4u);
        readback_id_ = id;
    }
    const u32* const line = readback_ + row * stored;
    for (std::uint32_t x = 0u; x < width; ++x, rgba8 += 4) {
        const u32 c = line[x];
        rgba8[0] = static_cast<u8>(c >> 24u);
        rgba8[1] = static_cast<u8>(c >> 16u);
        rgba8[2] = static_cast<u8>(c >> 8u);
        rgba8[3] = static_cast<u8>(c);
    }
    return true;
}
