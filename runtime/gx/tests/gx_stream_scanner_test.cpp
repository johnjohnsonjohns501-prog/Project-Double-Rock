#include "double_rock/gx_byte_ring.hpp"
#include "double_rock/gx_fifo.hpp"
#include "double_rock/gx_stream_scanner.hpp"

#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <thread>
#include <vector>

using namespace double_rock::gx;

namespace {
int failures = 0;
void Check(bool condition, const char* label)
{
    std::printf("[%s] %s\n", condition ? "PASS" : "FAIL", label);
    if (!condition) ++failures;
}

struct Seen {
    struct Range { std::uint32_t address, bytes; };
    std::vector<Range> uses, palettes;
    std::vector<bool> finishes;
    bool Uses(std::uint32_t address, std::uint32_t bytes) const {
        for (const Range& r : uses) if (r.address == address && r.bytes == bytes) return true;
        return false;
    }
};
GxStreamScanner::Sink SinkFor(Seen& seen)
{
    return {&seen,
        [](void* c, std::uint32_t a, std::uint32_t b) noexcept { static_cast<Seen*>(c)->uses.push_back({a, b}); },
        [](void* c, std::uint32_t a, std::uint32_t b) noexcept { static_cast<Seen*>(c)->palettes.push_back({a, b}); },
        [](void* c, bool known) noexcept { static_cast<Seen*>(c)->finishes.push_back(known); },
        nullptr};
}
using Bytes = std::vector<std::uint8_t>;
void Be32(Bytes& out, std::uint32_t v) { for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<std::uint8_t>(v >> s)); }
void Bp(Bytes& out, std::uint32_t reg, std::uint32_t v) { out.push_back(0x61u); Be32(out, reg << 24u | v); }
void Cp(Bytes& out, std::uint8_t reg, std::uint32_t v) { out.push_back(0x08u); out.push_back(reg); Be32(out, v); }
void Draw(Bytes& out, unsigned count, unsigned size)
{
    out.push_back(0x80u);
    out.push_back(static_cast<std::uint8_t>(count >> 8u));
    out.push_back(static_cast<std::uint8_t>(count));
    for (unsigned i = 0; i < count * size; ++i) out.push_back(0x61u); // looks like a command
}
void Texture(Bytes& out, std::uint32_t address, std::uint32_t w, std::uint32_t h, std::uint32_t format)
{
    Bp(out, 0x00u, 0u);          // one stage
    Bp(out, 0x28u, 0x40u);       // map 0, enabled
    Bp(out, 0x88u, (w - 1u) | (h - 1u) << 10u | format << 20u);
    Bp(out, 0x94u, address >> 5u);
}

void TestScanner()
{
    GxFifo fifo;
    fifo.Reset();
    Seen seen;
    auto scanner = std::make_unique<GxStreamScanner>();
    scanner->Reset(SinkFor(seen), fifo);
    Bytes s;
    Cp(s, 0x50u, 1u << 9u); // direct position
    Cp(s, 0x70u, 1u | 4u << 1u); // xyz float: 12 bytes
    Texture(s, 0x00100000u, 256u, 244u, 5u);
    Draw(s, 4u, 12u);
    Bp(s, 0x45u, 2u);
    scanner->Feed(s.data(), s.size());
    Check(!scanner->broken() && scanner->draws() == 1u && seen.finishes.size() == 1u && seen.finishes[0],
          "scanner follows a draw whose vertices look like commands");
    Check(seen.uses.size() == 1u && seen.Uses(0x00100000u, 124928u), "scanner reports the texture of a draw");

    s.clear(); seen = {};
    Draw(s, 4u, 12u);
    Draw(s, 4u, 12u);
    scanner->Feed(s.data(), s.size());
    Check(seen.uses.size() == 1u, "a texture is reported again for the next picture, and once");

    // A copy of 240 lines to it: the four lines behind belong to the game.
    s.clear(); seen = {};
    Bp(s, 0x4Au, 255u | 239u << 10u);
    Bp(s, 0x4Bu, 0x00100000u >> 5u);
    Bp(s, 0x4Du, 2048u >> 5u);
    Bp(s, 0x52u, 5u << 4u);
    Draw(s, 4u, 12u);
    scanner->Feed(s.data(), s.size());
    Check(seen.uses.size() == 2u && seen.uses[0].bytes == 122880u && seen.uses[1].bytes == 122880u,
          "only the copied part of a copied texture is in use");

    s.clear(); seen = {};
    Bp(s, 0x64u, 0x00200000u >> 5u);
    Bp(s, 0x65u, 16u << 10u);
    scanner->Feed(s.data(), s.size());
    Check(seen.palettes.size() == 1u && seen.palettes[0].address == 0x00200000u &&
          seen.palettes[0].bytes == 512u, "scanner reports a palette load");

    s.clear(); seen = {};
    Cp(s, 0x50u, 2u << 9u); // position through an 8-bit index
    Draw(s, 3u, 1u);
    Bp(s, 0x45u, 2u);
    Bp(s, 0x45u, 2u);
    scanner->Feed(s.data(), s.size());
    Check(seen.finishes.size() == 2u && !seen.finishes[0] && seen.finishes[1],
          "indexed vertices make only that picture's memory unknown");
    const std::uint8_t bad = 0x07u;
    scanner->Feed(&bad, 1u);
    Check(scanner->broken(), "an unknown command stops the scanner like the executor");
}

// Random valid streams in random pieces: the scanner and the executor must
// agree on every draw and every finish.
void TestAgainstExecutor()
{
    std::mt19937 random(5u);
    bool agree = true;
    for (int round = 0; round < 200 && agree; ++round) {
        GxFifo fifo;
        fifo.Reset();
        Seen seen;
        auto scanner = std::make_unique<GxStreamScanner>();
        scanner->Reset(SinkFor(seen), fifo);
        Bytes s;
        std::array<std::uint32_t, 256> cp{};
        for (int i = 0; i < 200; ++i) {
            switch (random() % 8u) {
            case 0: { const std::uint32_t v = 1u << 9u | (random() & 1u) << 13u; cp[0x50] = v; Cp(s, 0x50u, v); break; }
            case 1: { const std::uint32_t v = random() & 1u; cp[0x60] = v; Cp(s, 0x60u, v); break; }
            case 2: { const std::uint32_t v = random() & 0x01FFFFFFu; cp[0x70] = v; Cp(s, 0x70u, v); break; }
            case 3: { const unsigned n = random() % 20u; s.push_back(0x10u); s.push_back(0u); s.push_back(static_cast<std::uint8_t>(n)); s.push_back(0x10u); s.push_back(0u);
                      for (unsigned k = 0; k <= n; ++k) { Be32(s, random()); }
                      break; }
            case 4: Bp(s, 0x45u, random() & 3u); break;
            case 5: Bp(s, 0xFEu, random() & 0xFFFFFFu); Bp(s, 0x80u + random() % 64u, random() & 0xFFFFFFu); break;
            case 6: s.push_back(random() % 2u ? 0x00u : 0x48u); break;
            default: if (cp[0x50] != 0u) Draw(s, random() % 40u, GxFifo::VertexSize(cp, 0u)); break;
            }
        }
        for (std::size_t at = 0u; at < s.size();) {
            const std::size_t part = std::min<std::size_t>(1u + random() % 9u, s.size() - at);
            scanner->Feed(s.data() + at, part);
            agree = agree && fifo.Feed(s.data() + at, part);
            at += part;
        }
        agree = agree && !scanner->broken() && fifo.stats().draw_commands == scanner->draws() &&
                fifo.stats().draw_done_requests == scanner->draw_dones();
    }
    Check(agree, "scanner and executor agree on 200 random streams");
}

void TestRing()
{
    auto ring = std::make_unique<GxByteRing>();
    Check(ring->Allocate(), "ring allocates");
    ring->Reset();
    constexpr std::uint32_t kTotal = 20u << 20u;
    bool same = true;
    std::thread reader([&] {
        std::uint32_t at = 0u;
        while (at < kTotal) {
            const std::uint8_t* bytes = nullptr;
            const std::uint32_t n = std::min<std::uint32_t>(ring->Peek(bytes), 4096u);
            for (std::uint32_t i = 0u; i < n; ++i)
                same = same && bytes[i] == static_cast<std::uint8_t>((at + i) * 7u + ((at + i) >> 11u));
            ring->Pop(n);
            at += n;
            if (n == 0u) std::this_thread::yield();
        }
    });
    std::mt19937 random(9u);
    for (std::uint32_t at = 0u; at < kTotal;) {
        std::uint8_t part[64];
        const std::uint32_t n = std::min<std::uint32_t>(1u + random() % 64u, kTotal - at);
        for (std::uint32_t i = 0u; i < n; ++i)
            part[i] = static_cast<std::uint8_t>((at + i) * 7u + ((at + i) >> 11u));
        while (!ring->Push(part, n)) std::this_thread::yield();
        at += n;
    }
    ring->Publish();
    reader.join();
    Check(same, "20 MB pass between two threads unchanged");
}

void TestPaletteMemory()
{
    GxFifo fifo;
    fifo.Reset();
    std::vector<std::uint8_t> main_memory(512u, 0x11u);
    Check(fifo.SetPaletteReader(&main_memory, [](void* c, std::uint32_t, void* out, std::size_t n) {
        std::memcpy(out, static_cast<std::vector<std::uint8_t>*>(c)->data(), n);
        return true;
    }), "palette memory allocates");
    Bytes s;
    Bp(s, 0x64u, 0x1000u >> 5u);
    Bp(s, 0x65u, 16u << 10u | 3u);
    Bp(s, 0x98u, 3u);
    fifo.Feed(s.data(), s.size());
    main_memory.assign(512u, 0x22u); // the game changes its copy afterwards
    std::array<GxTlutLoad, GxFifo::kTextureUnitCount> active{};
    std::uint8_t byte = 0u;
    Check(fifo.ActiveTlutLoads(active) == 1u && active[0].source_address == GxFifo::kTmemBase + 3u * 512u &&
          fifo.ReadTmem(active[0].source_address + 511u, &byte, 1u) && byte == 0x11u,
          "a loaded palette keeps the colours it was loaded with");
    Check(!fifo.ReadTmem(GxFifo::kTmemBase + GxFifo::kTmemBytes - 1u, &byte, 2u),
          "palette memory refuses reads past its end");
}
} // namespace

int main()
{
    TestScanner();
    TestAgainstExecutor();
    TestRing();
    TestPaletteMemory();
    std::printf("%d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
