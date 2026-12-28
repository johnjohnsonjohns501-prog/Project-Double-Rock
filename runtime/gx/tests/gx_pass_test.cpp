// Version 5.0: the pass recorder. Tiles that take the direct route have to give
// the same picture as when every corner is decoded and transformed.
#include "double_rock/gx_bp_state.hpp"
#include "double_rock/gx_pass.hpp"
#include "double_rock/gx_vertex.hpp"
#include "gx_pass_reference.hpp"

#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <vector>

using namespace double_rock::gx;

namespace {
int failures = 0;
void Check(bool ok, const char* name)
{
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++failures;
}

constexpr std::uint32_t kImage = 0x10000u, kPalette = 0x1000u;
std::vector<std::uint8_t> g_memory(0x40000u);
bool Read(void*, std::uint32_t address, void* to, std::size_t length)
{
    if (address > g_memory.size() || length > g_memory.size() - address) return false;
    std::memcpy(to, g_memory.data() + address, length);
    return true;
}
bool Write(void*, std::uint32_t address, const std::uint8_t* from, std::size_t length) noexcept
{
    if (address > g_memory.size() || length > g_memory.size() - address) return false;
    std::memcpy(g_memory.data() + address, from, length);
    return true;
}

struct Side {
    ReferenceBackend backend;
    GxPassRecorder recorder;
    GxVertexDecoder decoder;
    std::size_t direct{};
};
bool Quad(void* side, const GxVertex (&v)[4]) noexcept
{
    static_cast<Side*>(side)->recorder.SubmitQuad(v);
    return true;
}
std::size_t Tiles(void* context, const std::uint8_t* at, std::size_t count,
                  const GxTileView& view) noexcept
{
    auto* side = static_cast<Side*>(context);
    const std::size_t taken = side->recorder.SubmitTiles(at, count, view);
    side->direct += taken;
    return taken;
}

struct Scene {
    std::uint32_t cull{}, wrap{}; // wrap: s | t << 2
    bool modulate{}, odd{};       // odd: some rectangles are not plain tiles
    float move{};                 // added by the matrix
    std::size_t count{600u};
};

struct Outcome { bool same{}, refused{}; std::size_t direct{}, all{}; bool empty{}; };

Outcome Draw(const Scene& scene, std::uint32_t seed)
{
    std::mt19937 random(seed);
    const auto pick = [&](int low, int high) {
        return low + static_cast<int>(random() % static_cast<unsigned>(high - low + 1));
    };
    for (auto& byte : g_memory) byte = static_cast<std::uint8_t>(random());

    std::array<std::uint32_t, GxBpState::kRegisterCount> bp{};
    bp[0x00u] = 1u | scene.cull << 14u;
    bp[0x20u] = 342u | 342u << 12u;
    bp[0x21u] = (342u + 479u) | (342u + 639u) << 12u;
    bp[0x59u] = 171u | 171u << 10u;
    bp[0x28u] = 0x40u;
    bp[0x40u] = 0x17u;
    bp[0x41u] = 0x4BDu;
    bp[0xC0u] = scene.modulate ? 0x08F8AFu : 0x08FFF8u;
    bp[0xC1u] = scene.modulate ? 0x08F2F0u : 0x08FFC0u;
    bp[0xF3u] = 0x3F0000u;
    bp[0x80u] = scene.wrap;
    bp[0x88u] = 255u | 255u << 10u | 8u << 20u; // 256x256, C4
    bp[0x94u] = kImage >> 5u;
    bp[0x98u] = 2u << 10u;                      // RGB5A3 at TMEM 0
    const GxTlutLoad palette{kPalette, 0u, 16u};
    GxBpState state;
    state.Decode(bp, &palette, 1u);

    std::array<std::uint32_t, GxFifo::kXfRegisterCount> xf{};
    const auto put = [&](std::size_t at, float value) { std::memcpy(&xf[at], &value, 4u); };
    put(0u, 1.0f), put(5u, 1.0f), put(10u, 1.0f), put(3u, scene.move), put(7u, scene.move);
    put(11u, -5.0f);
    // A view like the games': 640x480, y down.
    put(0x1020u, 1.0f / 320.0f), put(0x1021u, -1.0f);
    put(0x1022u, -1.0f / 240.0f), put(0x1023u, 1.0f);
    put(0x1024u, -0.001f), put(0x1025u, -1.0f);
    xf[0x1026u] = 1u;
    put(0x101Au, 320.0f), put(0x101Bu, -240.0f), put(0x101Cu, 16777215.0f);
    put(0x101Du, 342.0f + 320.0f), put(0x101Eu, 342.0f + 240.0f), put(0x101Fu, 16777215.0f);

    std::array<std::uint32_t, 256> cp{};
    cp[0x50u] = 1u << 9u;
    cp[0x60u] = 1u;
    cp[0x70u] = 3u << 1u | 1u << 21u | 3u << 22u | 8u << 25u;

    std::vector<std::uint8_t> bytes;
    const auto word = [&](int value) {
        bytes.push_back(static_cast<std::uint8_t>(static_cast<unsigned>(value) >> 8u));
        bytes.push_back(static_cast<std::uint8_t>(value));
    };
    const std::size_t count = scene.count;
    for (std::size_t i = 0u; i < count; ++i) {
        int x = pick(0, 78) * 8 + pick(0, 7), y = pick(0, 58) * 8 + pick(0, 7), w = 8, h = 8;
        const bool out = scene.wrap != 0u && pick(0, 3) == 0;
        int u = pick(0, 31) * 8 + (out ? pick(-2, 2) * 256 : 0);
        int v = pick(0, 31) * 8 + (out ? pick(-2, 2) * 256 : 0);
        if (scene.odd && pick(0, 4) == 0) {
            switch (pick(0, 3)) {
            case 0: x = pick(-7, 0); break;
            case 1: y = 480 - pick(0, 7); break;
            case 2: w = h = 16, u = pick(0, 30) * 8, v = pick(0, 30) * 8; break;
            default: u = pick(0, 247), v = pick(0, 247); break;
            }
        }
        int u1 = u + w, v1 = v + h;
        if (pick(0, 2) == 0) std::swap(u, u1);
        if (pick(0, 2) == 0) std::swap(v, v1);
        word(x), word(y + h), word(u), word(v1);
        word(x), word(y), word(u), word(v);
        word(x + w), word(y), word(u1), word(v);
        word(x + w), word(y + h), word(u1), word(v1);
    }

    Outcome outcome;
    auto direct = std::make_unique<Side>(), plain = std::make_unique<Side>();
    for (Side* side : {direct.get(), plain.get()}) {
        side->recorder.Initialize(&side->backend, &state, nullptr, &Read, &Write);
        side->decoder.SetQuadCallback(side, &Quad);
        if (side == direct.get()) side->decoder.SetTileCallback(side, &Tiles);
        side->decoder.SetXfRegisters(xf);
        for (std::size_t from = 0u; from < bytes.size();) {
            // Several draws, each handed over in uneven pieces.
            const std::size_t size = std::min<std::size_t>(bytes.size() - from, 200u * 32u);
            GxEvent draw{};
            draw.type = GxEventType::Draw;
            draw.primitive = 0x80u;
            draw.vertex_count = static_cast<std::uint16_t>(size / 8u);
            draw.vertex_size = 8u;
            side->decoder.BeginDraw(draw, cp);
            for (std::size_t at = 0u; at < size;) {
                const std::size_t piece = std::min<std::size_t>(size - at, 1237u);
                side->decoder.Feed(bytes.data() + from + at, piece, at, at + piece == size);
                at += piece;
            }
            from += size;
        }
        const auto& r = bp;
        for (const std::uint8_t reg : {0x40u, 0x41u}) side->recorder.OnBpRegister(reg, r[reg]);
        side->recorder.OnBpRegister(0x4Au, 639u | 479u << 10u);
        side->recorder.OnBpRegister(0x51u, 0xFFFFFFu);
        side->recorder.OnBpRegister(0x52u, 1u << 14u | 1u << 11u);
        outcome.refused = outcome.refused || side->recorder.refused();
    }
    outcome.same = direct->backend.screen == plain->backend.screen &&
                   direct->recorder.stats().quads != 0u &&
                   direct->decoder.stats().vertices_decoded ==
                       plain->decoder.stats().vertices_decoded;
    outcome.empty = std::all_of(plain->backend.screen.begin(), plain->backend.screen.end(),
                                [](std::uint32_t c) { return (c & 0xFFFFFFu) == 0u; });
    outcome.direct = direct->direct;
    outcome.all = count;
    return outcome;
}
} // namespace

int main()
{
    const auto run = [](const char* name, const Scene& scene, bool all) {
        bool good = true;
        for (std::uint32_t seed = 1u; seed <= 4u; ++seed) {
            const Outcome o = Draw(scene, seed);
            // The first one waits for the matrix to be read, 15 are cut in two by
            // the pieces, and a moved scene has a few at the edge.
            const std::size_t rest = 16u + (scene.move != 0.0f ? 12u : 0u);
            const bool enough = all ? o.direct + rest >= o.all : o.direct > o.all / 4u;
            if (!o.same || o.refused || !enough || o.empty) {
                good = false;
                std::printf("  seed %u: same %d refused %d empty %d direct %zu of %zu\n", seed,
                            o.same, o.refused, o.empty, o.direct, o.all);
            }
        }
        Check(good, name);
    };
    Scene scene;
    run("tiles taken directly give the picture of the general path", scene, true);
    scene.wrap = 1u | 2u << 2u;
    run("tiles beyond a repeating and mirroring texture", scene, true);
    scene.modulate = true;
    run("tiles multiplied by a colour", scene, true);
    scene = {};
    scene.odd = true;
    run("clipped, larger and unaligned rectangles fall back in order", scene, false);
    scene = {};
    scene.move = 3.0f;
    run("tiles moved by the matrix", scene, true);

    // Version 9.1: more than 8192 rectangles in one pass, as in a sandstorm. That
    // used to refuse the picture. And more than there is room for at all: some are
    // left out, but the picture still counts.
    scene = {};
    scene.count = 20000u;
    {
        const Outcome o = Draw(scene, 11u);
        Check(o.same && !o.refused && !o.empty, "twenty thousand rectangles in one pass");
    }
    scene.count = 40000u;
    {
        const Outcome o = Draw(scene, 12u);
        Check(!o.refused && !o.empty, "too many rectangles do not refuse the picture");
    }

    // Culling: one winding is drawn, the other is not, alike on both routes.
    scene = {};
    bool alike = true, drawn[3]{};
    for (std::uint32_t cull = 1u; cull <= 2u; ++cull) {
        scene.cull = cull;
        const Outcome o = Draw(scene, 9u);
        drawn[cull] = !o.empty;
        alike = alike && !o.refused && (o.same || o.empty) && (o.empty == (o.direct == 0u));
    }
    Check(alike && drawn[1] != drawn[2], "culling agrees between both routes");

    // Version 7: something not covered, in a texture drawn before the picture's
    // first copy to the display. The picture has to end, refused, and the next
    // one has to be drawn. It used to stay refused for ever: a frozen screen.
    {
        auto state = std::make_unique<GxBpState>();
        auto backend = std::make_unique<ReferenceBackend>();
        auto recorder = std::make_unique<GxPassRecorder>();
        Check(recorder->Initialize(backend.get(), state.get(), nullptr, Read, Write),
              "recorder starts");
        const auto copy = [&](std::uint32_t command) {
            recorder->OnBpRegister(0x40u, 0x17u);
            recorder->OnBpRegister(0x41u, 0x18u);
            recorder->OnBpRegister(0x4Au, 639u | 479u << 10u);
            recorder->OnBpRegister(0x51u, 0xFFFFFFu);
            recorder->OnBpRegister(0x52u, command | 1u << 11u);
        };
        const auto picture = [&](bool bad) {
            if (bad) recorder->SubmitTriangle(GxTriangle{});
            (void)recorder->OnBpRegister(0x45u, 2u); // after the texture
            copy(1u << 14u);
            const bool complete = recorder->OnBpRegister(0x45u, 2u);
            const bool refused = recorder->refused();
            if (complete) recorder->BeginPicture();
            return complete ? (refused ? 2 : 1) : 0;
        };
        Check(picture(false) == 1, "a picture is complete");
        Check(picture(true) == 2, "a refused picture is complete as well");
        Check(picture(false) == 1 && picture(false) == 1, "and does not refuse those after it");
        recorder->SubmitTriangle(GxTriangle{});
        recorder->Forget();
        Check(!recorder->refused() && picture(false) == 1, "a new start is possible at any time");
        // Version 11: left out by itself, and every picture is shown.
        recorder->SetKeepGoing(true);
        const auto before = recorder->stats().refused;
        bool all = true;
        for (int i = 0; i < 20; ++i) all = all && picture(i % 3 != 0) == 1;
        Check(all && recorder->stats().refused > before, "a picture goes on without what is not covered");
        // A copy out of the ordinary is still a picture.
        recorder->OnBpRegister(0x49u, 5u);
        Check(picture(false) == 1 && picture(true) == 1, "so does an unusual copy");
        recorder->OnBpRegister(0x49u, 0u);
    }
    return failures == 0 ? 0 : 1;
}
