#include "double_rock/gx_bp_state.hpp"
#include "double_rock/gx_fragment_pipeline.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {
unsigned failures = 0u;

void Check(bool condition, const char* message)
{
    if (condition)
        std::printf("[PASS] %s\n", message);
    else {
        std::printf("[FAIL] %s\n", message);
        ++failures;
    }
}

struct GuestTextureMemory {
    std::array<std::uint8_t, 32> bytes{};
    std::array<std::uint8_t, 512> palette{};
    std::uint32_t base{0x1000u};
    std::uint32_t palette_base{0x2000u};
    std::uint64_t reads{};
    std::uint64_t palette_reads{};
};

bool ReadGuest(void* context, std::uint32_t address,
               void* destination, std::size_t length)
{
    if (context == nullptr || destination == nullptr)
        return false;
    auto* memory = static_cast<GuestTextureMemory*>(context);
    if (address == memory->base && length == memory->bytes.size()) {
        std::memcpy(destination, memory->bytes.data(), length);
        ++memory->reads;
        return true;
    }
    if (address == memory->palette_base && length == memory->palette.size()) {
        std::memcpy(destination, memory->palette.data(), length);
        ++memory->palette_reads;
        return true;
    }
    return false;
}

} // namespace

int main()
{
    using namespace double_rock::gx;

    std::array<std::uint32_t, GxBpState::kRegisterCount> bp{};
    bp[0x00u] = 0u; // one TEV stage
    bp[0x28u] = 0u; // raster channel 0, no texture
    bp[0xC0u] = 0x0008000Au; // D=RASC, clamp, ADD
    bp[0xC1u] = 0x00080050u; // D=RASA, clamp, ADD

    GxBpState state;
    state.Decode(bp);
    GxFragmentPipeline pipeline;
    pipeline.Configure(&state, nullptr, nullptr);
    GxFragment fragment{};
    fragment.color = {0.2f, 0.4f, 0.6f, 0.8f};
    GxColor output{};
    Check(pipeline.Shade(fragment, output) &&
          output.r > 0.19f && output.r < 0.21f &&
          output.g > 0.39f && output.g < 0.41f &&
          output.b > 0.59f && output.b < 0.61f &&
          output.a > 0.79f && output.a < 0.81f,
          "BP-driven TEV stage passes raster color and alpha to PREV");

    bp.fill(0u);
    bp[0x00u] = 0u;
    bp[0x28u] = 0x40u; // texture map 0, coordinate 0, texture enabled
    bp[0x80u] = 0u;    // clamp + nearest
    bp[0x88u] = (4u << 20u) | (3u << 10u) | 3u; // 4x4 RGB565
    bp[0x94u] = 0x80u; // guest address 0x1000 (address shifted by five)
    bp[0xC0u] = 0x00080008u; // D=TEXC, clamp, ADD
    bp[0xC1u] = 0x00080040u; // D=TEXA, clamp, ADD
    state.Decode(bp);

    GuestTextureMemory memory{};
    memory.bytes[0] = 0xF8u; // RGB565 red pixel at tile (0,0)
    memory.bytes[1] = 0x00u;
    pipeline.Configure(&state, &memory, &ReadGuest);
    fragment = {};
    fragment.texcoords[0] = {0.125f, 0.125f};
    Check(pipeline.Shade(fragment, output) &&
          output.r > 0.98f && output.g < 0.02f &&
          output.b < 0.02f && output.a > 0.98f,
          "nearest RGB565 guest texture sampling feeds the TEV stage");
    Check(memory.reads == 1u && pipeline.stats().tile_cache_misses == 1u,
          "texture tile is fetched once and retained in the bounded cache");

    Check(pipeline.Shade(fragment, output) && memory.reads == 1u,
          "repeated texel access reuses the decoded tile cache");

    // Configure a linear minification filter while keeping nearest magnification.
    // The first sample is magnified; the second carries a footprint > 1 texel.
    memory.bytes[2] = 0x07u;
    memory.bytes[3] = 0xE0u; // RGB565 green at (1,0)
    bp[0x80u] = (6u << 5u); // linear minification + linear mip selection
    state.Decode(bp);
    pipeline.Configure(&state, &memory, &ReadGuest);
    fragment = {};
    fragment.texcoords[0] = {0.25f, 0.125f};
    fragment.texcoord_ddx[0] = {0.01f, 0.0f};
    Check(pipeline.Shade(fragment, output) && output.g > 0.98f && output.r < 0.02f,
          "magnification uses the separate nearest magnification filter");
    fragment.texcoord_ddx[0] = {1.0f, 0.0f};
    Check(pipeline.Shade(fragment, output) && output.r > 0.45f &&
          output.g > 0.45f && output.b < 0.02f,
          "minification uses linear spatial filtering from screen derivatives");
    Check(pipeline.stats().base_level_mipmap_fallbacks != 0u,
          "mipmapped minification is explicitly counted as a base-level fallback");

    // C8 tile index 2 resolves through a 256-entry RGB565 TLUT at TMEM
    // offset 0x155. The palette is fetched from guest memory once and cached.
    bp[0x88u] = (9u << 20u) | (3u << 10u) | 3u; // 4x4 C8
    bp[0x98u] = 0x155u | (1u << 10u); // RGB565 TLUT at TMEM offset 0x155
    memory.bytes.fill(0u);
    memory.bytes[0] = 2u;
    memory.palette.fill(0u);
    memory.reads = 0u;
    memory.palette_reads = 0u;
    memory.palette[4] = 0x07u;
    memory.palette[5] = 0xE0u; // palette entry 2 = RGB565 green
    const GxTlutLoad tlut_load{memory.palette_base, 0x155u, 256u};
    state.Decode(bp, &tlut_load, 1u);
    pipeline.Configure(&state, &memory, &ReadGuest);
    fragment = {};
    fragment.texcoords[0] = {0.125f, 0.125f};
    Check(pipeline.Shade(fragment, output) && output.g > 0.98f &&
          output.r < 0.02f && output.b < 0.02f && output.a > 0.98f,
          "C8 texture indices resolve through the guest RGB565 TLUT");
    Check(memory.reads == 1u && memory.palette_reads == 1u &&
          pipeline.stats().tile_cache_misses == 1u,
          "indexed texture and palette data are fetched once into bounded caches");

    if (failures != 0u) {
        std::printf("%u failure(s)\n", failures);
        return 1;
    }
    std::puts("GX fragment pipeline tests passed");
    return 0;
}
