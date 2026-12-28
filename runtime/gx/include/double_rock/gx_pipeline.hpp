#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace double_rock::gx {

struct GxColor {
    float r{};
    float g{};
    float b{};
    float a{1.0f};
};

enum class GxTevSource : std::uint8_t {
    Previous = 0,
    Texture,
    Raster,
    Konst,
    Register0,
    Register1,
    Register2,
    Zero,
    One,
    Half
};

enum class GxTevOperation : std::uint8_t { Add = 0, Subtract };
enum class GxTevBias : std::uint8_t { Zero = 0, AddHalf, SubtractHalf };
enum class GxTevScale : std::uint8_t { One = 0, Two, Four, Half };

struct GxTevStage {
    // A, B, C, D order. RGB and alpha can select independent sources.
    std::array<GxTevSource, 4> color_sources{
        GxTevSource::Previous, GxTevSource::Texture,
        GxTevSource::Raster, GxTevSource::Previous};
    std::array<GxTevSource, 4> alpha_sources{
        GxTevSource::Previous, GxTevSource::Texture,
        GxTevSource::Raster, GxTevSource::Previous};
    GxTevOperation color_operation{GxTevOperation::Add};
    GxTevOperation alpha_operation{GxTevOperation::Add};
    GxTevBias color_bias{GxTevBias::Zero};
    GxTevBias alpha_bias{GxTevBias::Zero};
    GxTevScale color_scale{GxTevScale::One};
    GxTevScale alpha_scale{GxTevScale::One};
    bool clamp{true};
    // 0 writes PREV; 1..3 write REG0..REG2.
    std::uint8_t destination{};
};

struct GxTevContext {
    GxColor previous{};
    GxColor texture{};
    GxColor raster{};
    GxColor konst{};
    std::array<GxColor, 3> registers{};
};

bool EvaluateTevStage(const GxTevStage& stage, GxTevContext& context) noexcept;
bool EvaluateTevPipeline(const GxTevStage* stages, std::size_t stage_count,
                          GxTevContext& context) noexcept;

enum class GxWrapMode : std::uint8_t { Clamp = 0, Repeat, Mirror };
enum class GxFilterMode : std::uint8_t { Nearest = 0, Bilinear };

struct GxTextureView {
    const std::uint8_t* rgba8{};
    std::uint32_t width{};
    std::uint32_t height{};
    std::size_t stride_bytes{};
};

bool SampleTexture(const GxTextureView& texture, float s, float t,
                   GxWrapMode wrap_s, GxWrapMode wrap_t,
                   GxFilterMode filter, GxColor& output) noexcept;

struct GxScreenVertex {
    float x{};
    float y{};
    float z{};
    float inverse_w{1.0f};
    GxColor color{};
    float s{};
    float t{};
    GxColor color1{};
    std::array<std::array<float, 2>, 8> texcoords{};
};

struct GxFragment {
    std::uint32_t x{};
    std::uint32_t y{};
    float depth{};
    GxColor color{};
    float s{};
    float t{};
    GxColor color1{};
    std::array<std::array<float, 2>, 8> texcoords{};
    std::array<std::array<float, 2>, 8> texcoord_ddx{};
    std::array<std::array<float, 2>, 8> texcoord_ddy{};
};

using GxFragmentShader = bool (*)(void* context, const GxFragment& fragment,
                                  GxColor& output) noexcept;

enum class GxDepthCompare : std::uint8_t {
    Never = 0, Less, Equal, LessEqual, Greater, NotEqual, GreaterEqual, Always
};

enum class GxBlendFactor : std::uint8_t {
    Zero = 0, One, SourceColor, InverseSourceColor,
    SourceAlpha, InverseSourceAlpha, DestinationAlpha, InverseDestinationAlpha
};

enum class GxLogicOp : std::uint8_t {
    Clear = 0, And, AndReverse, Copy, AndInverted, Noop, Xor, Or,
    Nor, Equivalence, Invert, OrReverse, CopyInverted, OrInverted, Nand, Set
};

struct GxRasterState {
    bool depth_test{true};
    bool depth_write{true};
    bool alpha_blend{};
    bool blend_subtract{};
    GxBlendFactor blend_source{GxBlendFactor::SourceAlpha};
    GxBlendFactor blend_destination{GxBlendFactor::InverseSourceAlpha};
    bool logic_op_enabled{};
    GxLogicOp logic_op{GxLogicOp::Copy};
    bool color_update{true};
    bool alpha_update{true};
    bool cull_back_faces{};
    bool cull_front_faces{};
    bool cull_all_faces{};
    GxDepthCompare depth_compare{GxDepthCompare::LessEqual};
};

struct GxRasterTarget {
    std::uint8_t* rgba8{};
    float* depth{};
    std::uint32_t width{};
    std::uint32_t height{};
    std::size_t color_stride_bytes{};
    std::size_t depth_stride_floats{};
    // Inclusive scissor rectangle in target coordinates. The default covers
    // any target; an empty rectangle (right < left) draws nothing.
    std::int32_t scissor_left{0};
    std::int32_t scissor_top{0};
    std::int32_t scissor_right{0x7FFFFFFF};
    std::int32_t scissor_bottom{0x7FFFFFFF};
};

struct GxRasterStats {
    std::uint64_t candidate_pixels{};
    std::uint64_t covered_pixels{};
    std::uint64_t depth_rejected{};
    std::uint64_t shaded_pixels{};
    std::uint64_t shader_rejected_pixels{};
    std::uint64_t color_write_suppressed_pixels{};
    std::uint64_t alpha_write_suppressed_pixels{};
    std::uint64_t zero_rgb_fragments{};
    std::uint64_t nonzero_rgb_fragments{};
    std::uint64_t color_pixels_changed{};
    std::uint64_t alpha_pixels_changed{};
    std::uint64_t pixels_changed{};
};

// Small deterministic CPU reference rasterizer. It is useful for validating
// GX coverage/depth/shader semantics and as a fallback; it is not the final
// New 3DS accelerated renderer.
bool DepthPass(float incoming, float stored, GxDepthCompare compare) noexcept;

bool RasterizeTriangle(const GxScreenVertex& a, const GxScreenVertex& b,
                       const GxScreenVertex& c, const GxRasterTarget& target,
                       const GxRasterState& state, void* shader_context,
                       GxFragmentShader shader, GxRasterStats& stats) noexcept;

} // namespace double_rock::gx
