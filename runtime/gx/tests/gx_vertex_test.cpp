#include "double_rock/gx_vertex.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>
#include <cstring>

namespace {
int failures = 0;
int triangles = 0;
double_rock::gx::GxTriangle last_triangle{};
void Check(bool ok, const char* name)
{
    if (ok) std::cout << "[PASS] " << name << '\n';
    else { std::cout << "[FAIL] " << name << '\n'; ++failures; }
}
void OnTriangle(void*, const double_rock::gx::GxTriangle& t) noexcept
{
    ++triangles;
    last_triangle = t;
}
void BeFloat(std::vector<std::uint8_t>& out, float f)
{
    std::uint32_t bits = 0;
    __builtin_memcpy(&bits, &f, sizeof(bits));
    out.push_back(static_cast<std::uint8_t>(bits >> 24u));
    out.push_back(static_cast<std::uint8_t>(bits >> 16u));
    out.push_back(static_cast<std::uint8_t>(bits >> 8u));
    out.push_back(static_cast<std::uint8_t>(bits));
}

struct TestGuestMemory {
    std::uint32_t base{};
    std::vector<std::uint8_t> bytes;
};

bool ReadTestGuestMemory(void* context, std::uint32_t address,
                         void* destination, std::size_t length)
{
    if (context == nullptr || (destination == nullptr && length != 0u))
        return false;
    auto* memory = static_cast<TestGuestMemory*>(context);
    if (address < memory->base) return false;
    const std::size_t offset = static_cast<std::size_t>(address - memory->base);
    if (offset > memory->bytes.size() || length > memory->bytes.size() - offset)
        return false;
    if (length != 0u) std::memcpy(destination, memory->bytes.data() + offset, length);
    return true;
}
}

int main()
{
    using namespace double_rock::gx;
    std::array<std::uint32_t, 256> cp{};
    cp[0x50] = 1u << 9u; // direct position
    cp[0x70] = 1u | (4u << 1u); // XYZ, F32

    GxEvent draw{};
    draw.type = GxEventType::Draw;
    draw.primitive = 0x90u;
    draw.vertex_count = 3u;
    draw.vertex_size = 12u;

    GxVertexDecoder decoder;
    decoder.SetTriangleCallback(nullptr, OnTriangle);
    Check(decoder.BeginDraw(draw, cp), "builds an immediate XYZ/F32 vertex layout");

    std::vector<std::uint8_t> payload;
    BeFloat(payload, 0.0f); BeFloat(payload, 0.0f); BeFloat(payload, 0.0f);
    BeFloat(payload, 1.0f); BeFloat(payload, 0.0f); BeFloat(payload, 0.0f);
    BeFloat(payload, 0.0f); BeFloat(payload, 1.0f); BeFloat(payload, 0.0f);
    Check(decoder.Feed(payload.data(), 13u, 0u, false),
          "accepts a draw payload split across FIFO writes");
    Check(decoder.Feed(payload.data() + 13u, payload.size() - 13u, 13u, true),
          "finishes split vertex payload without losing alignment");
    Check(triangles == 1, "assembles one triangle from three decoded vertices");
    Check(std::fabs(last_triangle.vertices[1].position[0] - 1.0f) < 0.0001f &&
          std::fabs(last_triangle.vertices[2].position[1] - 1.0f) < 0.0001f,
          "decodes big-endian F32 positions");
    Check(decoder.stats().vertices_decoded == 3u &&
          decoder.stats().triangles_emitted == 1u,
          "tracks decoded vertices and emitted triangles");

    cp = {};
    cp[0x50] = (1u << 9u) | (1u << 13u); // direct position + direct color0
    cp[0x70] = 1u | (4u << 1u) | (5u << 14u); // XYZ/F32 + RGBA8
    draw.vertex_count = 3u;
    draw.vertex_size = 16u;
    triangles = 0;
    Check(decoder.BeginDraw(draw, cp), "builds an XYZ/F32 plus RGBA8 layout");
    payload.clear();
    for (int i = 0; i < 3; ++i) {
        BeFloat(payload, static_cast<float>(i));
        BeFloat(payload, 0.0f);
        BeFloat(payload, 0.0f);
        payload.insert(payload.end(), {255u, 128u, 0u, 255u});
    }
    Check(decoder.Feed(payload.data(), payload.size(), 0u, true),
          "decodes immediate RGBA8 color attributes");
    Check((last_triangle.vertices[0].color_mask & 1u) != 0u &&
          last_triangle.vertices[0].colors[0][0] == 1.0f &&
          last_triangle.vertices[0].colors[0][3] == 1.0f,
          "normalizes RGBA8 channels");

    cp = {};
    cp[0x50] = 2u << 9u; // position index8
    cp[0x70] = 1u | (4u << 1u); // XYZ/F32
    cp[0xA0] = 0x1000u; // position array base
    cp[0xB0] = 12u;     // 3 * F32 stride
    draw.vertex_size = 1u;
    draw.vertex_count = 3u;
    TestGuestMemory indexed_memory{};
    indexed_memory.base = 0x1000u;
    BeFloat(indexed_memory.bytes, 0.0f); BeFloat(indexed_memory.bytes, 0.0f); BeFloat(indexed_memory.bytes, 0.0f);
    BeFloat(indexed_memory.bytes, 2.0f); BeFloat(indexed_memory.bytes, 0.0f); BeFloat(indexed_memory.bytes, 0.0f);
    BeFloat(indexed_memory.bytes, 0.0f); BeFloat(indexed_memory.bytes, 3.0f); BeFloat(indexed_memory.bytes, 0.0f);
    Check(!decoder.BeginDraw(draw, cp),
          "requires a guest-memory reader before indexed array fetch");
    Check(decoder.status() == GxVertexStatus::MissingGuestMemoryReader,
          "reports missing indexed-array memory reader");
    decoder.SetGuestMemoryReader(&indexed_memory, ReadTestGuestMemory);
    triangles = 0;
    Check(decoder.BeginDraw(draw, cp),
          "builds an indexed XYZ/F32 vertex layout with CP base and stride");
    payload = {0u, 1u, 2u};
    Check(decoder.Feed(payload.data(), payload.size(), 0u, true),
          "fetches index8 positions from guest vertex memory");
    Check(triangles == 1 &&
          std::fabs(last_triangle.vertices[1].position[0] - 2.0f) < 0.0001f &&
          std::fabs(last_triangle.vertices[2].position[1] - 3.0f) < 0.0001f,
          "decodes indexed position data in big-endian F32 format");

    cp[0x50] = 3u << 9u; // position index16
    draw.vertex_size = 2u;
    Check(decoder.BeginDraw(draw, cp), "builds an indexed16 position layout");
    payload = {0u, 2u, 0u, 1u, 0u, 0u};
    Check(decoder.Feed(payload.data(), payload.size(), 0u, true),
          "fetches index16 positions from guest vertex memory");
    Check(std::fabs(last_triangle.vertices[0].position[1] - 3.0f) < 0.0001f,
          "uses big-endian index16 values for array addressing");

    cp[0xB0] = 4u;
    Check(!decoder.BeginDraw(draw, cp),
          "rejects an array stride smaller than the fetched position element");
    Check(decoder.status() == GxVertexStatus::InvalidArrayLayout,
          "reports invalid CP vertex-array layout");

    cp = {};
    cp[0x50] = 1u << 9u;
    cp[0x70] = 1u | (4u << 1u);
    draw.vertex_size = 12u;
    draw.vertex_count = 3u;
    Check(decoder.BeginDraw(draw, cp), "reinitializes decoder for a new draw");
    payload.assign(36u, 0u);
    Check(!decoder.Feed(payload.data(), 12u, 4u, false),
          "rejects a nonsequential draw-payload offset");
    Check(decoder.status() == GxVertexStatus::InvalidDrawSequence,
          "reports invalid draw sequence");

    // XF position, normal, projection, and viewport path (Graphics Patch 04).
    cp = {};
    cp[0x50] = (1u << 0u) | (1u << 9u) | (1u << 11u); // PNMTXIDX + direct XYZ + direct normal
    cp[0x70] = 1u | (4u << 1u) | (4u << 10u); // XYZ/F32 position and normal/F32
    draw.vertex_count = 3u;
    draw.vertex_size = 25u; // matrix index + position(12) + normal(12)
    std::array<std::uint32_t, GxFifo::kXfRegisterCount> xf{};
    const auto FloatBits = [](float value) {
        std::uint32_t bits = 0u;
        std::memcpy(&bits, &value, sizeof(bits));
        return bits;
    };
    // Position matrix 0: scale (2,3,4), translate (10,20,30).
    const float position_matrix[12] = {
        2.0f, 0.0f, 0.0f, 10.0f,
        0.0f, 3.0f, 0.0f, 20.0f,
        0.0f, 0.0f, 4.0f, 30.0f
    };
    for (std::size_t i = 0u; i < 12u; ++i)
        xf[i] = FloatBits(position_matrix[i]);
    // Normal matrix 0 scales each normal component by two.
    for (std::size_t i = 0u; i < 9u; ++i)
        xf[0x400u + i] = FloatBits((i == 0u || i == 4u || i == 8u) ? 2.0f : 0.0f);
    // Orthographic projection coefficients and viewport registers.
    const float projection[6] = {1.5f, 0.5f, 2.0f, -1.0f, 0.25f, 0.75f};
    for (std::size_t i = 0u; i < 6u; ++i)
        xf[0x1020u + i] = FloatBits(projection[i]);
    xf[0x1026u] = 1u; // orthographic
    xf[0x101Au] = FloatBits(100.0f);
    xf[0x101Bu] = FloatBits(-100.0f);
    xf[0x101Cu] = FloatBits(2.0f);
    xf[0x101Du] = FloatBits(320.0f);
    xf[0x101Eu] = FloatBits(240.0f);
    xf[0x101Fu] = FloatBits(0.5f);
    decoder.SetXfRegisters(xf);
    triangles = 0;
    Check(decoder.BeginDraw(draw, cp), "builds a PNMTX-indexed position and normal layout");
    payload.clear();
    for (int i = 0; i < 3; ++i) {
        payload.push_back(0u); // PNMTXIDX selects matrix 0.
        BeFloat(payload, 1.0f); BeFloat(payload, 2.0f); BeFloat(payload, 3.0f);
        BeFloat(payload, 1.0f); BeFloat(payload, 0.0f); BeFloat(payload, 0.0f);
    }
    Check(decoder.Feed(payload.data(), payload.size(), 0u, true),
          "decodes vertices through the XF transform path");
    Check(triangles == 1 && last_triangle.vertices[0].has_eye_position &&
          std::fabs(last_triangle.vertices[0].eye_position[0] - 12.0f) < 0.0001f &&
          std::fabs(last_triangle.vertices[0].eye_position[1] - 26.0f) < 0.0001f &&
          std::fabs(last_triangle.vertices[0].eye_position[2] - 42.0f) < 0.0001f,
          "applies the selected 3x4 position matrix");
    Check(last_triangle.vertices[0].has_transformed_normal &&
          std::fabs(last_triangle.vertices[0].transformed_normal[0] - 2.0f) < 0.0001f,
          "applies the selected 3x3 normal matrix");
    Check(last_triangle.vertices[0].has_clip_position &&
          std::fabs(last_triangle.vertices[0].clip_position[0] - 18.5f) < 0.0001f &&
          std::fabs(last_triangle.vertices[0].clip_position[1] - 51.0f) < 0.0001f &&
          std::fabs(last_triangle.vertices[0].clip_position[2] - 11.25f) < 0.0001f,
          "applies the orthographic projection coefficients");
    Check(last_triangle.vertices[0].has_screen_position &&
          std::fabs(last_triangle.vertices[0].screen_position[0] - 2170.0f) < 0.001f &&
          std::fabs(last_triangle.vertices[0].screen_position[1] + 4860.0f) < 0.001f,
          "maps projected coordinates through XF viewport scale and origin");
    Check(decoder.stats().xf_vertices_transformed == 3u &&
          decoder.stats().xf_vertices_projected == 3u,
          "tracks XF transform and projection execution");

    // Without an uploaded position matrix, retain the object-space input rather
    // than fabricating a zeroed vertex. This is the defined startup fallback.
    cp = {};
    cp[0x50] = 1u << 9u;
    cp[0x70] = 1u | (4u << 1u);
    draw.vertex_size = 12u;
    decoder.SetXfRegisters({});
    Check(decoder.BeginDraw(draw, cp), "accepts a draw before the guest loads XF matrices");
    payload.clear();
    for (int i = 0; i < 3; ++i) {
        BeFloat(payload, 4.0f); BeFloat(payload, 5.0f); BeFloat(payload, 6.0f);
    }
    Check(decoder.Feed(payload.data(), payload.size(), 0u, true) &&
          last_triangle.vertices[0].has_eye_position &&
          std::fabs(last_triangle.vertices[0].eye_position[0] - 4.0f) < 0.0001f &&
          std::fabs(last_triangle.vertices[0].eye_position[2] - 6.0f) < 0.0001f,
          "preserves object-space positions while XF position memory is uninitialized");

    // DR-144: lines arrive as {start, end, end}; a strip shares its ends.
    const auto emitted = [&](std::uint8_t primitive) {
        const auto before = decoder.stats().triangles_emitted;
        draw.primitive = primitive;
        draw.vertex_count = 4u;
        payload.clear();
        for (int i = 0; i < 4; ++i) {
            BeFloat(payload, static_cast<float>(i)); BeFloat(payload, 0.0f); BeFloat(payload, 0.0f);
        }
        Check(decoder.BeginDraw(draw, cp) &&
              decoder.Feed(payload.data(), payload.size(), 0u, true), "decodes a line draw");
        return decoder.stats().triangles_emitted - before;
    };
    Check(emitted(0xA8u) == 2u && last_triangle.source_primitive == 0xA8u &&
          last_triangle.vertices[0].position[0] == 2.0f &&
          last_triangle.vertices[1].position[0] == 3.0f, "emits one line per vertex pair");
    Check(emitted(0xB0u) == 3u && last_triangle.vertices[0].position[0] == 2.0f,
          "emits connected line strip segments");

    if (failures != 0) {
        std::cout << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "GX vertex decoder tests passed\n";
    return 0;
}
