#pragma once

#include "double_rock/gx_bp_state.hpp"
#include "double_rock/gx_fifo.hpp"
#include "double_rock/gx_vertex.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace double_rock::gx {

// Version 5.0: what a graphics chip needs to draw the Wii's picture.
//
// Both games build a picture from passes. Each pass is a list of upright
// rectangles and ends with a copy that also clears what was drawn. So a pass is
// recorded, and at its copy drawn straight to where the copy goes: a texture, or
// the screen. Nothing is written to or read from an emulated frame buffer.

// A rectangle of whole pixels. Texture positions belong to its edges and are
// parts of the texture as stored, whose size is a power of two.
struct GxPassQuad {
    std::int16_t x0{}, y0{}, x1{}, y1{};
    float u0{}, v0{}, u1{}, v1{};
    std::uint32_t color{}; // R in the lowest byte; for Plain see `second`
    float z{};
    bool second{}; // samples the batch's second texture
};

enum class GxPassShade : std::uint8_t {
    Plain,    // the texel
    Modulate, // texel times colour
    Flat      // colour
};

struct GxPassBatch {
    static constexpr std::uint8_t kNoTexture = 0xFFu;
    std::uint32_t first{}, count{};
    std::array<std::uint8_t, 2> texture{kNoTexture, kNoTexture};
    std::array<std::uint8_t, 2> sampler{}; // wrap s, wrap t (2 bits each), linear
    GxPassShade shade{};
    bool opaque{}; // the texture has no alpha
    bool blend{};
    bool operator==(const GxPassBatch& o) const noexcept {
        return shade == o.shade && opaque == o.opaque && blend == o.blend;
    }
};

struct GxPass {
    const GxPassQuad* quads{};
    std::size_t quad_count{};
    const GxPassBatch* batches{};
    std::size_t batch_count{};
    std::uint32_t width{}, height{};
    std::array<std::uint8_t, 4> clear{};
    bool to_display{};
    std::uint8_t target{}; // texture to draw to, if not the display
    bool needs_depth{};    // the order of drawing does not settle everything
    const float* depths{}; // the depths used, ascending
    std::size_t depth_count{};
};

// Texture 0 holds 8x8 tiles of palette textures, already in colour.
// Texels are RGBA8 in the chip's order: a word with R highest, in 8x8 tiles whose
// pixels run along a Z curve, first row first.
// Behind the mark of a picture that only the chip has: it was not drawn when the game last
// drew it, or the chip has it no more. Who wants to use it again must draw it again.
inline constexpr std::uint8_t kGxSheetOutdated[4] = {0x0Du, 0xB1u, 0x01u, 0xD5u};

class GxPassBackend {
public:
    static constexpr std::uint32_t kAtlasWidth = 1024u, kAtlasHeight = 512u;
    static constexpr std::uint32_t kAtlasTiles = kAtlasWidth * kAtlasHeight / 64u;
    static constexpr std::size_t kTextures = 10u;
    virtual std::uint32_t* AtlasTile(std::uint32_t tile) noexcept = 0;
    virtual void AtlasChanged(std::uint32_t tile) noexcept = 0;
    // An image the processor fills, or a target the chip draws to.
    virtual std::uint32_t* CreateImage(std::uint8_t id, std::uint32_t width,
                                       std::uint32_t height) noexcept = 0;
    virtual void ImageChanged(std::uint8_t id) noexcept = 0;
    virtual bool CreateTarget(std::uint8_t id, std::uint32_t width,
                              std::uint32_t height) noexcept = 0;
    virtual void Drop(std::uint8_t id) noexcept = 0;
    // Called before an image is overwritten that an earlier pass may use.
    virtual void Finish() noexcept = 0;
    virtual bool Draw(const GxPass& pass) noexcept = 0;
    // One pixel row of a finished target as RGBA8, first row first.
    virtual bool ReadTargetRow(std::uint8_t id, std::uint32_t row, std::uint32_t width,
                               std::uint8_t* rgba8) noexcept = 0;

protected:
    ~GxPassBackend() = default;
};

struct GxPassStats {
    std::uint64_t pictures{};
    std::uint64_t passes{};
    std::uint64_t quads{};
    std::uint64_t batches{};
    std::uint64_t tiles_made{};
    std::uint64_t images_made{};
    std::uint64_t depth_passes{};
    std::uint64_t refused{};       // pictures with something not covered
    std::uint32_t refused_why{};   // the last reason, a line of gx_pass.cpp
    std::uint64_t left_out{};      // rectangles beyond what a pass has room for
    std::uint32_t most_quads{};    // in one pass, those left out included
};

class GxPassRecorder {
public:
    using MemoryRead = bool (*)(void* context, std::uint32_t address,
                                void* destination, std::size_t length);
    using MemoryWrite = bool (*)(void* context, std::uint32_t address,
                                 const std::uint8_t* bytes, std::size_t length) noexcept;

    bool Initialize(GxPassBackend* backend, const GxBpState* state, void* memory_context,
                    MemoryRead read, MemoryWrite write) noexcept;
    // Recording off: draws and copies are only judged. See refused().
    void SetDrawing(bool drawing) noexcept;
    bool drawing() const noexcept { return drawing_; }

    void SubmitQuad(const GxVertex (&vertices)[4]) noexcept;
    // Whole 8x8 tiles in their own size, see GxTileCallback. Zero: the first is
    // something else, and has to come through SubmitQuad.
    std::size_t SubmitTiles(const std::uint8_t* rectangles, std::size_t count,
                            const GxTileView& view) noexcept;
    void SubmitTriangle(const GxTriangle& triangle) noexcept; // lines only
    // True when a picture for the display is complete: at draw-done, not at the
    // copy. If refused() then, it is not to be shown.
    bool OnBpRegister(std::uint8_t reg, std::uint32_t value) noexcept;

    // Version 11: what is not covered is left out by itself and the picture goes on.
    // refused() then never happens; stats() counts what was left out and why.
    void SetKeepGoing(bool on) noexcept { keep_going_ = on; }
    // Co-op: a small arrow that points down to (x, y), over the picture that goes to
    // the display. In pixels of that copy, 640 wide.
    // Two bars of 0 to 28 beside the game's own at the left; -1: not shown.
    void SetBars(std::int32_t health, std::int32_t energy) noexcept { bar_health_ = health; bar_energy_ = energy; }
    void SetMark(bool on, std::int32_t x, std::int32_t y) noexcept { mark_ = on; mark_x_ = x; mark_y_ = y; }
    // Something in the current picture is not covered: it must not be shown.
    bool refused() const noexcept { return refused_ != 0u; }
    void BeginPicture() noexcept { refused_ = 0u; visible_ = 0u; }
    // Version 9.1: rectangles of this picture in a colour that can be seen. None or
    // next to none: the game means the screen to be black.
    std::uint32_t visible() const noexcept { return visible_; }
    // Version 7: forgets every texture and the picture in progress, for a backend
    // that has been set up anew. The backend is not called.
    void Forget() noexcept;
    // Writes copied textures to guest memory, as the software renderer would.
    bool StoreTargets() noexcept;
    const GxPassStats& stats() const noexcept { return stats_; }

private:
    struct Corner { float x{}, y{}, u{}, v{}; };
    struct Slot {
        std::uint32_t address{}, palette{}, used{}, checked{};
        std::uint32_t source[8]{};
        std::uint16_t next{}, bucket{};
        bool filled{};
    };
    struct Texture {
        enum class Kind : std::uint8_t { None, Image, Target } kind{Kind::None};
        std::uint32_t address{}, width{}, height{}, stored_width{}, stored_height{};
        GxTextureFormat format{};
        std::uint32_t palette{}, used{}, checked{}, mark{}, stride{};
        std::unique_ptr<std::uint8_t[]> source;
        std::size_t source_size{};
    };
    struct Run { std::int32_t at{}, length{}; std::uint32_t tile{}; float from{}, to{}; };

    void Refuse(std::uint32_t line) noexcept;
    bool CheckState() noexcept;
    void Submit(const Corner& a, const Corner& c, float z, const std::array<float, 4>& color,
                bool constant_v) noexcept;
    bool NoteDepth(float z) noexcept;
    bool LoadPalette(const GxBpState::TextureUnit& unit) noexcept;
    std::int32_t FindTile(std::uint32_t address) noexcept;
    std::int32_t FindTexture(const GxBpState::TextureUnit& unit) noexcept;
    bool FillImage(Texture& texture, std::uint8_t id,
                   const GxBpState::TextureUnit& unit) noexcept;
    std::int32_t FreeTexture() noexcept;
    bool TargetIntact(Texture& texture) noexcept;
    void Outdate(Texture& texture) noexcept;
    void Forget(std::size_t index) noexcept;
    void AddQuad(const GxPassQuad& quad, std::uint8_t texture, std::uint8_t sampler,
                 GxPassShade shade, bool opaque) noexcept;
    void DrawMark() noexcept;
    void DrawBars() noexcept;
    void AddFlat(std::int32_t x0, std::int32_t y0, std::int32_t x1, std::int32_t y1, std::uint32_t color, float z) noexcept;
    float Front() const noexcept;
    bool Copy(std::uint32_t command) noexcept;
    static bool Split(std::int32_t from, std::int32_t to, float start, float step,
                      std::uint32_t size, std::uint8_t wrap, Run* runs,
                      std::size_t& count) noexcept;

    GxPassBackend* backend_{};
    const GxBpState* state_{};
    void* memory_context_{};
    MemoryRead read_{};
    MemoryWrite write_{};
    bool drawing_{};
    std::uint32_t refused_{};
    bool keep_going_{}, mark_{};
    std::int32_t mark_x_{}, mark_y_{}, bar_health_{-1}, bar_energy_{-1};
    GxPassStats stats_{};

    // Version 9.1: 8192 were too few for the sandstorm in Mega Man 10.
#ifdef DR_TEST_QUADS
    static constexpr std::size_t kMaxQuads = DR_TEST_QUADS;
#else
    static constexpr std::size_t kMaxQuads = 32768u;
#endif
    static constexpr std::size_t kMaxBatches = 1024u, kMaxDepths = 64u;
    std::unique_ptr<GxPassQuad[]> quads_;
    std::unique_ptr<GxPassBatch[]> batches_;
    std::size_t quad_count_{}, batch_count_{};
    std::uint32_t pass_quads_{}, visible_{};
    bool palette_visible_{};
    std::array<float, kMaxDepths> depths_{};
    std::size_t depth_count_{};
    bool needs_depth_{};
    std::int32_t left_{}, top_{}, right_{}, bottom_{}; // what the pass touched
    struct Area { std::int32_t left{}, top{}, right{}, bottom{}; };
    Area spill_{}; // drawn outside the last copy and not cleared yet
    std::array<std::uint8_t, 4> clear_{};
    std::array<std::uint32_t, 256> copy_registers_{};

    // The state registers last judged, and the result.
    std::array<std::uint32_t, 10> judged_{};
    bool judged_valid_{}, judged_ok_{};
    GxPassShade shade_{};
    bool blend_{}, depth_test_{};
    GxScissor scissor_{};

    std::unique_ptr<Slot[]> slots_;
    std::array<std::uint16_t, 8192> buckets_{};
    std::uint32_t next_slot_{}, last_slot_{};
    std::uint32_t frame_{8u}, epoch_{1u};
    struct Palette { std::uint32_t words[8]{}; std::uint32_t serial{}; std::uint8_t format{}; };
    std::array<Palette, 512> palettes_{};
    std::uint32_t palette_serial_{}, palette_count_{};
    std::array<std::uint32_t, 16> palette_colors_{};
    std::uint32_t palette_words_[8]{};
    std::uint32_t palette_tlut_raw_{~0u};
    GxTlutLoad palette_load_{};
    bool palette_valid_{};

    std::array<Texture, GxPassBackend::kTextures> textures_{};
    std::uint32_t marks_{};
    enum class Shown : std::uint8_t { Nothing, Blank, Drawn } shown_{Shown::Nothing};
    std::array<std::uint8_t, 1024u * 4u * 8u> row_{};
    std::array<std::uint8_t, 160u * 64u> encoded_{};
};

} // namespace double_rock::gx
