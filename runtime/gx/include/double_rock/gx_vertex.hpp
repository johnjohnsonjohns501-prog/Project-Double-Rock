#pragma once

#include "double_rock/gx_fifo.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace double_rock::gx {

enum class GxVertexStatus : std::uint8_t {
    Ok = 0,
    InvalidArgument,
    InvalidDrawSequence,
    UnsupportedIndexedAttribute,
    MissingGuestMemoryReader,
    IndexedFetchFailed,
    InvalidArrayLayout,
    UnsupportedComponentFormat,
    UnsupportedColorFormat,
    VertexLayoutMismatch,
    VertexPayloadOverflow
};

struct GxVertex {
    std::array<float, 3> position{};
    std::array<float, 3> normal{};
    std::array<float, 3> binormal{};
    std::array<float, 3> tangent{};
    // XF output stages. position remains the decoded object-space attribute.
    std::array<float, 3> eye_position{};
    std::array<float, 4> clip_position{};
    std::array<float, 3> screen_position{};
    std::array<float, 3> transformed_normal{};
    std::array<std::array<float, 4>, 2> colors{};
    std::array<std::array<float, 2>, 8> texcoords{};
    bool has_position{};
    bool has_normal{};
    bool has_binormal_tangent{};
    bool has_position_matrix_index{};
    bool has_eye_position{};
    bool has_clip_position{};
    bool has_screen_position{};
    bool has_transformed_normal{};
    std::uint8_t position_matrix_index{};
    std::uint8_t color_mask{};
    std::uint8_t texcoord_mask{};
};

// Lines (source primitive 0xA8 or 0xB0) arrive as {start, end, end}; the
// rasterizer widens them, because the width is a BP register. DR-144.
struct GxTriangle {
    std::array<GxVertex, 3> vertices{};
    std::uint8_t source_primitive{};
};

// A whole quad, before it is split into triangles. False: split it as usual.
using GxQuadCallback = bool (*)(void* context, const GxVertex (&vertices)[4]) noexcept;

// Version 5.0: rectangles of 8-byte vertices (x, y, s, t as signed 16 bits) in a
// flat view, still as the game sent them. The arithmetic is that of the general
// path, step by step, so both put every corner in the same place.
struct GxTileView {
    float position_scale{}, texture_scale{};
    float scale_x{}, move_x{}, scale_y{}, move_y{}, eye_z{};
    std::array<float, 6> projection{}, viewport{};
    float X(float x) const noexcept {
        const float eye = scale_x * (x * position_scale) + move_x;
        return viewport[3] + viewport[0] * (eye * projection[0] + projection[1]);
    }
    float Y(float y) const noexcept {
        const float eye = scale_y * (y * position_scale) + move_y;
        return viewport[4] + viewport[1] * (eye * projection[2] + projection[3]);
    }
    float Z() const noexcept {
        return viewport[5] + viewport[2] * (eye_z * projection[4] + projection[5]);
    }
};
// Takes as many of the 32-byte rectangles as it can, from the first on.
using GxTileCallback = std::size_t (*)(void* context, const std::uint8_t* rectangles,
                                       std::size_t count, const GxTileView& view) noexcept;

using GxTriangleCallback = void (*)(void* context,
                                    const GxTriangle& triangle) noexcept;

struct GxVertexDecoderStats {
    std::uint64_t draws{};
    std::uint64_t vertices_decoded{};
    std::uint64_t triangles_emitted{};
    std::uint64_t xf_vertices_transformed{};
    std::uint64_t xf_vertices_projected{};
    std::uint64_t xf_uninitialized_matrices{};
    std::uint64_t xf_invalid_matrix_indices{};
    std::uint64_t unsupported_draws{};
};

// Decodes GX immediate-mode vertex payloads and assembles triangle primitives.
// Indexed attributes are rejected explicitly until Patch 03 supplies array
// base/stride lookup against GuestMemory.
class GxVertexDecoder {
public:
    static constexpr std::size_t kMaxVertexBytes = 128u;
    using GuestMemoryRead = bool (*)(void* context, std::uint32_t address,
                                    void* destination, std::size_t length);

    void Reset() noexcept;
    void SetTriangleCallback(void* context,
                             GxTriangleCallback callback) noexcept;
    void SetQuadCallback(void* context, GxQuadCallback callback) noexcept;
    void SetTileCallback(void* context, GxTileCallback callback) noexcept {
        tile_context_ = context;
        tile_callback_ = callback;
    }
    void SetGuestMemoryReader(void* context, GuestMemoryRead reader) noexcept;
    void SetXfRegisters(
        const std::array<std::uint32_t, GxFifo::kXfRegisterCount>& registers) noexcept;
    bool BeginDraw(const GxEvent& draw,
                   const std::array<std::uint32_t, 256>& cp) noexcept;
    bool Feed(const std::uint8_t* bytes, std::size_t length,
              std::size_t draw_offset, bool final_chunk) noexcept;

    GxVertexStatus status() const noexcept { return status_; }
    const GxVertexDecoderStats& stats() const noexcept { return stats_; }

private:
    enum class AttributeKind : std::uint8_t {
        Position, Normal, Color0, Color1, TexCoord
    };
    struct Attribute {
        AttributeKind kind{};
        std::uint8_t index{};
        std::uint8_t components{};
        std::uint8_t format{};
        std::uint8_t shift{};
        std::uint8_t bytes_per_component{};
        std::uint16_t offset{};
        std::uint16_t byte_size{};       // bytes consumed in the FIFO vertex record
        std::uint16_t data_size{};       // bytes fetched from the guest vertex array
        std::uint16_t array_stride{};
        std::uint8_t array_id{};
        std::uint8_t index_size{};
        std::uint8_t index_count{1u};
        std::uint32_t array_base{};
        bool indexed{};
    };

    bool BuildLayout(const std::array<std::uint32_t, 256>& cp) noexcept;
    bool DecodeVertex(const std::uint8_t* bytes, GxVertex& vertex) noexcept;
    void ApplyXfTransform(GxVertex& vertex) noexcept;
    bool FetchIndexedAttribute(const Attribute& attribute,
                               const std::uint8_t* index_bytes,
                               std::uint8_t* destination) noexcept;
    void AcceptVertex(const GxVertex& vertex) noexcept;
    void AcceptQuadVertex() noexcept; // the next of quad_
    void EmitTriangle(const GxVertex& a, const GxVertex& b,
                      const GxVertex& c) noexcept;
    void Fail(GxVertexStatus status) noexcept;

    std::array<Attribute, 12> attributes_{};
    std::array<std::uint32_t, GxFifo::kXfRegisterCount> xf_registers_{};
    std::uint16_t position_matrix_index_offset_{0xFFFFu};
    // The position matrix last used, valid until the next SetXfRegisters.
    static constexpr std::uint32_t kNoMatrix = 0xFFFFFFFFu;
    std::uint32_t position_matrix_base_{kNoMatrix};
    std::array<float, 12> position_matrix_{};
    bool position_matrix_finite_{};
    bool position_matrix_has_data_{};
    // Projection and viewport, read from XF by the first vertex of a draw.
    struct View {
        bool read{}, projected{}, orthographic{}, placed{};
        std::array<float, 6> projection{};
        std::array<float, 6> viewport{};
    };
    View view_{};
    void ReadView() noexcept;
    std::size_t attribute_count_{};
    std::uint16_t vertex_size_{};
    std::uint16_t vertex_count_{};
    std::uint16_t vertices_seen_{};
    std::array<std::uint32_t, 6> layout_key_{}; // what attributes_ were built from
    bool layout_reusable_{};
    std::array<std::uint8_t, kMaxVertexBytes> vertex_bytes_{};
    std::size_t vertex_bytes_used_{};
    std::size_t expected_offset_{};
    bool draw_active_{};
    std::uint8_t primitive_{};
    std::uint8_t draw_vat_{};
    GxVertexStatus status_{GxVertexStatus::Ok};
    GxVertexDecoderStats stats_{};
    GxVertex first_{};
    GxVertex previous_{};
    GxVertex previous2_{};
    GxVertex quad_[4]{};
    std::uint8_t primitive_vertices_{};
    std::uint32_t strip_triangles_{};
    void* callback_context_{};
    GxTriangleCallback callback_{};
    bool TileView(GxTileView& view) noexcept;
    void* tile_context_{};
    GxTileCallback tile_callback_{};
    void* quad_context_{};
    GxQuadCallback quad_callback_{};
    void* memory_context_{};
    GuestMemoryRead memory_reader_{};
};

} // namespace double_rock::gx
