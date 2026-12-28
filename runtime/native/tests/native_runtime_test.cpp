#include "double_rock/native_runtime.hpp"
#include "double_rock/exception_runtime.hpp"
#include "double_rock/new3ds_input.hpp"

#include <cstdint>
#include <iostream>
#include <vector>

namespace double_rock::runtime {
struct NativeRuntimeSessionTestAccess {
    static bool ValidateMm9DvdNewContextEntry(
        const GuestMemory& memory, const ppc::PPCState& state,
        std::string& error) {
        return NativeRuntimeSession::ValidateMm9DvdNewContextEntry(
            memory, state, error);
    }
    static bool SeedMm9DvdContextPool(GuestMemory& memory,
                                      std::string& error) {
        return NativeRuntimeSession::SeedMm9DvdContextPool(memory, error);
    }
    static bool DispatchMm9BtaInit(ppc::PPCState& state, void* context,
                                   std::string& error) {
        return NativeRuntimeSession::DispatchMm9BtaInit(state, context, error);
    }
    static bool DispatchMm9CacheLoop(ppc::PPCState& state, void* context,
                                     std::string& error) {
        return NativeRuntimeSession::DispatchMm9CacheLoop(state, context, error);
    }
    static bool DispatchMm9KpadRead(ppc::PPCState& state, void* context,
                                    std::string& error) {
        return NativeRuntimeSession::DispatchMm9KpadRead(state, context, error);
    }
    static bool DispatchMm9WpadProbe(ppc::PPCState& state, void* context,
                                     std::string& error) {
        return NativeRuntimeSession::DispatchMm9WpadProbe(state, context, error);
    }
    static bool DispatchMm9DrawOrderLoop(ppc::PPCState& state, void* context,
                              std::string& error) {
        return NativeRuntimeSession::DispatchMm9DrawOrderLoop(state, context, error);
    }
    static bool DispatchMm9LayerLoop(ppc::PPCState& state, void* context,
                              std::string& error) {
        return NativeRuntimeSession::DispatchMm9LayerLoop(state, context, error);
    }
    static bool DispatchMm9SpriteLoop(ppc::PPCState& state, void* context,
                              std::string& error) {
        return NativeRuntimeSession::DispatchMm9SpriteLoop(state, context, error);
    }
    static bool DispatchMm9PaletteLoop(ppc::PPCState& state, void* context,
                              std::string& error) {
        return NativeRuntimeSession::DispatchMm9PaletteLoop(state, context, error);
    }
    static bool DispatchMm9SaveGprs(ppc::PPCState& state, void* context,
                              std::string& error) {
        return NativeRuntimeSession::DispatchMm9SaveGprs(state, context, error);
    }
    static bool DispatchMm9RestoreGprs(ppc::PPCState& state, void* context,
                              std::string& error) {
        return NativeRuntimeSession::DispatchMm9RestoreGprs(state, context, error);
    }
    static bool DispatchMoveLoop(ppc::PPCState& state, void* context,
                                 std::string& error) {
        return NativeRuntimeSession::DispatchMoveLoop(state, context, error);
    }
    static bool DispatchByteCopyLoop(ppc::PPCState& state, void* context,
                              std::string& error) {
        return NativeRuntimeSession::DispatchByteCopyLoop(state, context, error);
    }
    static bool DispatchLockMutex(ppc::PPCState& state, void* context,
                              std::string& error) {
        return NativeRuntimeSession::DispatchLockMutex(state, context, error);
    }
    static bool DispatchUnlockMutex(ppc::PPCState& state, void* context,
                              std::string& error) {
        return NativeRuntimeSession::DispatchUnlockMutex(state, context, error);
    }
    static bool DispatchMm9ByteFillLoop(ppc::PPCState& state, void* context,
                              std::string& error) {
        return NativeRuntimeSession::DispatchMm9ByteFillLoop(state, context, error);
    }
    static bool DispatchMm9UncompressLz(ppc::PPCState& state, void* context,
                                        std::string& error) {
        return NativeRuntimeSession::DispatchMm9UncompressLz(state, context, error);
    }
    static bool DispatchMm9DcZeroRange(ppc::PPCState& state, void* context,
                                       std::string& error) {
        return NativeRuntimeSession::DispatchMm9DcZeroRange(state, context, error);
    }
    static bool DispatchMm9AveI2cWrite(ppc::PPCState& state, void* context,
                                       std::string& error) {
        return NativeRuntimeSession::DispatchMm9AveI2cWrite(state, context, error);
    }
    static bool DispatchMm9HomeButtonBootstrap(ppc::PPCState& state,
                                                void* context,
                                                std::string& error) {
        return NativeRuntimeSession::DispatchMm9HomeButtonBootstrap(
            state, context, error);
    }
    static bool IsMm9InterruptHandlerTableReady(
        const GuestMemory& memory, std::uint32_t& table_base) {
        return NativeRuntimeSession::IsMm9InterruptHandlerTableReady(
            memory, table_base);
    }
    static void SetMm9Profile(NativeRuntimeSession& session) {
        session.title_profile_ = NativeTitleProfile::Mm9Wr9e;
    }
    static GuestMemory& Memory(NativeRuntimeSession& session) {
        return session.memory_;
    }
};
} // namespace double_rock::runtime

namespace {
int failures = 0;
void Check(bool condition, const char* label) {
    if (!condition) {
        ++failures;
        std::cerr << "[FAIL] " << label << '\n';
    } else {
        std::cout << "[PASS] " << label << '\n';
    }
}
void PutBE32(std::vector<std::uint8_t>& bytes, std::size_t offset,
             std::uint32_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value >> 24);
    bytes[offset + 1u] = static_cast<std::uint8_t>(value >> 16);
    bytes[offset + 2u] = static_cast<std::uint8_t>(value >> 8);
    bytes[offset + 3u] = static_cast<std::uint8_t>(value);
}
std::vector<std::uint8_t> TinyDol() {
    std::vector<std::uint8_t> bytes(0x104u, 0u);
    PutBE32(bytes, 0x00u, 0x100u);       // text file offset
    PutBE32(bytes, 0x48u, 0x80004000u);  // text load address
    PutBE32(bytes, 0x90u, 4u);           // one instruction
    PutBE32(bytes, 0xE0u, 0x80004000u);  // entry point
    PutBE32(bytes, 0x100u, 0x4E800020u);// blr
    return bytes;
}
}

int main() {
    {   // DR-143: host clock scaling keeps the exact long-run rate.
        using double_rock::runtime::ScaleHostClock;
        const std::uint32_t ratio = static_cast<std::uint32_t>(
            ((60750000ull << 32u) + 134055928ull) / 268111856ull);
        std::uint32_t fraction = 0u;
        std::uint64_t ticks = 0u, sum = 0u;
        for (std::uint32_t step = 1u; ticks + step <= 268111856ull * 10u;
             step = step * 5u % 9973u + 1u) {
            sum += ScaleHostClock(step, ratio, fraction);
            ticks += step;
        }
        const std::uint64_t expected = ticks * 60750000ull / 268111856ull;
        Check(sum + 1u >= expected && sum <= expected + 1u,
              "small host-clock steps accumulate to the exact guest timebase");
        fraction = 0u;
        const std::uint64_t large = ScaleHostClock(268111856ull * 100u, ratio, fraction);
        Check(large + 10u >= 6075000000ull && large <= 6075000010ull,
              "a host-clock step above 32 bits scales correctly");
    }
    {   // DR-143: cache-maintenance loops keep only their register effects.
        double_rock::ppc::PPCState state{};
        std::string e;
        state.pc = 0x800F0520u; state.gpr[3] = 0x90001000u; state.ctr = 48u;
        state.cr = 0x12345678u; state.lr = 0x80001234u;
        Check(double_rock::runtime::NativeRuntimeSessionTestAccess::
                  DispatchMm9CacheLoop(state, nullptr, e) &&
              state.gpr[3] == 0x90001600u && state.ctr == 0u &&
              state.pc == 0x800F052Cu && state.cr == 0x12345678u &&
              state.lr == 0x80001234u,
              "cache-loop hook advances r3, clears CTR and continues after bdnz");
    }
    {   // DR-143: the DCZeroRange hook must match the original dcbz loop.
        using double_rock::runtime::NativeRuntimeSession;
        using double_rock::runtime::NativeRuntimeSessionTestAccess;
        const std::uint32_t cases[][2] = {
            {0x90000000u, 0u}, {0x90000000u, 1u}, {0x90000000u, 32u},
            {0x90000010u, 32u}, {0x9000001Fu, 33u}, {0x90000FE0u, 0x2040u}};
        bool same = true;
        for (const auto& c : cases) {
            std::string e;
            NativeRuntimeSession session;
            auto& memory = NativeRuntimeSessionTestAccess::Memory(session);
            double_rock::runtime::GuestMemory reference;
            const auto ram = double_rock::runtime::RegionKind::Ram;
            same = same && memory.MapRegion(0x90000000u, 0x8000u, ram, e) &&
                   reference.MapRegion(0x90000000u, 0x8000u, ram, e);
            for (std::uint32_t at = 0u; at < 0x8000u; at += 4u) {
                (void)memory.Write32(0x90000000u + at, 0xA5A5A5A5u);
                (void)reference.Write32(0x90000000u + at, 0xA5A5A5A5u);
            }
            double_rock::ppc::PPCState state{};
            state.pc = 0x800F0590u; state.lr = 0x80001234u;
            state.gpr[3] = c[0]; state.gpr[4] = c[1]; state.gpr[5] = 0x55u;
            state.ctr = 77u; state.cr = 0x81234567u; state.xer = 0x80000000u;
            // Reference: the PPC instructions, one at a time.
            std::uint32_t r3 = c[0], r4 = c[1], r5 = 0x55u, ctr = 77u;
            const std::uint32_t cr = 0x01234567u | 0x10000000u |
                                     (r4 != 0u ? 0x40000000u : 0x20000000u);
            if (r4 != 0u) {
                r5 = r3 & 31u; r4 = (r4 + r5 + 31u) >> 5u; ctr = r4;
                do { same = same && reference.ZeroCacheBlock32(r3); r3 += 32u; }
                while (--ctr != 0u);
            }
            same = same && NativeRuntimeSessionTestAccess::DispatchMm9DcZeroRange(
                               state, &session, e) &&
                   state.gpr[3] == r3 && state.gpr[4] == r4 &&
                   state.gpr[5] == r5 && state.ctr == ctr && state.cr == cr &&
                   state.pc == 0x80001234u;
            for (std::uint32_t at = 0u; at < 0x8000u; at += 4u) {
                std::uint32_t x = 1u, y = 2u;
                same = same && memory.Read32(0x90000000u + at, x) &&
                       reference.Read32(0x90000000u + at, y) && x == y;
            }
        }
        Check(same, "DCZeroRange hook matches the guest loop's memory and registers");
        NativeRuntimeSession unmapped;
        double_rock::ppc::PPCState state{};
        std::string e;
        state.gpr[3] = 0x90000000u; state.gpr[4] = 64u;
        Check(!NativeRuntimeSessionTestAccess::DispatchMm9DcZeroRange(
                  state, &unmapped, e) && !e.empty(),
              "DCZeroRange hook rejects unmapped memory");
    }
    {   // DR-144: the pad reaches the game as one sideways Wii Remote.
        using namespace double_rock::runtime;
        NativeRuntimeSession session;
        auto& memory = NativeRuntimeSessionTestAccess::Memory(session);
        std::string e;
        bool ok = memory.MapAddressWindow(0x90000000u, 0x1000u, RegionKind::Ram, e);
        const auto word = [&](std::uint32_t at) {
            std::uint32_t value = 0xDEADu;
            ok = memory.Read32(at, value) && ok;
            return value;
        };
        const auto call = [&](bool read, std::uint32_t channel) {
            double_rock::ppc::PPCState state{};
            state.gpr[3] = channel; state.gpr[4] = 0x90000100u;
            state.gpr[5] = 16u; state.lr = 0x80001234u;
            ok = (read ? NativeRuntimeSessionTestAccess::DispatchMm9KpadRead(state, &session, e)
                       : NativeRuntimeSessionTestAccess::DispatchMm9WpadProbe(state, &session, e)) &&
                 state.pc == 0x80001234u && ok;
            return state.gpr[3];
        };
        Check(call(false, 0u) == 0xFFFFFFFFu && word(0x90000100u) == 0xFDu &&
              call(true, 0u) == 0u && ok, "no pad means no Wii Remote");
        WiiPadState pad{};
        pad.connected = true;
        pad.buttons = 0x0100u | 0x0008u;  // A and up
        session.SetWiiPadState(0u, pad);
        Check(call(false, 0u) == 0u && word(0x90000100u) == 0u &&
              call(false, 1u) == 0xFFFFFFFFu && call(true, 1u) == 0u && ok,
              "WPADProbe reports one core remote on channel 0");
        Check(call(true, 0u) == 1u && word(0x90000100u) == 0x102u &&
              word(0x90000104u) == 0x102u && word(0x90000108u) == 0u && ok,
              "KPADRead maps A to 2 and up to the sideways direction");
        pad.buttons = 0x0200u;
        pad.stick_x = 0u;
        session.SetWiiPadState(0u, pad);
        Check(call(true, 0u) == 1u && word(0x90000100u) == 0x208u &&
              word(0x90000104u) == 0x208u && word(0x90000108u) == 0x102u && ok,
              "KPADRead reports presses, releases and the stick");
        // DR-150: a tap that starts and ends between two reads.
        pad = WiiPadState{};
        pad.connected = true;
        session.SetWiiPadState(0u, pad);
        Check(call(true, 0u) == 1u && word(0x90000100u) == 0u && ok,
              "KPADRead reports released buttons");
        const auto tap = [&]() {
            pad.buttons = 0x0100u;
            session.SetWiiPadState(0u, pad);
            pad.buttons = 0u;
            session.SetWiiPadState(0u, pad);
        };
        tap();
        Check(call(true, 0u) == 1u && word(0x90000100u) == 0x100u &&
              word(0x90000104u) == 0x100u && word(0x90000108u) == 0u && ok,
              "a tap between two reads is reported once");
        tap();
        Check(call(true, 0u) == 1u && word(0x90000104u) == 0x100u &&
              word(0x90000108u) == 0x100u && ok,
              "a second tap right after it is reported as a new press");
        Check(call(true, 0u) == 1u && word(0x90000100u) == 0u &&
              word(0x90000104u) == 0u && word(0x90000108u) == 0x100u &&
              call(true, 0u) == 1u && word(0x90000108u) == 0u && ok,
              "a reported tap is then released and not repeated");
    }
    {   // DR-150: the draw-order hooks against the guest's own step-by-step walk.
        using double_rock::runtime::NativeRuntimeSession;
        using Access = double_rock::runtime::NativeRuntimeSessionTestAccess;
        using double_rock::runtime::RegionKind;
        NativeRuntimeSession session;
        auto& memory = Access::Memory(session);
        std::string e;
        bool ok = memory.MapAddressWindow(0x80200000u, 0x200000u, RegionKind::Ram, e);
        std::uint32_t seed = 99u;
        const auto random = [&seed](std::uint32_t limit) {
            seed = seed * 1664525u + 1013904223u;
            return (seed >> 8u) % limit;
        };
        const auto word = [&](std::uint32_t at) {
            std::uint32_t value = 0u;
            ok = memory.Read32(at, value) && ok;
            return value;
        };
        const auto put = [&](std::uint32_t at, std::uint32_t value) {
            ok = memory.Write32(at, value) && ok;
        };
        constexpr std::uint32_t kRegisters = 0x80210000u, kSprites = 0x80220000u;
        // Straight from the guest code, one layer or sprite at a time.
        const auto layer_draws = [&](std::uint32_t layer, std::uint32_t priority) {
            const std::uint32_t control = word(0x80281E48u + layer * 4u);
            if (((word(kRegisters) >> 8u) & (control & 0xFu)) == 0u) return false;
            std::uint16_t order = 0u;
            ok = memory.Read16(kRegisters + (control >> 4u) * 2u + 8u, order) && ok;
            return (order & 3u) == priority;
        };
        const auto sprite_draws = [&](std::uint32_t at, std::uint32_t line,
                                      std::uint32_t priority) {
            const std::uint32_t a = word(at), b = word(at + 4u);
            if ((a & 3u) != priority) return false;
            const std::uint32_t rotated = (b << 11u) | (b >> 21u); // rlwinm by 11
            const std::uint32_t top = (b >> 22u) - (rotated & 0x400u);
            return line - top < (1u << (((a >> 5u) & 7u) + 3u)); // subf r5,r5,r24
        };
        put(0x80301280u + 0x40u, kRegisters);
        bool order_same = true, layers_same = true, sprites_same = true;
        unsigned found = 0u, ended = 0u;
        for (unsigned round = 0u; round < 60u; ++round) {
            put(kRegisters, (random(3u) == 0u ? random(16u) : 0u) << 8u);
            for (std::uint32_t i = 0u; i < 4u; ++i) {
                put(kRegisters + 8u + i * 4u, random(0x10000u) << 16u | random(0x10000u));
                put(0x80281E48u + i * 4u, (random(4u) << 4u) | (1u << random(4u)));
            }
            const std::uint32_t count = random(12u);
            for (std::uint32_t i = 0u; i < count; ++i) {
                put(kSprites + i * 8u, (random(8u) << 5u) | random(32u));
                // Heights reach 1024 lines; keep most sprites small.
                if (random(4u) != 0u) put(kSprites + i * 8u, random(4u) | (random(3u) << 5u));
                put(kSprites + i * 8u + 4u, (random(1024u) << 22u) | random(1u << 22u));
            }
            put(0x8037C428u + 0x80Cu, kSprites);
            put(0x8037C428u + 0x808u, kSprites + count * 8u);
            for (unsigned start = 0u; start < 40u; ++start) {
                const std::uint32_t line = random(224u), priority = random(4u);
                std::uint32_t l = line, p = priority;
                const auto draws = [&]() {
                    for (std::uint32_t i = 0u; i < 4u; ++i)
                        if (layer_draws(i, p)) return true;
                    for (std::uint32_t i = 0u; i < count; ++i)
                        if (sprite_draws(kSprites + i * 8u, l, p)) return true;
                    return false;
                };
                while (l < 224u && !draws()) {
                    if (p == 0u) { p = 3u; ++l; } else --p;
                }
                put(0x803B9308u, 7u);
                double_rock::ppc::PPCState state{};
                state.gpr[31] = line; state.gpr[30] = priority;
                order_same = Access::DispatchMm9DrawOrderLoop(state, &session, e) && order_same;
                order_same = state.gpr[31] == l &&
                             word(0x803B9308u) == (l == line ? 7u : 0u) && order_same;
                if (l < 224u) {
                    ++found;
                    order_same = state.gpr[30] == p && state.gpr[3] == l &&
                                 state.gpr[4] == p && state.lr == 0x800E734Cu &&
                                 state.pc == 0x800E6CF8u && order_same;
                } else {
                    ++ended;
                    order_same = state.gpr[30] == 0xFFFFFFFFu &&
                                 state.pc == 0x800E736Cu && order_same;
                }

                const std::uint32_t from = random(4u);
                std::int32_t layer = static_cast<std::int32_t>(from);
                while (layer >= 0 && !layer_draws(static_cast<std::uint32_t>(layer), priority))
                    --layer;
                state = {};
                state.gpr[31] = 0x80301280u; state.gpr[24] = priority;
                state.gpr[25] = from; state.gpr[28] = 1000u; state.gpr[29] = 1000u;
                state.gpr[30] = 0x80281E48u + from * 4u;
                layers_same = Access::DispatchMm9LayerLoop(state, &session, e) && layers_same;
                const std::uint32_t skipped = from - static_cast<std::uint32_t>(layer);
                layers_same = state.gpr[25] == static_cast<std::uint32_t>(layer) &&
                    state.gpr[28] == 1000u - skipped * 4u && state.gpr[29] == 1000u - skipped &&
                    state.gpr[30] == 0x80281E48u + static_cast<std::uint32_t>(layer) * 4u &&
                    state.pc == (layer < 0 ? 0x800E6DF0u : 0x800E6D5Cu) && layers_same;
                if (layer >= 0)
                    layers_same = state.gpr[7] == kRegisters &&
                                  state.gpr[3] == word(state.gpr[30]) && layers_same;

                std::uint32_t i = random(count + 1u);
                state = {};
                state.gpr[24] = line; state.gpr[25] = priority;
                state.gpr[27] = kSprites + i * 8u; state.gpr[28] = i * 0x20u;
                state.gpr[30] = 0x8037C428u;
                while (i < count && !sprite_draws(kSprites + i * 8u, line, priority)) ++i;
                sprites_same = Access::DispatchMm9SpriteLoop(state, &session, e) &&
                    state.gpr[27] == kSprites + i * 8u && state.gpr[28] == i * 0x20u &&
                    state.pc == (i < count ? 0x800E7B20u : 0x800E7BACu) && sprites_same;
            }
        }
        Check(order_same && ok && found > 100u && ended > 100u,
              "the draw-order hook stops at the same step as the guest walk");
        Check(layers_same && ok, "the layer hook stops at the same layer");
        Check(sprites_same && ok, "the sprite hook stops at the same sprite");

        for (std::uint32_t i = 0u; i < 32u; ++i)
            put(0x80230000u + i * 4u, random(0x10000u) << 16u | random(0x10000u));
        double_rock::ppc::PPCState state{};
        state.gpr[8] = 0x80240000u; state.gpr[10] = 0x80230000u;
        state.gpr[29] = 16u; state.gpr[30] = 3u;
        bool palettes = Access::DispatchMm9PaletteLoop(state, &session, e) &&
            state.pc == 0x800E8194u && state.gpr[28] == 3u && state.gpr[5] == 0x600u &&
            state.gpr[10] == 0x80230060u;
        for (std::uint32_t i = 0u; i < 48u; ++i) {
            std::uint16_t in = 0u, out = 0u;
            ok = memory.Read16(0x80230000u + i * 2u, in) &&
                 memory.Read16(0x80240000u + (i / 16u) * 0x200u + (i % 16u) * 2u, out) && ok;
            palettes = out == (i % 16u == 0u ? 0u : ((in >> 1u) | 0x8000u)) && palettes;
        }
        Check(palettes && ok, "the palette hook converts rows as the guest does");

        state = {};
        for (std::uint32_t i = 0u; i < 32u; ++i) state.gpr[i] = 0x1000u + i;
        state.gpr[11] = 0x80250100u; state.lr = 0x80001234u;
        state.pc = 0x80182674u + 12u * 4u;  // _savegpr_26
        bool saved = Access::DispatchMm9SaveGprs(state, &session, e) &&
            state.pc == 0x80001234u && word(0x802500E8u) == 0x101Au &&
            word(0x802500FCu) == 0x101Fu && word(0x802500E4u) == 0u;
        for (std::uint32_t i = 12u; i < 32u; ++i) state.gpr[i] = 0u;
        state.pc = 0x801826C0u + 12u * 4u;  // _restgpr_26
        saved = Access::DispatchMm9RestoreGprs(state, &session, e) &&
            state.pc == 0x80001234u && state.gpr[25] == 0u && saved;
        for (std::uint32_t i = 26u; i < 32u; ++i) saved = state.gpr[i] == 0x1000u + i && saved;
        Check(saved && ok, "register save and restore hooks round-trip r26-r31");

        state = {};
        state.gpr[3] = 0x1ABu; state.gpr[4] = state.gpr[7] = 0x80260FF5u; state.ctr = 3u;
        const bool filled = Access::DispatchMm9ByteFillLoop(state, &session, e) &&
            state.pc == 0x8009BF74u && state.gpr[6] == 0x80261005u &&
            state.gpr[7] == 0x8026100Du && state.gpr[8] == 24u && state.ctr == 0u &&
            word(0x80260FF2u) == 0xABu && word(0x80260FF5u) == 0xABABABABu &&
            word(0x80261009u) == 0xABABABABu && word(0x8026100Du) == 0u;
        Check(filled && ok, "the byte-fill hook fills exactly the guest's range");

        // DR-152: byte copies, up and down, overlapping and across pages.
        std::vector<std::uint8_t> model(0x3000u);
        bool copied = true;
        for (std::uint32_t round = 0u; round < 400u && copied; ++round) {
            for (std::uint32_t i = 0u; i < model.size(); i += 4u)
                put(0x80270000u + i, random(0x10000u) << 16u | random(0x10000u));
            for (std::uint32_t i = 0u; i < model.size(); ++i)
                ok = memory.Read8(0x80270000u + i, model[i]) && ok;
            const bool up = (round & 1u) != 0u;
            const std::uint32_t length = 1u + random(round < 200u ? 40u : 0x1400u);
            const std::uint32_t from = random(0x3000u - length);
            const std::uint32_t to = round % 3u == 0u
                ? std::min<std::uint32_t>(from + random(9u), 0x3000u - length)
                : random(0x3000u - length);
            state = {};
            state.pc = up ? 0x800063D4u : 0x800064F8u;
            state.ctr = length;
            state.gpr[7] = 0x80270000u + from - 1u;
            state.gpr[8] = 0x80270000u + to - 1u;
            state.gpr[4] = 0x80270000u + from + length;
            state.gpr[12] = 0x80270000u + to + length;
            std::uint32_t last = 0u;
            for (std::uint32_t i = 0u; i < length; ++i) {
                const std::uint32_t k = up ? i : length - 1u - i;
                model[to + k] = model[from + k];
                last = model[to + k];
            }
            copied = Access::DispatchByteCopyLoop(state, &session, e) &&
                state.pc == (up ? 0x800063E0u : 0x80006504u) && state.ctr == 0u &&
                state.gpr[9] == last &&
                (up ? state.gpr[7] == 0x80270000u + from + length - 1u &&
                      state.gpr[8] == 0x80270000u + to + length - 1u
                    : state.gpr[4] == 0x80270000u + from &&
                      state.gpr[12] == 0x80270000u + to);
            for (std::uint32_t i = 0u; i < model.size(); ++i) {
                std::uint8_t byte = 0u;
                ok = memory.Read8(0x80270000u + i, byte) && ok;
                copied = copied && byte == model[i];
            }
        }
        Check(copied && ok, "the byte-copy hook copies as memcpy and memmove do");
        state = {};
        state.pc = 0x800063D4u; state.ctr = 8u;
        state.gpr[7] = 0x80270000u; state.gpr[8] = 0xCC008000u - 1u;
        Check(!Access::DispatchByteCopyLoop(state, &session, e) && e.empty() &&
              state.pc == 0x800063D4u && state.ctr == 8u,
              "a copy to anything but RAM is left to the guest");

        // V19: memmove's loops, all but the last turn; the test does that one.
        copied = true;
        for (std::uint32_t round = 0u; round < 600u && copied; ++round) {
            for (std::uint32_t i = 0u; i < model.size(); i += 4u)
                put(0x80270000u + i, random(0x10000u) << 16u | random(0x10000u));
            for (std::uint32_t i = 0u; i < model.size(); ++i)
                ok = memory.Read8(0x80270000u + i, model[i]) && ok;
            const std::uint32_t kind = round % 3u, unit = kind == 1u ? 1u : 32u;
            const bool down = kind == 2u;
            const std::uint32_t turns = 1u + random(60u), length = turns * unit;
            std::uint32_t from = random(0x3000u - length), to = random(0x3000u - length);
            if (round % 5u == 0u) to = std::min<std::uint32_t>(from + random(90u), 0x3000u - length);
            if (down != (to > from)) std::swap(from, to); // as memmove chooses the way
            if (down == (to == from)) continue;
            state = {};
            state.pc = down ? 0x8000642Cu : kind == 1u ? 0x800063B8u : 0x800062DCu;
            const std::uint32_t pc = state.pc, skip = unit == 1u ? 1u : 0u;
            state.ctr = turns;
            state.gpr[4] = 0x80270000u + from + (down ? length : 0u) - skip;
            state.gpr[down ? 12 : 8] = 0x80270000u + to + (down ? length : 0u) - skip;
            while (state.ctr != 0u && copied) {
                copied = !Access::DispatchMoveLoop(state, &session, e) && e.empty() &&
                         state.pc == pc && state.ctr != 0u;
                std::uint8_t turn[32]{};
                const std::uint32_t in = state.gpr[4] + skip - (down ? unit : 0u);
                const std::uint32_t out = state.gpr[down ? 12 : 8] + skip - (down ? unit : 0u);
                for (std::uint32_t i = 0u; i < unit; ++i) ok = memory.Read8(in + i, turn[i]) && ok;
                for (std::uint32_t i = 0u; i < unit; ++i) ok = memory.Write8(out + i, turn[i]) && ok;
                state.gpr[4] += down ? 0u - unit : unit;
                state.gpr[down ? 12 : 8] += down ? 0u - unit : unit;
                --state.ctr;
            }
            copied = copied && state.gpr[4] == 0x80270000u + from + (down ? 0u : length) - skip &&
                     state.gpr[down ? 12 : 8] == 0x80270000u + to + (down ? 0u : length) - skip;
            std::memmove(model.data() + to, model.data() + from, length);
            for (std::uint32_t i = 0u; i < model.size(); ++i) {
                std::uint8_t byte = 0u;
                ok = memory.Read8(0x80270000u + i, byte) && ok;
                copied = copied && byte == model[i];
            }
        }
        Check(copied && ok, "the move hook copies as memmove does and leaves the last turn");

        // DR-152: mutexes. Two threads, two mutexes.
        const std::uint32_t me = 0x80274000u, other = 0x80275000u;
        const std::uint32_t first = 0x80276000u, second = 0x80276040u;
        for (std::uint32_t at = 0u; at < 0x2100u; at += 4u) put(me + at, 0u);
        ok = memory.MapAddressWindow(0x80000000u, 0x1000u, RegionKind::Ram, e) && ok;
        put(0x800000E4u, me);
        put(0x80277000u - 23516u, 0u);
        const auto call = [&](bool lock, std::uint32_t mutex) {
            state = {};
            state.gpr[3] = mutex; state.gpr[13] = 0x80277000u;
            state.lr = 0x80001234u; state.pc = lock ? 0x800F615Cu : 0x800F6238u;
            return (lock ? Access::DispatchLockMutex(state, &session, e)
                         : Access::DispatchUnlockMutex(state, &session, e)) &&
                state.pc == 0x80001234u;
        };
        bool mutexes = call(true, first) && call(true, second) && call(true, first) &&
            word(first + 8u) == me && word(first + 12u) == 2u &&
            word(second + 12u) == 1u && word(me + 756u) == first &&
            word(me + 760u) == second && word(first + 16u) == second &&
            word(second + 20u) == first && word(second + 16u) == 0u;
        mutexes = mutexes && call(false, first) && word(first + 12u) == 1u &&
            word(first + 8u) == me && call(false, first) && word(first + 8u) == 0u &&
            word(me + 756u) == second && word(me + 760u) == second &&
            word(second + 20u) == 0u && call(false, second) &&
            word(me + 756u) == 0u && word(me + 760u) == 0u;
        Check(mutexes && ok, "mutex hooks keep the guest's lists and counts");
        bool declines = true;
        put(first + 8u, other); put(first + 12u, 1u);
        declines = !call(true, first) && e.empty() && word(first + 8u) == other;
        declines = declines && call(false, first) && word(first + 12u) == 1u; // not ours
        put(first + 8u, me); put(first, other);
        declines = declines && !call(false, first) && word(first + 8u) == me;
        put(first, 0u); put(0x80277000u - 23516u, 1u);
        declines = declines && !call(false, first) && word(first + 12u) == 1u;
        put(0x80277000u - 23516u, 0u); put(me + 724u, 5u);
        declines = declines && !call(false, first) && word(first + 12u) == 1u;
        Check(declines && ok, "contended mutexes are left to the guest's scheduler");
    }
    {   // DR-144: every length form of the native LZ decompressor.
        using double_rock::runtime::NativeRuntimeSession;
        using double_rock::runtime::NativeRuntimeSessionTestAccess;
        using double_rock::runtime::RegionKind;
        NativeRuntimeSession session;
        auto& memory = NativeRuntimeSessionTestAccess::Memory(session);
        std::string e;
        bool same = memory.MapAddressWindow(0x90000000u, 0x10000u, RegionKind::Ram, e);
        const auto run = [&](const std::vector<std::uint8_t>& stream,
                             const std::vector<std::uint8_t>& expected) {
            for (std::size_t i = 0u; i < stream.size(); ++i)
                same = memory.Write8(0x90000001u + static_cast<std::uint32_t>(i),
                                     stream[i]) && same;
            double_rock::ppc::PPCState state{};
            state.gpr[3] = 0x90000001u; state.gpr[4] = 0x90008000u;
            state.lr = 0x80001234u;
            same = memory.Write8(0x90008000u + static_cast<std::uint32_t>(expected.size()),
                                 0xEEu) && same;
            same = NativeRuntimeSessionTestAccess::DispatchMm9UncompressLz(
                       state, &session, e) && state.pc == 0x80001234u &&
                   state.gpr[4] == 0x90008000u + expected.size() &&
                   state.gpr[8] == 0x90000001u + stream.size() && same;
            for (std::size_t i = 0u; i <= expected.size(); ++i) {
                std::uint8_t value = 0u;
                same = memory.Read8(0x90008000u + static_cast<std::uint32_t>(i), value) &&
                       value == (i < expected.size() ? expected[i] : 0xEEu) && same;
            }
        };
        // Plain: 'A' 'B', then copy 6 from distance 2 (clipped to size 7).
        run({0x10u, 7u, 0u, 0u, 0x20u, 'A', 'B', 0x30u, 0x01u},
            {'A', 'B', 'A', 'B', 'A', 'B', 'A'});
        // Extended: short (5), 0x11-based and 0x111-based runs of distance 1.
        std::vector<std::uint8_t> z(1u + 5u + 0x23u + 0x223u, 'Z');
        run({0x11u, static_cast<std::uint8_t>(z.size()),
             static_cast<std::uint8_t>(z.size() >> 8u), 0u, 0x70u, 'Z',
             0x40u, 0x00u, 0x01u, 0x20u, 0x00u, 0x10u, 0x11u, 0x20u, 0x00u}, z);
        Check(same, "LZ hook decodes plain, extended and clipped runs");
        double_rock::ppc::PPCState state{};
        state.gpr[3] = 0x90000001u; state.gpr[4] = 0xA0000000u;
        Check(!NativeRuntimeSessionTestAccess::DispatchMm9UncompressLz(
                  state, &session, e) && !e.empty(),
              "LZ hook rejects unmapped memory");
    }
    using namespace double_rock;
    {
        ppc::PPCState clock_state{};
        std::uint32_t remainder = 0u;
        ppc::AdvanceGuestTimebase(clock_state, 11u, remainder);
        Check(clock_state.timebase == 0u && remainder == 11u,
              "guest time-base keeps sub-tick instruction remainder");
        ppc::AdvanceGuestTimebase(clock_state, 1u, remainder);
        Check(clock_state.timebase == 1u && remainder == 0u,
              "guest time-base advances after twelve modeled instructions");
        ppc::AdvanceGuestTimebase(clock_state, 25u, remainder);
        Check(clock_state.timebase == 3u && remainder == 1u,
              "guest time-base accumulates instruction ticks across blocks");
    }
    {
        using runtime::GuestMemory;
        using runtime::NativeRuntimeSessionTestAccess;
        using runtime::RegionKind;
        GuestMemory guest_memory;
        std::string error;
        Check(guest_memory.MapAddressWindow(0x80000000u, 0x01800000u,
                                             RegionKind::Ram, error),
              "maps MEM1 for MM9 DVD context-pool seeding");
        Check(NativeRuntimeSessionTestAccess::SeedMm9DvdContextPool(
                  guest_memory, error),
              "seeds the pristine MM9 DVD context pool");
        bool all_seeded = true;
        for (std::uint32_t i = 0u; i < 4u; ++i) {
            std::uint32_t magic = 0u;
            std::uint32_t context_id = 0xFFFFFFFFu;
            std::uint8_t in_use = 0xffu;
            const std::uint32_t slot = 0x804433A0u + i * 0x20u;
            all_seeded = all_seeded &&
                guest_memory.Read32(slot + 12u, magic) &&
                guest_memory.Read8(slot + 8u, in_use) &&
                guest_memory.Read32(slot + 16u, context_id) &&
                magic == 0xFEEBDAEDu && in_use == 0u && context_id == i;
        }
        Check(all_seeded, "seeds all four MM9 DVD context magic words");
        Check(guest_memory.Write32(0x804433A0u, 0x80123450u) &&
              guest_memory.Write8(0x804433A0u + 8u, 1u) &&
              guest_memory.Write32(0x804433A0u + 3u * 0x20u + 16u,
                                  0xDEADBEEFu),
              "marks one DVD context live and corrupts one idle ordinal for repair");
        Check(NativeRuntimeSessionTestAccess::SeedMm9DvdContextPool(
                  guest_memory, error),
              "repeated DVD pool seed preserves a live context");
        std::uint32_t preserved_owner = 0u;
        std::uint8_t preserved_in_use = 0u;
        std::uint32_t preserved_context_id = 0u;
        std::uint32_t repaired_idle_context_id = 0u;
        Check(guest_memory.Read32(0x804433A0u, preserved_owner) &&
              guest_memory.Read8(0x804433A0u + 8u, preserved_in_use) &&
              guest_memory.Read32(0x804433A0u + 16u, preserved_context_id) &&
              guest_memory.Read32(0x804433A0u + 3u * 0x20u + 16u,
                                  repaired_idle_context_id) &&
              preserved_owner == 0x80123450u && preserved_in_use == 1u &&
              preserved_context_id == 0u && repaired_idle_context_id == 3u,
              "preserves live DVD contexts and repairs idle context ordinals");
    }
    {
        using runtime::NativeRuntimeSession;
        using runtime::NativeRuntimeSessionTestAccess;
        using runtime::RegionKind;
        NativeRuntimeSession session;
        NativeRuntimeSessionTestAccess::SetMm9Profile(session);
        std::string error;
        Check(NativeRuntimeSessionTestAccess::Memory(session).MapAddressWindow(
                  0x80000000u, 0x01800000u, RegionKind::Ram, error),
              "maps MEM1 for MM9 platform-only hook tests");
        ppc::PPCState state{};
        state.lr = 0x80004000u;
        state.gpr[3] = 0xFFFFFFFFu;
        Check(NativeRuntimeSessionTestAccess::DispatchMm9BtaInit(
                  state, &session, error) && state.pc == state.lr &&
              state.gpr[3] == 0u,
              "MM9 BTA_Init bypass reports no Wii Bluetooth adapter");
        state = ppc::PPCState{};
        state.lr = 0x80004004u;
        state.gqr[2] = 0xFFFFFFFFu;
        Check(NativeRuntimeSessionTestAccess::DispatchMm9HomeButtonBootstrap(
                  state, &session, error) && state.pc == state.lr &&
              state.gqr[2] == 0x00040004u &&
              state.gqr[3] == 0x00050005u &&
              state.gqr[4] == 0x00060006u &&
              state.gqr[5] == 0x00070007u &&
              session.mm9_home_button_bootstraps_bypassed() == 1u,
              "MM9 HOME overlay adaptation preserves retail GQR setup");
        bool hbm_state_cleared = true;
        for (std::uint32_t i = 0u; i < 6u; ++i) {
            std::uint8_t byte = 0xFFu;
            hbm_state_cleared = hbm_state_cleared &&
                NativeRuntimeSessionTestAccess::Memory(session).Read8(
                    0x80316D28u + i, byte) && byte == 0u;
        }
        Check(hbm_state_cleared,
              "MM9 HOME overlay adaptation leaves Wii HBM state inactive");
        state = ppc::PPCState{};
        state.lr = 0x80004008u;
        state.gpr[3] = 0xE0u;
        state.gpr[4] = 0x80010000u;
        state.gpr[5] = 2u;
        Check(NativeRuntimeSessionTestAccess::Memory(session).Write8(
                  state.gpr[4], 0x00u) &&
              NativeRuntimeSessionTestAccess::Memory(session).Write8(
                  state.gpr[4] + 1u, 0x10u),
              "prepares a bounded AVE register payload");
        Check(NativeRuntimeSessionTestAccess::DispatchMm9AveI2cWrite(
                  state, &session, error) && state.pc == state.lr &&
              state.gpr[3] == 1u,
              "MM9 AVE I2C write is acknowledged by the 3DS video backend");
        state.gpr[3] = 0xD0u;
        state.pc = 0x80107B8Cu;
        Check(!NativeRuntimeSessionTestAccess::DispatchMm9AveI2cWrite(
                  state, &session, error),
              "AVE I2C bypass rejects unexpected peripheral addresses");
    }
    {
        using runtime::GuestMemory;
        using runtime::NativeRuntimeSessionTestAccess;
        using runtime::RegionKind;
        GuestMemory guest_memory;
        std::string error;
        Check(guest_memory.MapAddressWindow(0x80000000u, 0x01800000u,
                                             RegionKind::Ram, error),
              "maps MEM1 for MM9 DVD newContext entry validation");
        ppc::PPCState state{};
        state.gpr[13] = 0x804F4660u; // WR9E _SDA_BASE_
        state.lr = 0x80104BF8u;      // mapped caller return address
        state.gpr[3] = 0u;           // callback/context argument is opaque here
        Check(NativeRuntimeSessionTestAccess::ValidateMm9DvdNewContextEntry(
                  guest_memory, state, error),
              "accepts newContext with a null opaque r3 callback argument");
        state.gpr[3] = 0x12345u;
        Check(NativeRuntimeSessionTestAccess::ValidateMm9DvdNewContextEntry(
                  guest_memory, state, error),
              "accepts newContext without imposing an artificial r3 alignment rule");
        state.gpr[13] = 0x804F74A0u;
        Check(!NativeRuntimeSessionTestAccess::ValidateMm9DvdNewContextEntry(
                  guest_memory, state, error),
              "rejects the SDA2 base when the DVD routine requires _SDA_BASE_");
        state.gpr[13] = 0x804F4660u;
        state.lr = 0x80104BF9u;
        Check(!NativeRuntimeSessionTestAccess::ValidateMm9DvdNewContextEntry(
                  guest_memory, state, error),
              "rejects an unaligned newContext return address");
    }
    {
        using runtime::NativeRuntimeSession;
        using runtime::NativeTitleProfile;
        Check(NativeRuntimeSession::MaxTicksPerBlock(
                  NativeTitleProfile::Mm9Wr9e, 0x800F62DCu) == 8u &&
              NativeRuntimeSession::MaxTicksPerBlock(
                  NativeTitleProfile::Mm9Wr9e, 0x800F803Cu) == 3800u,
              "MM9 guest time runs faster only in the OS idle loop");
        Check(NativeRuntimeSession::IdleWaitSkipTicks(
                  NativeTitleProfile::Mm9Wr9e, 0x800F0070u) == 608u,
              "MM9 AI-clock delay poll earns a bounded timebase credit");
        Check(NativeRuntimeSession::IdleWaitSkipTicks(
                  NativeTitleProfile::Mm9Wr9e, 0x800F0074u) == 0u,
              "other MM9 PCs earn no idle credit");
        Check(NativeRuntimeSession::IdleWaitSkipTicks(
                  NativeTitleProfile::Generic, 0x800F0070u) == 0u,
              "generic profile never earns idle credit");
        Check(NativeRuntimeSession::IdleWaitSkipTicks(
                  NativeTitleProfile::Mm9Wr9e, 0x80107D40u) == 0u,
              "AVE I2C timing is not synthetically skipped after the bus hook");
    }
    {
        using runtime::GuestMemory;
        using runtime::RegionKind;
        GuestMemory vector_memory;
        std::string vector_error;
        Check(vector_memory.MapAddressWindow(0x80000000u, 0x01800000u,
                                             RegionKind::Ram, vector_error),
              "maps MEM1 for MM9 exception-vector emulation test");
        constexpr std::uint32_t vector_words[] = {
            0x7C9043A6u, 0x808000C0u, 0x9064000Cu, 0x7C7042A6u,
            0x90640010u, 0x90A40014u, 0xA06401A2u, 0x60630002u,
            0xB06401A2u, 0x7C600026u, 0x90640080u, 0x7C6802A6u,
            0x90640084u, 0x7C6902A6u, 0x90640088u, 0x7C6102A6u,
            0x9064008Cu, 0x7C7A02A6u, 0x90640198u, 0x7C7B02A6u,
            0x9064019Cu, 0x7C651B78u, 0x60000000u, 0x7C6000A6u,
            0x60630030u, 0x7C7B03A6u, 0x38600000u, 0x808000D4u,
            0x54A507BDu, 0x40820014u, 0x3CA0800Fu, 0x38A5F40Cu,
            0x7CBA03A6u, 0x4C000064u, 0x546515BAu, 0x80A53000u,
            0x7CBA03A6u, 0x4C000064u
        };
        bool vector_installed = true;
        for (std::size_t i = 0; i < sizeof(vector_words) / sizeof(vector_words[0]); ++i) {
            const std::uint32_t offset = static_cast<std::uint32_t>(i * 4u);
            vector_installed = vector_installed &&
                vector_memory.Write32(0x800EF370u + offset, vector_words[i]) &&
                vector_memory.Write32(0x00000500u + offset,
                    i == 26u ? (vector_words[i] | 4u) : vector_words[i]);
        }
        constexpr std::uint32_t exception_context = 0x80010000u;
        constexpr std::uint32_t handler_context = 0x80011000u;
        constexpr std::uint32_t handler = 0x800F55D4u;
        vector_installed = vector_installed &&
            vector_memory.Write32(0x000000C0u, exception_context) &&
            vector_memory.Write32(0x000000D4u, handler_context) &&
            vector_memory.Write32(0x00003010u, handler) &&
            vector_memory.Write16(exception_context + 0x1A2u, 0x1200u);
        Check(vector_installed,
              "installs the 0x500 vector copy with exception ID 4 and handler-table entry 4");

        ppc::PPCState interrupted{};
        interrupted.pc = 0x800F803Cu;
        interrupted.msr = 0x00008002u; // MSR[EE] plus bit selecting OSExceptionTable[4]
        interrupted.gpr[3] = 0x33333333u;
        interrupted.gpr[4] = 0x44444444u;
        interrupted.gpr[5] = 0x55555555u;
        interrupted.cr = 0x12345678u;
        interrupted.lr = 0x87654320u;
        interrupted.ctr = 0xABCDEF00u;
        interrupted.xer = 0x10203040u;
        ppc::EnterExternalInterrupt(interrupted, interrupted.pc);
        Check(runtime::NativeRuntimeSession::EmulateMm9ExternalInterruptVector(
                  vector_memory, interrupted, vector_error),
              "emulates the verified 0x500 external-interrupt vector");
        std::uint32_t saved_word = 0u;
        std::uint16_t saved_half = 0u;
        Check(interrupted.pc == handler && interrupted.msr == 0x30u &&
              interrupted.exception_pending == 0u &&
              interrupted.exception_kind == static_cast<std::uint32_t>(ppc::PPCExceptionKind::None),
              "vector rfi enters the registered external-interrupt handler");
        Check(interrupted.gpr[3] == 4u && interrupted.gpr[4] == handler_context &&
              interrupted.gpr[5] == handler,
              "vector passes exception number and OSContext to the handler");
        Check(vector_memory.Read32(exception_context + 0x0Cu, saved_word) &&
              saved_word == 0x33333333u &&
              vector_memory.Read32(exception_context + 0x10u, saved_word) &&
              saved_word == 0x44444444u &&
              vector_memory.Read32(exception_context + 0x14u, saved_word) &&
              saved_word == 0x55555555u,
              "vector saves interrupted r3-r5 into the exception context");
        Check(vector_memory.Read32(exception_context + 0x80u, saved_word) &&
              saved_word == 0x12345678u &&
              vector_memory.Read32(exception_context + 0x84u, saved_word) &&
              saved_word == 0x87654320u &&
              vector_memory.Read32(exception_context + 0x88u, saved_word) &&
              saved_word == 0xABCDEF00u &&
              vector_memory.Read32(exception_context + 0x8Cu, saved_word) &&
              saved_word == 0x10203040u,
              "vector saves CR, LR, CTR, and XER into the exception context");
        Check(vector_memory.Read32(exception_context + 0x198u, saved_word) &&
              saved_word == 0x800F803Cu &&
              vector_memory.Read32(exception_context + 0x19Cu, saved_word) &&
              saved_word == 0x00008002u &&
              vector_memory.Read16(exception_context + 0x1A2u, saved_half) &&
              saved_half == 0x1202u,
              "vector saves SRR0/SRR1 and sets the OSContext exception flag");

        Check(interrupted.cr == 0x42345678u,
              "vector branch-test instruction updates CR0 while preserving other CR fields");

        ppc::PPCState default_path{};
        default_path.pc = 0x800F803Cu;
        default_path.msr = 0x00008000u; // MSR[EE], handler-lookup bit clear.
        ppc::EnterExternalInterrupt(default_path, default_path.pc);
        Check(runtime::NativeRuntimeSession::EmulateMm9ExternalInterruptVector(
                  vector_memory, default_path, vector_error) &&
              default_path.pc == 0x800EF40Cu &&
              default_path.gpr[5] == 0x800EF40Cu &&
              (default_path.cr >> 28u) == 0x2u,
              "vector selects the SDK default handler when saved SRR1 bit 1 is clear");

        // A modified vector must be rejected rather than dispatched as if it
        // were the known retail template.
        vector_memory.Write32(0x00000504u, 0x60000000u);
        ppc::PPCState tampered{};
        tampered.pc = 0x800F803Cu;
        tampered.msr = 0x00008000u;
        ppc::EnterExternalInterrupt(tampered, tampered.pc);
        Check(!runtime::NativeRuntimeSession::EmulateMm9ExternalInterruptVector(
                  vector_memory, tampered, vector_error),
              "rejects an altered guest-installed exception vector");
    }

    // Regression: do not inject MM9 device IRQs before OSInterruptInit has
    // installed its callback table pointer. The retail dispatcher indexes
    // the pointer without checking for zero, which otherwise branches through
    // unrelated low memory (observed target 0x38A00040).
    {
        using runtime::GuestMemory;
        using runtime::NativeRuntimeSessionTestAccess;
        using runtime::RegionKind;
        GuestMemory irq_memory;
        std::string irq_error;
        Check(irq_memory.MapAddressWindow(0x80000000u, 0x01800000u,
                                          RegionKind::Ram, irq_error),
              "maps MEM1 for MM9 interrupt-table readiness test");
        constexpr std::uint32_t table_pointer_address = 0x804EEA60u;
        constexpr std::uint32_t table_base = 0x80003040u;
        std::uint32_t resolved_table = 0xFFFFFFFFu;
        Check(irq_memory.Write32(table_pointer_address, 0u) &&
              !NativeRuntimeSessionTestAccess::IsMm9InterruptHandlerTableReady(
                  irq_memory, resolved_table) && resolved_table == 0u,
              "defers MM9 device IRQs while OSInterruptInit table pointer is zero");
        Check(irq_memory.Write32(table_pointer_address, 0x80003041u) &&
              !NativeRuntimeSessionTestAccess::IsMm9InterruptHandlerTableReady(
                  irq_memory, resolved_table),
              "rejects an unaligned MM9 interrupt-table pointer");
        Check(irq_memory.Write32(table_pointer_address, 0x38A00040u) &&
              !NativeRuntimeSessionTestAccess::IsMm9InterruptHandlerTableReady(
                  irq_memory, resolved_table),
              "rejects the observed invalid callback address as a table base");
        Check(irq_memory.Write32(table_pointer_address, table_base) &&
              NativeRuntimeSessionTestAccess::IsMm9InterruptHandlerTableReady(
                  irq_memory, resolved_table) && resolved_table == table_base,
              "re-enables MM9 IRQ delivery after the guest installs its mapped 32-entry handler table");
    }

    runtime::NativeRuntimeSession session;
    const std::vector<std::uint8_t> dol = TinyDol();
    std::vector<std::uint32_t> storage(4096u / sizeof(std::uint32_t), 0u);

    runtime::NativeRuntimeConfig config{};
    config.executable_storage = reinterpret_cast<std::uint8_t*>(storage.data());
    config.executable_base = 0x10000000u;
    config.executable_capacity = storage.size() * sizeof(storage[0]);
    config.stack_base = 0x81000000u;
    config.stack_size = 0x1000u;
    config.initial_stack_pointer = 0x81000FF0u;
    config.small_data_area_base = 0x80004100u;
    config.small_data_area2_base = 0x80004104u;

    std::string error;
    Check(session.Prepare(dol.data(), dol.size(), config, error),
          "prepares a DOL image and compiles its reachable PPC entry block");
    Check(session.prepared() && !session.active(),
          "preparation does not claim target execution is active");
    Check(session.state().pc == 0x80004000u,
          "initial guest PC is set to the DOL entry point");
    Check(session.memory().IsMappedRange(0x81000000u, 0x1000u) &&
          session.memory().IsMappedRange(0x80000000u, 0x1000u) &&
          session.memory().IsMappedRange(0x817FF000u, 0x1000u) &&
          session.memory().IsMappedRange(0x90000000u, 0x1000u) &&
          session.memory().IsMappedRange(0x91FFF000u, 0x1000u) &&
          session.memory().IsMappedRange(0x93FFF000u, 0x1000u),
          "maps configured stack plus the MEM1 and MEM2 RAM windows");
    // PATCH53_WII_MEM2_BOOTSTRAP test: IOS hand-off and OSInit arena bounds.
    std::uint32_t mem2_physical_size = 0u;
    std::uint32_t mem2_simulated_size = 0u;
    std::uint32_t mem2_addressable_end = 0u;
    std::uint32_t mem2_usable_start = 0u;
    std::uint32_t mem2_usable_end = 0u;
    Check(session.memory().Read32(0x80003118u, mem2_physical_size) &&
          session.memory().Read32(0x8000311Cu, mem2_simulated_size) &&
          session.memory().Read32(0x80003120u, mem2_addressable_end) &&
          session.memory().Read32(0x80003124u, mem2_usable_start) &&
          session.memory().Read32(0x80003128u, mem2_usable_end) &&
          mem2_physical_size == 0x04000000u &&
          mem2_simulated_size == 0x04000000u &&
          mem2_addressable_end == 0x93FE0000u &&
          mem2_usable_start == 0x90000800u &&
          mem2_usable_end == 0x93DC0000u,
          "seeds the Wii IOS MEM2 hand-off fields consumed by OSInit");
    // PATCH55_WII_IOS_MEM2_LAYOUT test: exact reserved-window arithmetic.
    std::uint32_t ipc_lo = 0u, ipc_hi = 0u, ios_lo = 0u, ios_hi = 0u;
    Check(session.memory().Read32(0x80003130u, ipc_lo) &&
          session.memory().Read32(0x80003134u, ipc_hi) &&
          session.memory().Read32(0x80003148u, ios_lo) &&
          session.memory().Read32(0x8000314Cu, ios_hi) &&
          ipc_lo == 0x93FC0000u && ipc_hi == 0x93FE0000u &&
          ios_lo == 0x93FE0000u && ios_hi == 0x94000000u &&
          (ipc_hi - ipc_lo) == 0x00020000u &&
          (ipc_lo - mem2_usable_end) == 0x00200000u,
          "seeds the IOS IPC arena and preserves the DVD-FST reservation");
    std::uint32_t lowmem_mem1_size = 0u;
    std::uint32_t lowmem_simulated_size = 0u;
    std::uint32_t lowmem_bus_clock = 0u;
    std::uint32_t lowmem_cpu_clock = 0u;
    Check(session.memory().Read32(0x80000028u, lowmem_mem1_size) &&
          session.memory().Read32(0x800000F0u, lowmem_simulated_size) &&
          session.memory().Read32(0x800000F8u, lowmem_bus_clock) &&
          session.memory().Read32(0x800000FCu, lowmem_cpu_clock) &&
          lowmem_mem1_size == 0x01800000u &&
          lowmem_simulated_size == 0x01800000u &&
          lowmem_bus_clock == 0x0E7BE2C0u &&
          lowmem_cpu_clock == 0x2B73A840u,
          "initializes Wii MEM1 size, bus-clock and CPU-clock low-memory globals");
    Check(session.memory().IsMappedRange(0xCC000000u, 0x80u) &&
          session.memory().IsMappedRange(0xCC000002u, 2u) &&
          session.memory().IsMappedRange(0xCC001000u, 0x100u) &&
          session.memory().IsMappedRange(0xCC00100Au, 2u) &&
          !session.memory().IsMappedRange(0xCC000080u, 2u) &&
          !session.memory().IsMappedRange(0xCC001100u, 2u) &&
          session.memory().IsMappedRange(0xCC002000u, 0x80u) &&
          session.memory().IsMappedRange(0xCC003000u, 0x100u) &&
          session.memory().IsMappedRange(0xCC004000u, 0x80u) &&
          session.memory().IsMappedRange(0xCC005000u, 0x200u) &&
          session.memory().IsMappedRange(0xCC005012u, 2u) &&
          session.memory().IsMappedRange(0xCC005016u, 2u) &&
          session.memory().IsMappedRange(0xCC00501Au, 2u) &&
          !session.memory().IsMappedRange(0xCC004FFEu, 4u) &&
          !session.memory().IsMappedRange(0xCC005200u, 2u) &&
          session.memory().IsMappedRange(0xCD000000u, 0x400u) &&
          session.memory().IsMappedRange(0xCD800180u, 4u) &&
          session.memory().IsMappedRange(0xCD8001D0u, 4u) &&
          session.memory().IsMappedRange(0xCD006400u, 0x40u) &&
          session.memory().IsMappedRange(0xCD006480u, 0x80u) &&
          session.memory().IsMappedRange(0xCD006000u, 0x40u) &&
          !session.memory().IsMappedRange(0xCD005FFCu, 4u) &&
          !session.memory().IsMappedRange(0xCD006040u, 4u) &&
          session.memory().IsMappedRange(0xCD006800u, 0x40u) &&
          !session.memory().IsMappedRange(0xCD0067FCu, 4u) &&
          !session.memory().IsMappedRange(0xCD006840u, 4u) &&
          session.memory().IsMappedRange(0xCD006810u, 4u) &&
          session.memory().IsMappedRange(0xCD006824u, 4u) &&
          session.memory().IsMappedRange(0xCD006838u, 4u) &&
          session.memory().IsMappedRange(0xCD006804u, 4u) &&
          session.memory().IsMappedRange(0xCD006808u, 4u) &&
          session.memory().IsMappedRange(0xCD006818u, 4u) &&
          session.memory().IsMappedRange(0xCD00681Cu, 4u) &&
          session.memory().IsMappedRange(0xCD00682Cu, 4u) &&
          session.memory().IsMappedRange(0xCD006830u, 4u) &&
          session.memory().IsMappedRange(0xCD006C00u, 4u) &&
          !session.memory().IsMappedRange(0xCD006BFCu, 4u) &&
          session.memory().IsMappedRange(0xCD006C04u, 12u) &&
          !session.memory().IsMappedRange(0xCD006C10u, 4u),
          "maps the Wii DSP bootstrap bank, complete EXI bank, and selected bootstrap MMIO registers");
    std::uint32_t di_config = 0xFFFFFFFFu, di_cover = 0xFFFFFFFFu;
    std::uint32_t di_dma_length = 0xFFFFFFFFu;
    Check(session.memory().Read32(0xCD006024u, di_config) && di_config == 1u &&
          session.memory().Read32(0xCD006004u, di_cover) && di_cover == 0u &&
          session.memory().Read32(0xCD006018u, di_dma_length) && di_dma_length == 0u,
          "initializes Wii DI_CONFIG and keeps DICVR (+0x04) distinct from DILENGTH (+0x18)");
    std::uint16_t cp_status = 0u;
    std::uint16_t cp_control = 0u;
    Check(session.memory().Read16(0xCC000000u, cp_status) && cp_status == 0x000Cu &&
          session.memory().Read16(0xCC000002u, cp_control) && cp_control == 0x0015u,
          "initializes Wii GX CP status as idle and CP_CONTROL to WiiBrew defaults");
    runtime::GuestMemory cp_register_test;
    std::string cp_register_error;
    Check(cp_register_test.MapRegion(0xCC000000u, 0x80u,
                                     runtime::RegionKind::Mmio,
                                     cp_register_error) &&
          cp_register_test.Write16(0xCC000002u, 0x0000u) &&
          cp_register_test.Read16(0xCC000002u, cp_control) && cp_control == 0x0000u,
          "backs the retail 16-bit CP_CONTROL disable write at 0xCC000002");
    std::uint16_t pe_isr = 0xFFFFu;
    Check(session.memory().Read16(0xCC00100Au, pe_isr) && pe_isr == 0u,
          "initializes Wii GX PE_ISR to the all-clear reset state");
    std::uint16_t vi_vtr = 0u;
    std::uint16_t vi_hsw = 0u;
    std::uint16_t vi_visel = 0xFFFFu;
    std::uint32_t vi_clock_and_select = 0xFFFFFFFFu;
    Check(session.memory().Read16(0xCC002000u, vi_vtr) && vi_vtr == 0x0F06u &&
          session.memory().Read16(0xCC002048u, vi_hsw) && vi_hsw == 0x2850u &&
          session.memory().Read16(0xCC00206Eu, vi_visel) && vi_visel == 0u &&
          session.memory().Read32(0xCC00206Cu, vi_clock_and_select) &&
          vi_clock_and_select == 0u,
          "maps VI registers and initializes NTSC reset timing and selector values");
    runtime::GuestMemory si_test;
    std::string si_error;
    Check(si_test.MapRegion(0xCD006400u, 0x40u, runtime::RegionKind::Mmio, si_error) &&
          si_test.MapRegion(0xCD006480u, 0x80u, runtime::RegionKind::Mmio, si_error),
          "creates isolated SI register and I/O buffer windows");
    Check(si_test.Write16(0xCD006430u, 0x1234u),
          "supports the observed 16-bit SI poll-register write");
    std::uint16_t si_poll = 0u;
    Check(si_test.Read16(0xCD006430u, si_poll) && si_poll == 0x1234u,
          "SI poll-register backing preserves the guest write");
    Check(si_test.Write32(0xCD006480u, 0x12345678u),
          "supports writes to the SI 128-byte channel I/O buffer");
    std::uint32_t si_io = 0u;
    Check(si_test.Read32(0xCD006480u, si_io) && si_io == 0x12345678u,
          "SI channel I/O buffer preserves guest data");

    runtime::New3dsInputSample new3ds_input{};
    new3ds_input.a = true;
    new3ds_input.zr = true;
    new3ds_input.l = true;
    new3ds_input.r = true;
    new3ds_input.circle_x = 78;
    new3ds_input.circle_y = -78;
    new3ds_input.cstick_analog = true;
    new3ds_input.cstick_x = -156;
    new3ds_input.cstick_y = 156;
    si_test.SetWiiPadState(0u,
        runtime::MapNew3dsInputToWiiPad(new3ds_input));
    Check(si_test.Write32(0xCD006480u, 0x40030000u),
          "writes a GameCube direct-poll request to SI channel 0");
    Check(si_test.Write32(0xCD006434u, 0x00030801u),
          "starts an eight-byte GameCube controller response");
    std::uint32_t si_pad_buttons_and_stick = 0u;
    std::uint32_t si_pad_cstick_and_triggers = 0u;
    Check(si_test.Read32(0xCD006480u, si_pad_buttons_and_stick) &&
          si_pad_buttons_and_stick == 0x01F0BF40u,
          "New 3DS buttons and Circle Pad reach the Wii SI response");
    Check(si_test.Read32(0xCD006484u, si_pad_cstick_and_triggers) &&
          si_pad_cstick_and_triggers == 0x00FFFFFFu,
          "New 3DS C-stick and L/R analog triggers reach the Wii SI response");
    Check(si_test.wii_si_stats().direct_commands == 1u,
          "New 3DS input exercises one completed SI direct-poll command");

    std::uint32_t exi0_csr = 0xFFFFFFFFu;
    Check(session.memory().Read32(0xCD006800u, exi0_csr) && exi0_csr == 0u,
          "initializes EXI0CSR with no device selected or pending status");
    std::uint32_t exi1_csr = 0xFFFFFFFFu;
    Check(session.memory().Read32(0xCD006814u, exi1_csr) && exi1_csr == 0u,
          "initializes EXI1CSR with no external device or pending status");
    std::uint32_t exi2_csr = 0xFFFFFFFFu;
    Check(session.memory().Read32(0xCD006828u, exi2_csr) && exi2_csr == 0u,
          "initializes EXI2CSR with no device selected or pending status");
    std::uint32_t exi0_cr = 0xFFFFFFFFu;
    Check(session.memory().Read32(0xCD00680Cu, exi0_cr) && exi0_cr == 0u,
          "initializes EXI0CR with TSTART clear");
    std::uint32_t exi1_cr = 0xFFFFFFFFu;
    Check(session.memory().Read32(0xCD006820u, exi1_cr) && exi1_cr == 0u,
          "initializes EXI1CR with TSTART clear");
    std::uint32_t exi2_cr = 0xFFFFFFFFu;
    Check(session.memory().Read32(0xCD006834u, exi2_cr) && exi2_cr == 0u,
          "initializes EXI2CR with TSTART clear");

    // EXI DATA is a 32-bit immediate-mode R/W register. Guest writes must be
    // retained for a subsequent read; this is register storage, not a bus
    // transfer or emulation of the selected external device.
    runtime::GuestMemory exi_data_test;
    std::string exi_data_error;
    Check(exi_data_test.MapRegion(0xCD006800u, 0x40u,
                                  runtime::RegionKind::Mmio,
                                  exi_data_error),
          "creates an isolated Wii EXI register bank for DATA tests");
    Check(exi_data_test.Write32(0xCD006810u, 0x12345678u),
          "accepts a 32-bit EXI0DATA write");
    std::uint32_t exi0_data = 0u;
    Check(exi_data_test.Read32(0xCD006810u, exi0_data) &&
          exi0_data == 0x12345678u,
          "EXI0DATA preserves the written immediate data word");
    Check(exi_data_test.Write32(0xCD006824u, 0x89ABCDEFu),
          "accepts a 32-bit EXI1DATA write");
    std::uint32_t exi1_data = 0u;
    Check(exi_data_test.Read32(0xCD006824u, exi1_data) &&
          exi1_data == 0x89ABCDEFu,
          "EXI1DATA preserves the written immediate data word");
    Check(exi_data_test.Write32(0xCD006838u, 0x0BADF00Du),
          "accepts a 32-bit EXI2DATA write");
    std::uint32_t exi2_data = 0u;
    Check(exi_data_test.Read32(0xCD006838u, exi2_data) &&
          exi2_data == 0x0BADF00Du,
          "EXI2DATA preserves the written immediate data word");
    Check(session.memory().Read32(0xCD006024u, di_config) &&
          di_config == 0x00000001u && (di_config & 0xFFu) == 1u,
          "initializes Wii DI_CONFIG low byte to one");
    std::uint32_t ai_control = 0xFFFFFFFFu;
    Check(session.memory().Read32(0xCD006C00u, ai_control) &&
          ai_control == 0u && (ai_control & 0x00000001u) == 0u,
          "initializes 32-bit AI_CONTROL with PSTAT clear (audio stopped)");
    std::uint16_t dsp_control_status = 0xFFFFu;
    Check(session.memory().Read16(0xCC00500Au, dsp_control_status) &&
          dsp_control_status == 0x0004u,
          "initializes DSP control/status to the halted reset state");
    std::uint16_t ar_size = 0xFFFFu;
    Check(session.memory().Read16(0xCC005012u, ar_size) && ar_size == 0u,
          "maps the guest-owned DSP AR_SIZE register with a zero initial backing value");
    std::uint16_t ar_mode = 0xFFFFu;
    Check(session.memory().Read16(0xCC005016u, ar_mode) && ar_mode == 0x0001u,
          "initializes DSP AR_MODE to the completed Wii controller-init state");
    std::uint16_t ar_refresh = 0xFFFFu;
    Check(session.memory().Read16(0xCC00501Au, ar_refresh) && ar_refresh == 156u,
          "initializes DSP AR_REFRESH to 156");
    runtime::GuestMemory mi_register_test;
    std::string mi_register_error;
    Check(mi_register_test.MapRegion(0xCC004000u, 0x80u,
                                     runtime::RegionKind::Mmio,
                                     mi_register_error),
          "creates an isolated MI register test window");
    std::uint16_t mi_interrupt_mask = 0xFFFFu;
    Check(mi_register_test.Write16(0xCC00401Cu, 0u) &&
          mi_register_test.Read16(0xCC00401Cu, mi_interrupt_mask) &&
          mi_interrupt_mask == 0u,
          "supports the observed 16-bit MI interrupt-mask write");
    Check(session.state().gpr[1] == 0x81000FF0u &&
          session.state().gpr[13] == 0x80004100u &&
          session.state().gpr[2] == 0x80004104u,
          "initializes guest stack, r13 SDA, and r2 SDA2 registers per PowerPC EABI");
    std::uint8_t stack_byte = 0xFFu;
    Check(session.memory().Read8(0x81000000u, stack_byte) && stack_byte == 0u,
          "guest stack region is zero-initialized");

    std::uint32_t word = 0u;
    Check(session.memory().Read32(0x80004000u, word) && word == 0x4E800020u,
          "guest memory contains the original big-endian PPC entry instruction");

    ppc::ResolvedBlock resolved{};
    Check(session.translated_blocks() != nullptr &&
          session.translated_blocks()->Resolve(0x80004000u, resolved, error) ==
              ppc::ResolveStatus::Resolved,
          "translated-block table resolves the DOL entry point");
    Check(session.required_executable_bytes() > 0u,
          "reports the executable arena requirement");

    ppc::DispatchStatus dispatch = ppc::DispatchStatus::NotFinalized;
    Check(session.RunOneBlock(dispatch, error) ==
              runtime::NativeRuntimeStepStatus::NotActive,
          "refuses to dispatch before 32-bit target callbacks are activated");

    runtime::NativeRuntimeSession undersized;
    runtime::NativeRuntimeConfig small = config;
    small.executable_capacity = 4u;
    Check(!undersized.Prepare(dol.data(), dol.size(), small, error) &&
          error.find("arena is too small") != std::string::npos,
          "rejects an executable arena that cannot hold the translated blocks");

    runtime::NativeRuntimeSession bad_stack;
    runtime::NativeRuntimeConfig misaligned_stack = config;
    misaligned_stack.initial_stack_pointer = 0x81000FF1u;
    Check(!bad_stack.Prepare(dol.data(), dol.size(), misaligned_stack, error) &&
          error.find("16-byte aligned") != std::string::npos,
          "rejects a misaligned guest stack pointer");

    runtime::NativeRuntimeSession wrong_profile;
    runtime::NativeRuntimeConfig mm9 = config;
    mm9.title_profile = runtime::NativeTitleProfile::Mm9Wr9e;
    Check(!wrong_profile.Prepare(dol.data(), dol.size(), mm9, error) &&
          error.find("fingerprint mismatch") != std::string::npos,
          "refuses MM9-specific hooks for a non-MM9 DOL image");

    const bool activated = session.Activate(error);
#if defined(__arm__) && UINTPTR_MAX == UINT32_MAX
    Check(activated, "binds target callbacks in a 32-bit ARM process");
#else
    Check(!activated && error.find("32-bit") != std::string::npos,
          "refuses unsafe callback-pointer binding on a 64-bit host");
#endif
    Check(session.state().memory_context == 0u &&
          session.state().load32_callback == 0u,
          "failed activation leaves the live PPC state unmodified");

    session.Shutdown();
    Check(!session.prepared() && !session.active() &&
          session.translated_blocks() == nullptr,
          "shutdown releases runtime tables and clears session state");

    // AOT path uses immutable code bytes and metadata emitted by ppc_recompile.
    std::uint32_t linked_code_word = 0xE12FFF1Eu;
    const ppc::PrecompiledBlockDescriptor precompiled_block{
        0x80004000u, 0x80004004ull, 0u, 4u, 1u};
    runtime::NativeRuntimeConfig aot{};
    aot.precompiled_executable_storage =
        reinterpret_cast<const std::uint8_t*>(&linked_code_word);
    aot.precompiled_blocks = &precompiled_block;
    aot.precompiled_block_count = 1u;
    aot.precompiled_code_used_bytes = 4u;
    aot.precompiled_dol_fingerprint =
        runtime::NativeRuntimeSession::FingerprintFnv1a64(dol.data(), dol.size());
    aot.executable_base = 0x10000000u;
    aot.executable_capacity = 4u;
    aot.stack_base = 0x81000000u;
    aot.stack_size = 0x1000u;
    aot.initial_stack_pointer = 0x81000FF0u;
    runtime::NativeRuntimeSession aot_session;
    Check(aot_session.Prepare(dol.data(), dol.size(), aot, error),
          "prepares a DOL using immutable prelinked ARM code metadata");
    Check(aot_session.translated_blocks() != nullptr &&
          aot_session.translated_blocks()->Resolve(0x80004000u, resolved, error) ==
              ppc::ResolveStatus::Resolved && resolved.code_offset == 0u &&
          resolved.code_size == 4u,
          "AOT metadata resolves the linked code offset without copying bytes");
    Check(linked_code_word == 0xE12FFF1Eu &&
          aot_session.compilation().blocks.empty(),
          "precompiled bootstrap leaves read-only linked text untouched");

    runtime::NativeRuntimeSession bad_aot_fingerprint;
    runtime::NativeRuntimeConfig bad_aot = aot;
    bad_aot.precompiled_dol_fingerprint ^= 1u;
    Check(!bad_aot_fingerprint.Prepare(dol.data(), dol.size(), bad_aot, error) &&
          error.find("fingerprint") != std::string::npos,
          "rejects a precompiled code image from a different DOL");

    runtime::NativeRuntimeSession bad_aot_range;
    runtime::NativeRuntimeConfig overlapping_aot = aot;
    const ppc::PrecompiledBlockDescriptor overlapping_blocks[] = {
        {0x80004000u, 0x80004004ull, 0u, 4u, 1u},
        {0x80004004u, 0x80004008ull, 0u, 4u, 1u}};
    overlapping_aot.precompiled_blocks = overlapping_blocks;
    overlapping_aot.precompiled_block_count = 2u;
    overlapping_aot.precompiled_code_used_bytes = 4u;
    Check(!bad_aot_range.Prepare(dol.data(), dol.size(), overlapping_aot, error) &&
          error.find("overlap") != std::string::npos,
          "rejects overlapping precompiled code ranges");

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return 1;
    }
    std::cout << "Native runtime bootstrap tests passed\n";
    return 0;
}
