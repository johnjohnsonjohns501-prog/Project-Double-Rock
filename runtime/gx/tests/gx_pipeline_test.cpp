#include "double_rock/gx_pipeline.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>

namespace {
int failures = 0;
void Check(bool condition, const char* message)
{
    if (!condition) { ++failures; std::cerr << "[FAIL] " << message << '\n'; }
    else std::cout << "[PASS] " << message << '\n';
}
bool Near(float a, float b, float epsilon = 0.015f)
{
    return std::fabs(a - b) <= epsilon;
}

bool CopyFragment(void*, const double_rock::gx::GxFragment& fragment,
                  double_rock::gx::GxColor& output) noexcept
{
    output = fragment.color;
    return true;
}

bool ConstantFragment(void* context, const double_rock::gx::GxFragment&,
                      double_rock::gx::GxColor& output) noexcept
{
    output = *static_cast<const double_rock::gx::GxColor*>(context);
    return true;
}
}

int main()
{
    using namespace double_rock::gx;

    // TEV interpolate: D + A*(1-C) + B*C.
    GxTevContext tev{};
    tev.previous = {0.1f, 0.2f, 0.3f, 0.4f};
    tev.texture = {0.9f, 0.8f, 0.7f, 0.6f};
    tev.raster = {0.5f, 0.5f, 0.5f, 0.5f};
    GxTevStage stage{};
    stage.color_sources = {GxTevSource::Previous, GxTevSource::Texture,
                           GxTevSource::Raster, GxTevSource::Zero};
    stage.alpha_sources = {GxTevSource::Previous, GxTevSource::Texture,
                           GxTevSource::Raster, GxTevSource::Zero};
    Check(EvaluateTevStage(stage, tev), "TEV stage evaluates a four-source interpolation");
    Check(Near(tev.previous.r, 0.5f) && Near(tev.previous.g, 0.5f) &&
          Near(tev.previous.b, 0.5f) && Near(tev.previous.a, 0.5f),
          "TEV interpolation combines RGB and alpha independently");

    tev.previous = {0.8f, 0.7f, 0.6f, 0.5f};
    tev.konst = {0.2f, 0.2f, 0.2f, 0.2f};
    stage.color_sources = {GxTevSource::Zero, GxTevSource::Konst,
                           GxTevSource::One, GxTevSource::Previous};
    stage.alpha_sources = stage.color_sources;
    stage.color_operation = GxTevOperation::Subtract;
    stage.alpha_operation = GxTevOperation::Subtract;
    Check(EvaluateTevStage(stage, tev), "TEV subtract operation evaluates");
    Check(Near(tev.previous.r, 0.6f) && Near(tev.previous.a, 0.3f),
          "TEV subtract uses D minus interpolated A/B");

    tev.previous = {0.0f, 0.0f, 0.0f, 1.0f};
    stage.color_sources = {GxTevSource::One, GxTevSource::One,
                           GxTevSource::Zero, GxTevSource::Zero};
    stage.alpha_sources = stage.color_sources;
    stage.color_operation = GxTevOperation::Add;
    stage.alpha_operation = GxTevOperation::Add;
    stage.color_bias = GxTevBias::AddHalf;
    stage.color_scale = GxTevScale::Two;
    stage.alpha_bias = GxTevBias::Zero;
    stage.alpha_scale = GxTevScale::One;
    Check(EvaluateTevStage(stage, tev), "TEV bias and scale evaluate");
    Check(Near(tev.previous.r, 1.0f), "TEV result clamps after bias and scale");

    GxTevStage pipeline[2]{};
    pipeline[0].color_sources = {GxTevSource::Texture, GxTevSource::Texture,
                                 GxTevSource::Zero, GxTevSource::Zero};
    pipeline[0].alpha_sources = pipeline[0].color_sources;
    pipeline[0].destination = 1u;
    pipeline[1].color_sources = {GxTevSource::Register0, GxTevSource::Register0,
                                 GxTevSource::Zero, GxTevSource::Zero};
    pipeline[1].alpha_sources = pipeline[1].color_sources;
    pipeline[1].destination = 0u;
    tev.texture = {0.25f, 0.5f, 0.75f, 1.0f};
    Check(EvaluateTevPipeline(pipeline, 2u, tev), "TEV pipeline executes ordered stages");
    Check(Near(tev.previous.g, 0.5f) && Near(tev.previous.a, 1.0f),
          "TEV pipeline consumes intermediate register destinations");
    Check(!EvaluateTevPipeline(pipeline, 17u, tev), "TEV pipeline rejects more than 16 stages");

    // 2x2 RGBA texture: red, green / blue, white.
    const std::array<std::uint8_t, 16> texels{
        255,0,0,255, 0,255,0,255,
        0,0,255,255, 255,255,255,255};
    const GxTextureView texture{texels.data(), 2u, 2u, 8u};
    GxColor sample{};
    Check(SampleTexture(texture, 0.0f, 0.0f, GxWrapMode::Clamp,
                        GxWrapMode::Clamp, GxFilterMode::Nearest, sample) &&
          Near(sample.r, 1.0f) && Near(sample.g, 0.0f),
          "nearest texture sampling reads top-left texel");
    Check(SampleTexture(texture, 1.25f, 0.0f, GxWrapMode::Repeat,
                        GxWrapMode::Clamp, GxFilterMode::Nearest, sample) &&
          Near(sample.r, 1.0f), "repeat wrapping folds coordinates into texture");
    Check(SampleTexture(texture, 1.25f, 0.0f, GxWrapMode::Mirror,
                        GxWrapMode::Clamp, GxFilterMode::Nearest, sample) &&
          Near(sample.g, 1.0f), "mirror wrapping reflects coordinates");
    Check(SampleTexture(texture, 0.5f, 0.5f, GxWrapMode::Clamp,
                        GxWrapMode::Clamp, GxFilterMode::Bilinear, sample) &&
          Near(sample.r, 0.5f) && Near(sample.g, 0.5f) &&
          Near(sample.b, 0.5f), "bilinear filtering averages four texels");
    Check(!SampleTexture(texture, 0.0f, 0.0f, GxWrapMode::Clamp,
                         GxWrapMode::Clamp, static_cast<GxFilterMode>(9), sample),
          "texture sampler rejects invalid filter enum");

    constexpr std::uint32_t width = 8u, height = 8u;
    std::array<std::uint8_t, width * height * 4u> framebuffer{};
    std::array<float, width * height> depth{};
    depth.fill(1.0f);
    GxRasterTarget target{framebuffer.data(), depth.data(), width, height,
                          width * 4u, width};
    GxRasterState raster{};
    raster.depth_test = true;
    raster.depth_write = true;
    raster.depth_compare = GxDepthCompare::Less;
    const GxScreenVertex va{1.0f, 1.0f, 0.25f, 1.0f, {1,0,0,1}, 0,0};
    const GxScreenVertex vb{7.0f, 1.0f, 0.25f, 1.0f, {0,1,0,1}, 1,0};
    const GxScreenVertex vc{1.0f, 7.0f, 0.25f, 1.0f, {0,0,1,1}, 0,1};
    GxRasterStats raster_stats{};
    Check(RasterizeTriangle(va, vb, vc, target, raster, nullptr,
                            &CopyFragment, raster_stats),
          "CPU rasterizer accepts a valid triangle");
    Check(raster_stats.covered_pixels > 0u && raster_stats.shaded_pixels > 0u,
          "CPU rasterizer covers and shades triangle pixels");
    const std::size_t center = 2u * width + 2u;
    Check(framebuffer[center * 4u + 3u] != 0u && Near(depth[center], 0.25f),
          "CPU rasterizer writes color and depth");

    const std::uint64_t first_written = raster_stats.shaded_pixels;
    Check(RasterizeTriangle(va, vb, vc, target, raster, nullptr,
                            &CopyFragment, raster_stats),
          "CPU rasterizer accepts a repeated triangle");
    Check(raster_stats.depth_rejected == raster_stats.covered_pixels &&
          raster_stats.shaded_pixels == 0u,
          "depth test rejects fragments that are not nearer");
    (void)first_written;

    raster.depth_test = false;
    raster.depth_write = false;
    raster.alpha_blend = true;
    const GxColor translucent{1.0f, 0.0f, 0.0f, 0.5f};
    Check(RasterizeTriangle(va, vb, vc, target, raster,
                            const_cast<GxColor*>(&translucent),
                            &ConstantFragment, raster_stats),
          "CPU rasterizer supports fragment shader callback and blending");

    framebuffer.fill(0u);
    for (std::size_t pixel = 0u; pixel < width * height; ++pixel) {
        framebuffer[pixel * 4u + 2u] = 255u;
        framebuffer[pixel * 4u + 3u] = 255u;
    }
    raster.depth_test = false;
    raster.depth_write = false;
    raster.alpha_blend = true;
    raster.blend_source = GxBlendFactor::SourceAlpha;
    raster.blend_destination = GxBlendFactor::InverseSourceAlpha;
    raster.color_update = true;
    raster.alpha_update = true;
    const GxColor half_red{1.0f, 0.0f, 0.0f, 0.5f};
    Check(RasterizeTriangle(va, vb, vc, target, raster,
                            const_cast<GxColor*>(&half_red),
                            &ConstantFragment, raster_stats),
          "rasterizer applies source-alpha blend factors");
    Check(framebuffer[center * 4u] >= 127u && framebuffer[center * 4u] <= 128u &&
          framebuffer[center * 4u + 2u] >= 127u && framebuffer[center * 4u + 2u] <= 128u,
          "source-alpha blend combines source red with destination blue");

    raster.alpha_blend = false;
    raster.logic_op_enabled = true;
    raster.logic_op = GxLogicOp::Xor;
    framebuffer[center * 4u] = 0x0Fu;
    framebuffer[center * 4u + 1u] = 0x55u;
    framebuffer[center * 4u + 2u] = 0xAAu;
    const GxColor logic_source{0xF0 / 255.0f, 0x0F / 255.0f, 0xFF / 255.0f, 1.0f};
    Check(RasterizeTriangle(va, vb, vc, target, raster,
                            const_cast<GxColor*>(&logic_source),
                            &ConstantFragment, raster_stats),
          "rasterizer supports GX logic operation callback path");
    Check(framebuffer[center * 4u] == 0xFFu &&
          framebuffer[center * 4u + 1u] == 0x5Au &&
          framebuffer[center * 4u + 2u] == 0x55u,
          "GX XOR logic operation combines source and destination bytes");

    raster.logic_op_enabled = false;
    raster.color_update = false;
    raster.alpha_update = true;
    framebuffer[center * 4u] = 21u;
    framebuffer[center * 4u + 1u] = 22u;
    framebuffer[center * 4u + 2u] = 23u;
    const GxColor masked_source{1.0f, 1.0f, 1.0f, 0.25f};
    Check(RasterizeTriangle(va, vb, vc, target, raster,
                            const_cast<GxColor*>(&masked_source),
                            &ConstantFragment, raster_stats),
          "rasterizer accepts independent color and alpha update masks");
    Check(framebuffer[center * 4u] == 21u && framebuffer[center * 4u + 1u] == 22u &&
          framebuffer[center * 4u + 2u] == 23u && framebuffer[center * 4u + 3u] == 64u,
          "color update mask preserves RGB while alpha update remains enabled");

    raster.color_update = true;
    raster.alpha_update = true;
    raster.cull_back_faces = true;
    raster.cull_front_faces = false;
    raster.cull_all_faces = false;
    GxRasterStats culled_stats{};
    Check(RasterizeTriangle(va, vc, vb, target, raster, nullptr,
                            &CopyFragment, culled_stats) &&
          culled_stats.shaded_pixels == 0u,
          "back-face culling rejects the configured winding");
    raster.cull_back_faces = false;
    raster.cull_front_faces = true;
    Check(RasterizeTriangle(va, vb, vc, target, raster, nullptr,
                            &CopyFragment, culled_stats) &&
          culled_stats.shaded_pixels == 0u,
          "front-face culling rejects the opposite winding");
    raster.cull_front_faces = false;
    raster.cull_all_faces = true;
    Check(RasterizeTriangle(va, vb, vc, target, raster, nullptr,
                            &CopyFragment, culled_stats) &&
          culled_stats.shaded_pixels == 0u,
          "all-face culling rejects every triangle");

    raster.cull_all_faces = false;
    raster.depth_test = false;
    raster.depth_write = true;
    depth[center] = 1.0f;
    Check(RasterizeTriangle(va, vb, vc, target, raster, nullptr,
                            &CopyFragment, raster_stats) && Near(depth[center], 0.25f),
          "Z update remains active when Z comparison is disabled");

    GxRasterTarget invalid = target;
    invalid.color_stride_bytes = 1u;
    Check(!RasterizeTriangle(va, vb, vc, invalid, raster, nullptr,
                             &CopyFragment, raster_stats),
          "CPU rasterizer rejects undersized color stride");

    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "GX pipeline tests passed\n";
    return 0;
}
