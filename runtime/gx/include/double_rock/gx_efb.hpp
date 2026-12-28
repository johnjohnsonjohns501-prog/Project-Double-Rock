#pragma once

#include "double_rock/gx_display.hpp"
#include "double_rock/gx_fifo.hpp"
#include "double_rock/gx_fragment_pipeline.hpp"
#include "double_rock/gx_vertex.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace double_rock::gx {

struct GxEfbStats {
    std::uint64_t triangles_submitted{};
    std::uint64_t triangles_rasterized{};
    std::uint64_t triangles_without_viewport{};
    std::uint64_t rasterizer_failures{};
    std::uint64_t candidate_pixels{};
    std::uint64_t covered_pixels{};
    std::uint64_t depth_rejected{};
    std::uint64_t shaded_pixels{};
    std::uint64_t texture_samples{};
    std::uint64_t texture_failures{};
    std::uint64_t base_level_mipmap_fallbacks{};
    std::uint64_t ignored_lod_controls{};
    std::uint64_t unsupported_tev_states{};
    std::uint64_t shader_rejected_pixels{};
    std::uint64_t color_write_suppressed_pixels{};
    std::uint64_t alpha_write_suppressed_pixels{};
    std::uint64_t zero_rgb_fragments{};
    std::uint64_t nonzero_rgb_fragments{};
    std::uint64_t color_pixels_changed{};
    std::uint64_t alpha_pixels_changed{};
    std::uint64_t pixels_changed{};
    std::uint64_t display_copies{};
    std::uint64_t texture_copies{};
    std::uint64_t unsupported_copies{};
    std::uint64_t copy_write_failures{};
    std::uint64_t copy_clears{};
    std::uint64_t fast_triangles{};
    std::uint64_t half_pictures{};      // display passes drawn at screen size
    std::uint64_t occluded_triangles{}; // skipped: fully covered later
};

// Caller-owned RGBA8/depth buffers keep allocation policy in the platform
// layer. The surface is a deterministic CPU EFB reference path; it is not a
// substitute for GX TEV, texture sampling, or the final VI/XFB presentation.
class GxEfbSurface {
public:
    using GuestMemoryWrite = bool (*)(void* context, std::uint32_t address,
                                      const std::uint8_t* bytes,
                                      std::size_t length) noexcept;
    // GX depth is a 24-bit integer range; XF viewport output uses it directly.
    static constexpr float kFarDepth = 16777215.0f;
    static constexpr std::uint32_t kDefaultWidth = 640u;
    static constexpr std::uint32_t kDefaultHeight = 528u;

    bool Initialize(std::uint8_t* rgba8, std::size_t rgba8_size,
                    float* depth, std::size_t depth_count,
                    std::uint32_t width = kDefaultWidth,
                    std::uint32_t height = kDefaultHeight) noexcept;
    void Reset() noexcept;
    void Clear(std::uint8_t r = 0u, std::uint8_t g = 0u,
               std::uint8_t b = 0u, std::uint8_t a = 255u,
               float depth_value = kFarDepth) noexcept;
    void SetRasterState(const GxRasterState& state) noexcept {
        raster_state_ = state;
        use_bp_raster_state_ = false;
    }
    void SetFragmentState(const GxBpState* bp_state, void* memory_context,
                          GxFragmentPipeline::GuestMemoryRead memory_reader) noexcept {
        bp_state_ = bp_state;
        use_bp_raster_state_ = bp_state != nullptr;
        fragment_pipeline_.Configure(bp_state, memory_context, memory_reader);
    }
    // The BP registers EventCallbackThunk acts on: 0x40 to 0x66.
    static constexpr GxFifo::BpSet kBpEvents{0u, 0u, ~0u, 0x7Fu, 0u, 0u, 0u, 0u};
    void SubmitTriangle(const GxTriangle& triangle) noexcept;
    // Draws an upright, flat rectangle in one go. False, with nothing drawn, for
    // anything else.
    bool SubmitQuad(const GxVertex (&vertices)[4]) noexcept;
    static bool QuadCallbackThunk(void* context, const GxVertex (&vertices)[4]) noexcept;
    // Tests compare the fast path against the reference rasterizer.
    void SetFastPathEnabled(bool enabled) noexcept { fast_path_enabled_ = enabled; }

    // DR-151: optional 320x240 buffers. A 640x480 display pass that is cleared
    // by its own copy is then drawn only at the pixels the 240-line screen
    // samples (every second one), so the rest is never shaded.
    static constexpr std::uint32_t kHalfWidth = 320u;
    static constexpr std::uint32_t kHalfHeight = 240u;
    void SetHalfDisplayBuffers(std::uint8_t* rgba8, float* depth) noexcept {
        half_rgba8_ = rgba8;
        half_depth_ = depth;
    }

    // Texture copies write through this callback into guest memory.
    void SetCopyWriter(void* context, GuestMemoryWrite writer) noexcept {
        copy_writer_context_ = context;
        copy_writer_ = writer;
    }
    // DR-151: called between parts of a long draw. It must not touch the EFB.
    using Yield = void (*)(void* context) noexcept;
    void SetYield(void* context, Yield yield) noexcept {
        yield_context_ = context;
        yield_ = yield;
    }
    // Follows BP writes so PE copy commands (BP 0x52) execute in stream order.
    // Drops cached texture data: the guest may rewrite it between draws.
    void EndDraw() noexcept;
    void OnBpRegister(std::uint8_t reg, std::uint32_t value) noexcept;
    static void EventCallbackThunk(void* context, const GxEvent& event) noexcept;
    // The region last copied to the display, or the whole EFB before that.
    // Valid until the next triangle or copy: the clear a display copy requests
    // is deferred to that point so the host can present the finished image.
    GxRgbaFrameView display_view() const noexcept;
    // True while a finished display copy is intact, so display_view() is a
    // complete picture. Titles also signal draw-done after off-screen passes.
    bool display_ready() const noexcept { return display_ready_; }

    static void TriangleCallbackThunk(void* context,
                                      const GxTriangle& triangle) noexcept;

    bool initialized() const noexcept { return initialized_; }
    const GxEfbStats& stats() const noexcept { return stats_; }
    GxRgbaFrameView frame_view() const noexcept;
    std::uint32_t width() const noexcept { return width_; }
    std::uint32_t height() const noexcept { return height_; }

private:
    static bool ShadeFragment(void* context, const GxFragment& fragment,
                              GxColor& output) noexcept;
    struct Rect { std::uint32_t x{}, y{}, width{}, height{}; };
    void ExecuteCopy(std::uint32_t command) noexcept;
    bool CopyToTexture(const Rect& rect, std::uint32_t command) noexcept;
    void FlushPendingClear() noexcept;

    // DR-144: textured 2D rectangles without the per-pixel float pipeline.
    // Returns false, having drawn nothing, for any state it does not cover.
    void SubmitLine(const GxScreenVertex (&ends)[3], const GxScissor& scissor) noexcept;
    static bool ToScreen(const GxVertex& vertex, const GxScissor& scissor,
                         GxScreenVertex& screen) noexcept;
    bool DrawRectangle(const GxScreenVertex (&corners)[4], const GxScissor& scissor) noexcept;
    void MarkDirty(const Rect& area) noexcept;
    void FlattenLineTexture(GxScreenVertex& a, GxScreenVertex& b) noexcept;
    void DrawScreenTriangle(const GxScreenVertex (&screen)[3],
                            const GxScissor& scissor) noexcept;
    bool DrawFlatTriangle(const GxScreenVertex (&v)[3], const GxRasterTarget& target,
                          GxRasterStats& raster_stats,
                          bool rectangle) noexcept;
    bool DrawNow(const GxScreenVertex (&screen)[3], const GxRasterTarget& target,
                 bool allow_reference,
                 bool rectangle = false) noexcept;
    GxRasterTarget FullTarget(const GxScissor& scissor) const noexcept;
    Rect Coverage(const GxScreenVertex (&screen)[3], const GxScissor& scissor) const noexcept;
    bool Defer(const GxScreenVertex (&screen)[3], const GxScissor& scissor) noexcept;
    void UseState(const GxBpState* state) noexcept;
    void Materialize() noexcept;
    bool RenderHalf(const Rect& rect) noexcept;
    bool HidesEarlier(std::size_t index, float nearest_earlier) noexcept;
    const std::uint32_t* TextureRow(std::uint32_t row) noexcept;

    static void Add(std::uint64_t& destination, std::uint64_t value) noexcept;

    std::uint8_t* rgba8_{};
    float* depth_{};
    std::size_t rgba8_size_{};
    std::size_t depth_count_{};
    std::uint32_t width_{};
    std::uint32_t height_{};
    GxRasterState raster_state_{};
    const GxBpState* bp_state_{};
    bool use_bp_raster_state_{};
    GxFragmentPipeline fragment_pipeline_{};
    GxEfbStats stats_{};
    std::array<std::uint32_t, 256> copy_registers_{};
    void* copy_writer_context_{};
    GuestMemoryWrite copy_writer_{};
    static constexpr std::int32_t kBandRows = 48;
    void* yield_context_{};
    Yield yield_{};
    Rect display_rect_{};
    bool display_ready_{};
    // Clear values and enables are latched when the copy executes: titles
    // restore their own PE state right after it.
    struct PendingClear {
        Rect rect{};
        std::array<std::uint8_t, 4> rgba{};
        float depth{};
        bool update_color{}, update_alpha{}, update_depth{};
    };
    PendingClear pending_clear_{};
    // The last clear applied and the pixels drawn since: an identical clear
    // only has to restore those.
    PendingClear applied_clear_{};
    bool applied_clear_valid_{};
    Rect dirty_{};
    // Large triangles wait for the next copy, with the state they need.
    struct DeferredTriangle {
        GxScreenVertex v[3]{};
        GxScissor scissor{};
        GxRasterState raster{};
        Rect coverage{};
        std::uint8_t state{};
    };
    static constexpr std::size_t kMaxDeferredDraws = 8u;
    std::array<DeferredTriangle, kMaxDeferredDraws * 2u> deferred_{};
    std::array<GxBpState, kMaxDeferredDraws> deferred_states_{};
    std::size_t deferred_count_{};
    std::size_t deferred_state_count_{};
    bool new_draw_{true};
    std::uint8_t* half_rgba8_{};
    float* half_depth_{};
    bool display_half_{};
    float pixel_step_{1.0f}; // EFB pixels per target pixel
    bool clear_pending_{};
    bool fast_path_enabled_{true};
    // Two decoded tile rows of the active texture. Like the texture cache of the
    // Wii they outlive a draw, until the game invalidates that cache (BP 0x66),
    // copies the EFB or finishes a picture.
    struct TextureRows {
        const GxBpState::TextureUnit* unit{};
        const std::uint8_t* palette{};
        std::size_t palette_entries{};
        std::uint32_t tile_width{}, tile_height{}, tile_bytes{}, tiles{};
        std::uint32_t first_tile{}, tile_count{}; // decoded part of each row
        std::array<std::uint32_t, 2> row{};
        std::uint32_t next{};
    };
    static constexpr std::uint32_t kNoRow = 0xFFFFFFFFu;
    TextureRows rows_{};
    bool rows_valid_{};
    std::uint32_t rows_image0_{}, rows_image3_{};
    GxTlutLoad rows_tlut_{};
    std::uint32_t rows_tlut_raw_{};
    bool palette_loaded_{}; // since rows_ were set up
    std::array<std::uint8_t, 256u * 64u> row_encoded_{};
    std::array<std::array<std::uint32_t, 1024u * 8u>, 2> row_decoded_{};
    std::array<std::uint8_t, 512u> row_palette_{};
    // The same palette as RGBA8, filled in as colours are used. It outlives a
    // draw when the next one loads the same colours.
    std::array<std::uint32_t, 256u> palette_rgba_{};
    std::array<std::uint32_t, 8u> palette_known_{};
    std::array<std::uint8_t, 512u> palette_bytes_{};
    std::size_t palette_bytes_used_{};
    GxPaletteFormat palette_format_{};
    const GxShadeTable* shade_table_{};
    // One row of 4x4 tiles: 160 RGBA8 tiles cover the default EFB width.
    // A member, not a local, because the 3DS main thread stack is small.
    std::array<std::uint8_t, 160u * 64u> copy_row_{};
    bool initialized_{};
};

} // namespace double_rock::gx
