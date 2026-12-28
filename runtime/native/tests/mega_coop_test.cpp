// The second player's colours and shot pictures (mega_coop.cpp), with a few words of
// memory laid out as the games lay them out. No game data is needed.
#include "double_rock/mega_coop.hpp"

#include <cstdint>
#include <cstdio>
#include <string>

namespace {
using double_rock::runtime::GuestMemory;
using double_rock::runtime::MegaCoop;
unsigned failures = 0u;

void Check(bool condition, const char* name)
{
    std::printf("[%s] %s\n", condition ? "PASS" : "FAIL", name);
    if (!condition) ++failures;
}

struct Game {
    bool mm9;
    std::uint32_t slots, second, loaded, colors, suits;
};
constexpr Game kGames[2] = {
    {true, 0x80304CB4u + 44u, 0x80304CB4u + 44u + 176u, 0x8037CC40u, 0x8038B2F8u, 0x8027EBA8u},
    {false, 0x805100F8u + 44u, 0x805100F8u + 44u + 16u, 0x80596D38u, 0x8059DF68u, 0x802EE950u}};
constexpr std::uint32_t kFirst = 0x80600000u, kSecond = 0x80601000u, kShot = 0x80602000u, kPart = 0x80603000u;

void Room(GuestMemory& m, const Game& g, std::uint32_t number, std::uint8_t entry, std::uint8_t line, std::uint8_t lines)
{
    m.Write8(g.loaded + 7192u + number, entry);
    m.Write8(g.loaded + 7832u + number, entry);
    m.Write8(g.loaded + 5656u + entry * 16u + 7u, lines);
    m.Write8(g.loaded + 5656u + entry * 16u + 8u, line);
}
std::uint32_t Word(const GuestMemory& m, std::uint32_t at) { std::uint32_t w = 0u; m.Read32(at, w); return w; }
std::uint32_t Byte(const GuestMemory& m, std::uint32_t at) { std::uint8_t b = 0u; m.Read8(at, b); return b; }

void Run(const Game& g)
{
    std::printf("Mega Man %d\n", g.mm9 ? 9 : 10);
    GuestMemory m;
    std::string error;
    m.MapAddressWindow(0x80000000u, 0x01800000u, double_rock::runtime::RegionKind::Ram, error);
    for (std::uint32_t i = 0u; i < 1280u; i += 4u) m.Write32(g.loaded + 7192u + i, 0xFFFFFFFFu);
    m.Write32(g.slots, kFirst);
    m.Write32(g.second, kSecond);
    m.Write32(kShot + 52u, kSecond);
    m.Write32(kPart + 52u, kShot);
    Room(m, g, 320u, 5u, 9u, 2u);
    Room(m, g, g.mm9 ? 324u : 325u, 6u, 15u, 1u);
    if (!g.mm9) {
        Room(m, g, 326u, 7u, 30u, 2u);
        Room(m, g, 327u, 8u, 0u, 0u);
        Room(m, g, 331u, 9u, 33u, 1u);
    }
    MegaCoop coop;
    coop.SetGame(g.mm9);
    coop.Enable(true);
    double_rock::ppc::PPCState s{};

    // The game makes a room for shots: once more for player 2 where it needs that.
    const std::uint32_t entry = g.mm9 ? MegaCoop::kMakeRoom9.at : MegaCoop::kMakeRoom10.at;
    s.pc = entry; s.lr = 0x80012344u;
    s.gpr[3] = g.loaded + 4104u; s.gpr[4] = 64u; s.gpr[5] = 1u; s.gpr[6] = 0u; s.gpr[7] = 321u; s.gpr[8] = 3u;
    coop.MakeRoom(s, m);
    if (g.mm9) {
        Check(s.pc == entry + 4u && s.gpr[7] == 501u && s.lr == entry && s.gpr[9] == s.gpr[3] + 501u, "player 2's room is made first");
        for (int i = 3; i < 13; ++i) s.gpr[i] = 0xDEADu; // what the game leaves behind
        s.pc = s.lr;
        coop.MakeRoom(s, m);
        Room(m, g, 501u, 10u, 0u, 0u);
        Room(m, g, 504u, 11u, 40u, 1u);
    }
    Check(s.pc == entry + 4u && s.gpr[7] == 321u && s.gpr[4] == 64u && s.gpr[8] == 3u && s.lr == 0x80012344u, "then player 1's, as the game asked");
    s.gpr[7] = 322u; s.pc = entry;
    coop.MakeRoom(s, m);
    Check(s.gpr[7] == 322u && s.lr == 0x80012344u, "other rooms are left alone");

    // The suit: player 1's stays in its line, player 2's goes elsewhere.
    const auto suit = [&](std::uint32_t object, std::uint32_t which) {
        m.Write32(g.colors, 0u);
        s.gpr[31] = object; s.lr = 0x80023456u & ~3u;
        s.gpr[g.mm9 ? 3 : 4] = which; s.gpr[g.mm9 ? 4 : 5] = 320u;
        coop.LoadSuit(s, m);
    };
    suit(kFirst, 3u);
    Check(Word(m, g.colors) == 2u && Word(m, g.colors + 8u) == 512u + 9u * 32u &&
          Word(m, g.colors + 12u) == g.suits + 48u && Word(m, g.colors + 20u) == 512u + 15u * 32u, "player 1's suit and bar");
    suit(kSecond, 3u);
    const std::uint32_t line = g.mm9 ? 10u : 30u;
    bool apart = Word(m, g.colors) > 1u && Word(m, g.colors + 8u) == 512u + line * 32u && Word(m, g.colors + 12u) == g.suits + 48u;
    for (std::uint32_t i = 0u; i < Word(m, g.colors); ++i) {
        const std::uint32_t at = Word(m, g.colors + 8u + i * 12u);
        if (at < 512u + 10u * 32u || (at >= 512u + 15u * 32u && at < 512u + 16u * 32u)) apart = false;
    }
    Check(apart, "player 2's suit touches none of player 1's colours");
    m.Write32(g.colors, 32u);
    s.gpr[31] = kSecond;
    coop.LoadSuit(s, m);
    Check(Word(m, g.colors) == 32u && Byte(m, kSecond + (g.mm9 ? 256u : 260u)) == 0xFEu, "a full list: tried again later");

    // Shots, and what comes out of shots.
    const auto pictures = [&](std::uint32_t object, std::uint32_t number) {
        s.gpr[3] = object; s.gpr[4] = number; coop.ChoosePictures(s, m);
        return Word(m, object + 40u) >> 16u;
    };
    const auto colors = [&](std::uint32_t object, std::uint32_t number) {
        s.gpr[3] = object; s.gpr[4] = number; coop.ChooseColors(s, m);
        return Byte(m, object + 14u) << 8u | Byte(m, object + 13u);
    };
    const std::uint32_t own = g.mm9 ? 501u : 327u;
    Check(pictures(kShot, 321u) == own && pictures(kPart, 321u) == own, "player 2's shots have their own pictures");
    Check(pictures(kShot, 322u) == 322u, "other pictures stay");
    if (g.mm9)
        Check(colors(kShot, 324u) == 504u, "and their own colours");
    else
        Check(colors(kShot, 0u) == 320u && Byte(m, kShot + 44u) == 21u, "and the colours of player 2's suit");
    m.Write32(kShot + 52u, kFirst);
    m.Write8(kShot + 44u, 0u);
    Check(pictures(kShot, 321u) == 321u && colors(kShot, g.mm9 ? 324u : 320u) == (g.mm9 ? 324u : 320u) &&
          Byte(m, kShot + 44u) == 0u, "player 1's shots are as in the original");
    m.Write32(kShot + 52u, kSecond);
    coop.Enable(false);
    Check(pictures(kShot, 321u) == 321u, "alone: everything as in the original");
}

// The carry button. Both stand on the ground; only the button lifts, shoot throws.
void Carry(const Game& g)
{
    using C = MegaCoop::Carry;
    std::printf("Mega Man %d, carrying\n", g.mm9 ? 9 : 10);
    GuestMemory m;
    std::string error;
    m.MapAddressWindow(0x80000000u, 0x01800000u, double_rock::runtime::RegionKind::Ram, error);
    const std::uint32_t stage = g.slots - 44u, held = stage + (g.mm9 ? 380u : 468u), before = stage + (g.mm9 ? 372u : 460u);
    m.Write32(g.slots, kFirst);
    m.Write32(g.second, kSecond);
    m.Write32(0x80700000u, 0x80700100u); // a stack
    MegaCoop coop;
    coop.SetGame(g.mm9);
    double_rock::ppc::PPCState s{};
    const auto stand = [&](std::uint32_t object, int x) {
        m.Write32(object + 0x18u, g.mm9 ? 0x800ABB70u : 0x80064DE8u);
        m.Write32(object + 8u, 0x1000u);
        m.Write32(object + 0x10u, 0u);
        m.Write32(object + 0x60u, static_cast<std::uint32_t>(x * 256));
        m.Write32(object + 0x64u, 200u * 256u);
        m.Write32(object + 108u, 0u);
        m.Write16(object + 184u, 28u);
    };
    const auto step = [&](std::uint16_t first) {
        m.Write16(before, static_cast<std::uint16_t>(Word(m, held & ~3u) >> ((held & 2u) != 0u ? 0u : 16u)));
        m.Write16(held, first);
        // The game's functions it calls return at once.
        for (int i = 0; i < 8; ++i) {
            s.gpr[1] = 0x80700000u;
            coop.OnInputEnd(s, m);
        }
    };
    stand(kFirst, 100); stand(kSecond, 200);
    step(0u);
    Check(coop.carry(0u) == C::None, "alone there is no carry button");
    coop.Enable(true);
    step(0u);
    Check(coop.carry(0u) == C::TooFar && coop.carry(1u) == C::TooFar, "too far away");
    coop.PressCarry(0u);
    step(0u);
    Check(coop.carry(0u) == C::TooFar, "nobody is lifted from far away");
    for (int i = 0; i < 30; ++i) step(0u);
    stand(kSecond, 110);
    step(0u);
    Check(coop.carry(0u) == C::Ready, "beside each other: ready, and the old press is forgotten");
    step(0x21u); step(0u); step(0x22u); step(0u);
    Check(coop.carry(0u) == C::Ready, "shooting lifts nobody");
    coop.PressCarry(0u);
    step(0u);
    Check(coop.carry(0u) == C::Holds && coop.carry(1u) == C::Held && Word(m, kSecond + 0x60u) == 100u * 256u &&
          Word(m, kSecond + 0x64u) < 200u * 256u, "the button lifts the partner overhead");
    coop.PressCarry(0u);
    step(0u); step(0u);
    Check(coop.carry(0u) != C::Holds, "the button once more puts down");
    stand(kSecond, 110);
    step(0u);
    coop.PressCarry(1u);
    step(0u);
    Check(coop.carry(1u) == C::Holds && coop.carry(0u) == C::Held, "player 2 can lift as well");
    coop.PressCarry(1u);
    step(0u);
    stand(kFirst, 100); stand(kSecond, 110);
    step(0u);
    coop.PressCarry(0u);
    step(0u);
    step(0x20u);
    Check(coop.carry(0u) != C::Holds && static_cast<std::int32_t>(Word(m, kSecond + 108u)) < 0, "shoot throws");
    coop.Enable(false);
    Check(coop.carry(0u) == C::None, "and alone the button is gone again");
}
} // namespace

class Partner final : public double_rock::runtime::CoopPartner {
public:
    std::uint32_t player{};
    bool together{}, there{true};
    int left{};
    std::uint8_t kept[512]{};
    std::size_t size{};
    bool BeginStage(std::uint32_t, std::uint32_t (&)[2]) noexcept override { return true; }
    bool Step(std::uint16_t, std::uint32_t, std::uint16_t (&)[2]) noexcept override { return true; }
    bool playing() const noexcept override { return together; }
    std::uint32_t own_player() const noexcept override { return player; }
    bool linked() const noexcept override { return there; }
    void LeaveStage() noexcept override { ++left; together = false; }
    std::size_t TakeProgress(std::uint8_t* data, std::size_t capacity) noexcept override
    {
        for (std::size_t i = 0; i < size && i < capacity; ++i) data[i] = kept[i];
        return size;
    }
};

// Player 2's console finds the way to player 1's stage by itself.
void Follow(const Game& g)
{
    const std::uint32_t scenes = g.mm9 ? 0x803140C0u : 0x805336E8u, from = g.mm9 ? 8532u : 8952u;
    const std::uint32_t size = g.mm9 ? 300u : 360u;
    GuestMemory m;
    std::string error;
    m.MapAddressWindow(0x80000000u, 0x01800000u, double_rock::runtime::RegionKind::Ram, error);
    MegaCoop coop;
    Partner partner;
    coop.SetGame(g.mm9);
    coop.Enable(true);
    coop.SetPartner(&partner);
    double_rock::ppc::PPCState s{};
    const auto next = [&](std::uint32_t number) {
        s.gpr[3] = scenes; s.gpr[4] = number; s.lr = 0x80001234u;
        coop.SetScene(s, m);
        return Word(m, scenes);
    };
    std::uint32_t own = 0u;
    const auto presses = [&] {
        std::uint32_t all = 0u;
        for (int i = 0; i < 112; ++i) all |= coop.Steer(m, own);
        return all;
    };
    Check(next(0x02u) == 0x02000000u && next(4u) == 0x04000000u && next(0x01020304u) == 0x04030201u &&
              s.pc == 0x80001234u, "player 1's scenes are the game's own");
    partner.player = 1u;
    m.Write32(scenes, 0u);
    Check(presses() == 0x0110u, "player 2 goes through the menus without buttons");
    own = 0x0208u;
    Check(presses() == 0x0208u && !coop.asks_name(), "their own buttons work there: a new save asks for a name");
    own = 0u;
    Check(presses() == 0u, "and nothing else is pressed for a while after");
    for (int i = 0; i < 20; ++i) presses();
    Check(presses() == 0x0110u && coop.asks_name(), "then it goes on, and says what may be missing");
    own = 0x0208u;
    next(2u);
    Check(presses() == 0u && !coop.asks_name() && coop.at_select(), "and waits at the stage select");
    Check(next(4u) == 0x02010000u, "from which nothing else leads away");
    partner.size = size + 13u; // the difficulty, and how the mode was set up
    partner.kept[size] = 2u;
    for (std::uint32_t i = 0u; i < size; ++i) partner.kept[i] = static_cast<std::uint8_t>(i * 7u + 3u);
    Check((presses() & 0x0100u) != 0u, "until player 1 is in a stage");
    const bool entered = next(3u) == 0x00070000u;
    bool same = true;
    for (std::uint32_t i = 0u; i < size; ++i) same = same && Byte(m, scenes + from + i) == partner.kept[i];
    Check(g.mm9 || Byte(m, 0x80510668u) == 2u, "and with player 1's difficulty");
    Check(entered && same && Byte(m, scenes + from + size) == 0u && Byte(m, scenes + from - 1u) == 0u,
          "player 2 enters that stage with player 1's progress, and nothing beside it changes");
    next(0x102u);
    partner.kept[size + 2u] = 6u; // endless attack: scene 0x600
    Check(next(3u) == 0x00060000u, "a mode with a set-up of its own begins with that");
    m.Write8(scenes + from, 0x55u);
    Check(next(0x700u) == 0x00070000u && Byte(m, scenes + from) == partner.kept[0], "and then has what player 1 had");
    partner.size = 0u;
    Check(coop.Steer(m, 0x0208u) == 0x0208u, "the player has the buttons in the stage");
    partner.together = true;
    partner.left = 0;
    Check(next(0x0Du * 256u) == 0x000D0000u && next(0x800u) == 0x00080000u && partner.left == 0,
          "a death does not part them");
    Check(next(8u) == 0x02010000u && partner.left == 1, "after the stage player 2 is back at the select");
    const std::uint32_t main = g.mm9 ? 0x80301420u : 0x8050D3F0u;
    const auto mode = [&](std::uint32_t number) {
        s.gpr[3] = main; s.gpr[4] = number; s.lr = 0x80001234u;
        coop.SetMode(s, m);
        return Word(m, main + 4u);
    };
    m.Write32(main + 4u, 0x00001E00u);
    Check(mode(12u) == 0x03000000u && coop.unsaved(), "a game never played opens without its first set-up, and saves nothing");
    Check(mode(5u) == 0x05000000u && !coop.left_mode(), "the title comes first, and ends nothing");
    m.Write32(scenes, 0u);
    Check(mode(7u) == 0x06000000u && Word(m, scenes) == 0u && s.pc == 0x80001234u,
          "player 2 goes past the menus, to where a new game begins");
    if (!g.mm9) Check(mode(14u) == 0x06000000u && mode(15u) == 0x06000000u, "and past the story and the name");
    Check(!coop.left_mode() && mode(12u) == 0x0C000000u && !coop.left_mode(), "a save prompt does not end the game");
    mode(6u);
    partner.player = 0u;
    m.Write32(scenes, 0x0A000000u);
    Check(mode(7u) == 0x07000000u && !coop.left_mode(), "nor does a look at the page for loading");
    mode(6u);
    m.Write32(scenes, 0x02010000u);
    Check(mode(7u) == 0x07000000u && coop.left_mode(), "player 1 going back to the menus does");
    coop.ForgetLeaving();
    Check(mode(5u) == 0x05000000u && !coop.left_mode(), "once");
    mode(6u);
    m.Write32(scenes, 0x02010000u);
    coop.Restarted();
    m.Write32(scenes, 0u);
    Check(mode(5u) == 0x05000000u && !coop.left_mode() && !coop.unsaved(), "and a new start knows nothing of the last game");
    partner.player = 1u;
    partner.there = false;
    Check(mode(7u) == 0x07000000u, "without a connection the menus are the game's own");
    Check(next(6u) == 0x06000000u && coop.Steer(m, 0x10u) == 0x10u, "without a connection the game is the player's");
}

namespace {
// Nobody stays behind when the other moves on to another area.
void Together(const Game& g)
{
    std::printf("Mega Man %d, staying together\n", g.mm9 ? 9 : 10);
    GuestMemory m;
    std::string error;
    m.MapAddressWindow(0x80000000u, 0x01800000u, double_rock::runtime::RegionKind::Ram, error);
    const std::uint32_t camera = g.mm9 ? 0x80396D38u : 0x80467608u;
    m.Write32(g.slots, kFirst);
    m.Write32(g.second, kSecond);
    MegaCoop coop;
    coop.SetGame(g.mm9);
    coop.Enable(true);
    double_rock::ppc::PPCState s{};
    const auto put = [&](std::uint32_t object, int x, int y, std::uint32_t action) {
        m.Write32(object + 0x18u, g.mm9 ? 0x800ABB70u : 0x80064DE8u);
        m.Write32(object + 8u, 0x1000u);
        m.Write32(object + 0x10u, action << 16u);
        m.Write32(object + 0x60u, static_cast<std::uint32_t>(x * 256));
        m.Write32(object + 0x64u, static_cast<std::uint32_t>(y * 256));
        m.Write16(object + 184u, 28u);
    };
    const auto steps = [&](int n) {
        while (n-- > 0) {
            s.gpr[1] = 0x80700000u;
            coop.OnInputEnd(s, m);
        }
    };
    const auto together = [&] { return Word(m, kFirst + 0x60u) == Word(m, kSecond + 0x60u) &&
                                       Word(m, kFirst + 0x64u) == Word(m, kSecond + 0x64u); };
    m.Write32(camera, 0u);
    m.Write32(camera + 4u, 240u * 256u);
    put(kFirst, 40, 440, 0u); put(kSecond, 230, 300, 3u);
    steps(300);
    Check(!together() && coop.stats().fetched == 0u, "both in the picture: left alone, on a ladder too");
    if (!g.mm9) {
        // 0x8007520C: no climbing above the picture, whose middle the game gives player 1 only.
        m.Write32(kFirst + 580u, 0x58000u); m.Write32(kFirst + 584u, 0x16800u);
        steps(1);
        const std::uint32_t top = Word(m, kSecond + 584u) - 28672u;
        Check(Word(m, kSecond + 580u) == 0x58000u && top <= Word(m, kSecond + 0x64u), "player 2 may climb: it knows the picture too");
    }
    // Player 1 went up: the picture is the area above, player 2 on the ladder just below it.
    m.Write32(camera + 4u, 0u);
    put(kFirst, 40, 200, 1u); put(kSecond, 60, 260, 3u);
    steps(3);
    Check(!together(), "not at once");
    steps(30);
    Check(together() && coop.stats().fetched == 1u && (Word(m, kSecond + 0x10u) >> 16u & 0xFFu) == 0u,
          "player 2 on a ladder below the picture: beside player 1, standing");
    put(kFirst, 40, 200, 1u); put(kSecond, 60, 260, 2u);
    steps(40);
    Check(together(), "falling out of it: the same");
    m.Write32(camera + 4u, 240u * 256u); // up again
    put(kFirst, 40, 300, 3u); put(kSecond, 60, 300, 3u);
    steps(1);
    m.Write32(camera + 4u, 0u);
    put(kFirst, 40, 200, 3u); put(kSecond, 60, 260, 3u);
    steps(60);
    Check(!together(), "player 1 on a ladder: time to climb after");
    steps(70);
    Check(together() && (Word(m, kSecond + 0x10u) >> 16u & 0xFFu) == 3u, "but not for ever, and then on that ladder");
    // Player 2 went up alone: the same the other way round.
    put(kFirst, 40, 300, 0u); put(kSecond, 100, 200, 0u);
    steps(20);
    Check(!together(), "not at once");
    steps(20);
    Check(together() && coop.stats().taken_along == 1u && Word(m, kFirst + 0x64u) == 200u * 256u,
          "player 2 in the next area, player 1 below: beside player 2");
    put(kFirst, 40, 300, 9u); put(kSecond, 100, 200, 0u);
    steps(200);
    Check(!together(), "player 1 held by a script: left alone");
    put(kFirst, 40, 300, 0u); put(kSecond, 100, 300, 0u);
    steps(200);
    Check(!together(), "both out of it: nowhere to go");
    put(kFirst, 40, 300, 0u); put(kSecond, 100, 200, 7u);
    steps(60);
    Check(!together(), "nobody goes to a dead partner");
    m.Write32(camera + 4u, 240u * 256u);
    put(kFirst, 40, 440, 0u); put(kSecond, 100, 236, 7u);
    steps(60);
    Check(!together(), "the dead are left to the game");
}
// Two consoles, each with its own memory, joined by a line that takes three steps.
struct Line { std::uint16_t said[2][2048]{}; };
class Wire final : public double_rock::runtime::CoopPartner {
public:
    Line* line{};
    std::uint32_t player{};
    int at{};
    bool BeginStage(std::uint32_t, std::uint32_t (&)[2]) noexcept override { return true; }
    bool Step(std::uint16_t own, std::uint32_t, std::uint16_t (&both)[2]) noexcept override
    {
        line->said[player][at] = own;
        for (int i = 0; i < 2; ++i) both[i] = at < 3 ? std::uint16_t{0u} : line->said[i][at - 3];
        ++at;
        return true;
    }
    bool playing() const noexcept override { return true; }
    std::uint32_t own_player() const noexcept override { return player; }
    bool linked() const noexcept override { return true; }
    void LeaveStage() noexcept override {}
};

void Weapons(const Game& g)
{
    std::printf("Mega Man %d, weapons on two consoles\n", g.mm9 ? 9 : 10);
    const std::uint32_t selected = g.mm9 ? 268u : 272u, owned = g.mm9 ? 356u : 368u, weapon = g.mm9 ? 236u : 240u;
    const std::uint32_t change = g.mm9 ? 0x800B5894u : 0x8007402Cu, shown = g.mm9 ? 257u : 261u;
    const std::uint32_t count = g.mm9 ? 11u : 14u;
    static Line line;
    line = {};
    struct Console { GuestMemory m; MegaCoop coop; Wire wire; double_rock::ppc::PPCState s{}; } c[2];
    std::string error;
    int changes = 0;
    const auto action = [&](std::uint32_t object, std::uint32_t what, std::uint8_t state) {
        for (auto& x : c) {
            x.m.Write32(object + 0x10u, what << 16u);
            x.m.Write32(object + weapon, 0x09000000u | state);
        }
    };
    for (std::uint32_t i = 0u; i < 2u; ++i) {
        c[i].m.MapAddressWindow(0x80000000u, 0x01800000u, double_rock::runtime::RegionKind::Ram, error);
        c[i].m.Write32(g.slots, kFirst);
        c[i].m.Write32(g.second, kSecond);
        c[i].m.Write32(0x80700000u, 0x80700100u);
        for (const std::uint32_t object : {kFirst, kSecond}) {
            c[i].m.Write32(object + 0x18u, g.mm9 ? 0x800ABB70u : 0x80064DE8u);
            c[i].m.Write32(object + 8u, 0x1000u);
            c[i].m.Write32(object + 0x60u, 100u * 256u);
            c[i].m.Write32(object + 0x64u, 200u * 256u);
            c[i].m.Write16(object + 184u, 28u);
            c[i].m.Write32(object + owned, 0xFFFFFFFFu);
        }
        c[i].coop.SetGame(g.mm9);
        c[i].coop.Enable(true);
        c[i].wire.line = &line;
        c[i].wire.player = i;
        c[i].coop.SetPartner(&c[i].wire);
    }
    action(kFirst, 0u, 1u); action(kSecond, 0u, 1u);
    const auto steps = [&](int n) {
        while (n-- > 0)
            for (auto& x : c) {
                const int before = x.wire.at;
                for (int i = 0; i < 12; ++i) {
                    x.s.gpr[1] = 0x80700000u;
                    if (i == 0) x.s.lr = 0x80055554u;
                    x.s.pc = 0u;
                    x.coop.OnInputEnd(x.s, x.m);
                    if (x.s.pc == change) {
                        x.m.Write8(x.s.gpr[3] + selected, static_cast<std::uint8_t>(x.s.gpr[4]));
                        if (&x == &c[0]) ++changes;
                    }
                    if (x.s.pc == 0x80055554u || x.s.pc == 0x80081378u || x.s.pc == 0x8008136Cu) break;
                }
                if (x.wire.at != before + 1) ++failures;
            }
    };
    const auto have = [&](std::uint32_t first, std::uint32_t second) {
        bool good = true;
        for (auto& x : c) good = good && Byte(x.m, kFirst + selected) == first && Byte(x.m, kSecond + selected) == second;
        return good;
    };
    steps(12);
    c[0].coop.SelectWeapon(0u, 3u);
    steps(8);
    Check(have(3u, 0u), "player 1's choice is player 1's on both consoles");
    c[1].coop.SelectWeapon(1u, 5u);
    steps(8);
    Check(have(3u, 5u), "player 2's is player 2's");
    c[0].coop.SelectWeapon(0u, 7u); c[1].coop.SelectWeapon(1u, 2u);
    steps(8);
    Check(have(7u, 2u), "both at once: each their own");
    bool all = true;
    for (std::uint32_t w = 0u; w < count; ++w) {
        c[0].coop.SelectWeapon(0u, w); c[1].coop.SelectWeapon(1u, count - 1u - w);
        steps(9);
        all = all && have(w, count - 1u - w);
    }
    Check(all, "every weapon, for both");
    changes = 0;
    steps(30);
    Check(changes == 0, "and none is asked for twice");

    // The game takes another weapon; the same one is tapped while the first tap is under way.
    c[0].coop.SelectWeapon(0u, 4u);
    steps(4);
    for (auto& x : c) x.m.Write8(kFirst + selected, 0u);
    c[0].coop.SelectWeapon(0u, 4u);
    steps(12);
    Check(have(4u, 0u), "the same weapon again counts again");
    c[0].coop.SelectWeapon(0u, 6u);
    steps(8);
    Check(have(6u, 0u) && (line.said[0][c[0].wire.at - 1] >> 8u) == 0u, "and nothing is said for ever");

    // In the middle of a shot, charged: the old weapon's state is over.
    action(kFirst, 0u, 3u);
    for (auto& x : c) x.m.Write8(kFirst + shown, g.mm9 ? 14u : 15u);
    c[0].coop.SelectWeapon(0u, 1u);
    steps(8);
    Check(have(1u, 0u) && Byte(c[1].m, kFirst + weapon + 3u) == 1u && Byte(c[1].m, kFirst + weapon + 6u) == 3u &&
          Byte(c[1].m, kFirst + shown) == 0xFFu, "a shot under way ends, and its colour");
    action(kSecond, 3u, 1u);
    c[1].coop.SelectWeapon(1u, 8u);
    steps(8);
    Check(have(1u, 8u), "on a ladder too");
    action(kSecond, 6u, 1u); // hit
    c[1].coop.SelectWeapon(1u, 9u);
    steps(100);
    Check(have(1u, 8u), "hurt: not yet");
    action(kSecond, 0u, 1u);
    steps(2);
    Check(have(1u, 9u), "but as soon as it is over");
    for (auto& x : c) x.m.Write32(kSecond + owned, 1u);
    c[1].coop.SelectWeapon(1u, 2u);
    steps(8);
    Check(have(1u, 9u), "a weapon that is not owned stays out of reach");
}

// Mega Man 10 sets up some modes for one player: player 2's rooms are made as well.
void OnePlayerRooms()
{
    GuestMemory m;
    MegaCoop coop;
    coop.SetGame(false);
    double_rock::ppc::PPCState s{};
    const std::uint32_t entry = MegaCoop::kMakeRoom10.at, back = 0x80061EF0u;
    const auto ask = [&](std::uint32_t lr) {
        s.pc = entry; s.lr = lr; s.gpr[3] = 0x80597D40u; s.gpr[4] = 768u; s.gpr[5] = 2u; s.gpr[6] = 0u; s.gpr[7] = 320u; s.gpr[8] = 3u;
        coop.MakeRoom(s, m);
    };
    ask(back);
    Check(s.gpr[7] == 320u && s.lr == back, "Mega Man 10 alone: the game's own rooms");
    coop.Enable(true);
    ask(0x800619E8u);
    Check(s.gpr[7] == 320u && s.lr == 0x800619E8u, "two in a stage: the game makes them itself");
    ask(back);
    bool good = s.gpr[7] == 320u && s.gpr[4] == 768u;
    std::uint32_t made = 0u, pictures = 0u;
    for (int i = 0; i < 5 && s.lr == entry; ++i) {
        for (int r = 3; r < 13; ++r) s.gpr[r] = 0xDEADu;
        s.pc = entry;
        coop.MakeRoom(s, m);
        good = good && s.gpr[3] == 0x80597D40u && s.gpr[8] == 3u && s.gpr[9] == s.gpr[3] + s.gpr[7];
        made = made * 1000u + s.gpr[7];
        pictures += s.gpr[4];
    }
    Check(good && s.lr == back && made == 326327331u && pictures <= 731u, "two in Endless Attack: player 2's rooms too, no larger than what is free");
}
} // namespace

int main()
{
    for (const Game& game : kGames) Run(game), Carry(game), Follow(game), Together(game), Weapons(game);
    OnePlayerRooms();
    std::printf(failures == 0u ? "mega_coop: all tests passed\n" : "mega_coop: %u failed\n", failures);
    return failures == 0u ? 0 : 1;
}
