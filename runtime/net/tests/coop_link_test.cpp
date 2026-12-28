// Two links over a radio that loses, repeats, delays and reorders packets.
#include "double_rock/coop_session.hpp"

#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using namespace double_rock::net;
#define CHECK(x) do { if (!(x)) { std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while (0)

struct Air {
    struct Packet { std::uint32_t due; std::vector<std::uint8_t> bytes; };
    std::vector<Packet> to[2];
    std::mt19937 random{7u};
    std::uint32_t now{}, loss{}, twice{}, late{}, far{};
    bool cut{};
};
struct End final : Transport {
    Air& air; int me;
    End(Air& a, int m) : air(a), me(m) {}
    bool Send(const std::uint8_t* d, std::size_t n) noexcept override {
        const int copies = air.random() % 100u < air.twice ? 2 : 1;
        for (int i = 0; i < copies; ++i) {
            if (air.cut || air.random() % 100u < air.loss) continue;
            air.to[1 - me].push_back({air.now + air.far + static_cast<std::uint32_t>(air.late ? air.random() % air.late : 0u), {d, d + n}});
        }
        return true;
    }
    std::size_t Receive(std::uint8_t* d, std::size_t cap) noexcept override {
        auto& q = air.to[me];
        for (std::size_t i = 0u; i < q.size(); ++i) {
            if (q[i].due > air.now) continue;
            const auto b = q[i].bytes; q.erase(q.begin() + i);
            if (b.size() > cap) return 0u;
            std::copy(b.begin(), b.end(), d); return b.size();
        }
        return 0u;
    }
};
struct Pair {
    Air air; End a{air, 0}, b{air, 1}; CoopLink l[2];
    void Open(std::uint32_t g0 = 5u, std::uint32_t g1 = 5u, bool h1 = false, std::uint32_t delay = CoopLink::kDelay) {
        l[0].Open(a, true, g0, 1u, {11u, 12u}, air.now, delay); l[1].Open(b, h1, g1, 1u, {21u, 22u}, air.now);
    }
    void Tick(std::uint32_t ms) { while (ms--) { ++air.now; l[0].Poll(air.now); l[1].Poll(air.now); } }
};
static std::uint16_t Press(int who, std::uint32_t step) { return static_cast<std::uint16_t>((step * 2654435761u >> 13) ^ (who ? 0x5A5Au : 0u)); }

static std::uint32_t ended[2]; // the delays at the end of the last game
static std::uint32_t Play(std::uint32_t loss, std::uint32_t twice, std::uint32_t late, std::uint32_t steps, std::uint32_t limit, std::uint32_t far = 0u, std::uint32_t delay = CoopLink::kDelay, std::uint32_t slower = 17u)
{
    Pair p; p.air.loss = loss; p.air.twice = twice; p.air.late = late; p.air.far = far;
    p.Open(5u, 5u, false, delay); p.Tick(900);
    CHECK(p.l[0].state() == LinkState::Ready && p.l[1].state() == LinkState::Ready);
    CHECK(p.l[1].other_seeds()[0] == 11u && p.l[0].other_seeds()[1] == 22u);
    CHECK(p.l[0].delay() == delay && p.l[1].delay() == delay); // the host's, on both
    p.l[0].Start(p.air.now); p.Tick(40); p.l[1].Start(p.air.now); // not at the same moment
    std::vector<CoopLink::Buttons> got[2]; std::uint32_t begin = p.air.now;
    while (got[0].size() < steps || got[1].size() < steps) {
        ++p.air.now; CHECK(p.air.now - begin < limit);
        for (int i = 0; i < 2; ++i) {
            // One of them is a slower console: 16 and 17 ms per step.
            CoopLink::Buttons out; if (p.air.now % (i ? slower : 16u)) { p.l[i].Poll(p.air.now); continue; }
            const std::uint32_t at = p.l[i].step();
            if (p.l[i].Step(Press(i, at), out, p.air.now)) {
                got[i].push_back(out);
                if (at % 32u == 31u) p.l[i].Check(at, at * 31u);
            }
            CHECK(p.l[i].state() == LinkState::Playing);
        }
    }
    for (std::uint32_t s = 0u; s < steps; ++s) for (int i = 0; i < 2; ++i) {
        CHECK(got[0][s].player[i] == got[1][s].player[i]);
        // The buttons of some step before it, no longer ago than the longest delay.
        bool known = s < delay && got[0][s].player[i] == 0u;
        for (std::uint32_t d = delay; !known && d <= CoopLink::kLongestDelay + 1u && d <= s; ++d)
            known = got[0][s].player[i] == Press(i, s - d);
        CHECK(known);
    }
    CHECK(p.l[0].checked() > 0u && p.l[0].rejected() == 0u);
    for (int i = 0; i < 2; ++i) ended[i] = p.l[i].delay();
    return p.air.now - begin;
}

int main()
{
    const std::uint32_t good = Play(0, 0, 0, 3000, 60000), bad = Play(20, 10, 25, 3000, 200000);
    std::printf("3000 steps: %u ms on a good connection, %u ms losing 20%%\n", good, bad);
    CHECK(good < 53000u);
    // Over the internet: 60 ms each way and uneven. The longer delay keeps the speed.
    const std::uint32_t slow = Play(2, 0, 20, 3000, 300000, 60, 3), far = Play(2, 0, 20, 3000, 300000, 60, 7);
    std::printf("60 ms away: %u ms with a delay of 3, %u ms with 7\n", slow, far);
    CHECK(far < 54500u && slow < 54500u && ended[0] == 7u); // starting short, it finds the delay itself
    const std::uint32_t grown = Play(2, 0, 20, 3000, 300000, 60, 2);
    std::printf("60 ms away: %u ms from 2, delays %u and %u\n", grown, ended[0], ended[1]);
    CHECK(grown < 54500u && ended[0] > 3u && ended[1] > 3u);
    // Two steps are just enough for 25 ms each way.
    const std::uint32_t near = Play(1, 0, 15, 3000, 300000, 25);
    std::printf("25 ms away: %u ms, delays %u and %u\n", near, ended[0], ended[1]);
    CHECK(near < 54000u);
    // A console half as fast on a good line: the delay does not grow for that.
    const std::uint32_t half = Play(0, 0, 0, 1500, 60000, 0, CoopLink::kDelay, 33u);
    std::printf("a slow console: %u ms, delays %u and %u\n", half, ended[0], ended[1]);
    CHECK(half < 50500u && ended[0] == CoopLink::kDelay && ended[1] == CoopLink::kDelay);
    (void)Play(5, 5, 40, 2000, 400000, 180, 12);
    { // whoever is alone waits without giving up; a late partner still gets in
        Pair p; p.air.cut = true; p.Open(); p.Tick(20000);
        CHECK(p.l[0].state() == LinkState::Greeting); p.air.cut = false; p.Tick(100);
        CHECK(p.l[0].state() == LinkState::Ready && p.l[1].state() == LinkState::Ready); }
    { Pair p; p.Open(5u, 6u); p.Tick(50); CHECK(p.l[0].end() == LinkEnd::OtherGame && p.l[1].end() == LinkEnd::OtherGame);
      CHECK(p.l[0].other_game() == 6u && p.l[1].other_game() == 5u); }
    { Pair p; p.Open(5u, 5u, true); p.Tick(50); CHECK(p.l[0].end() == LinkEnd::SameRole && p.l[1].end() == LinkEnd::SameRole); }
    { // player 1's progress reaches player 2 while that one is still in the menus
        Air air; air.loss = 30; End a{air, 0}, b{air, 1}; CoopSession s[2]; s[0].Connect(&a, true); s[1].Connect(&b, false);
        std::uint8_t give[360], take[512]{}; for (int i = 0; i < 360; ++i) give[i] = static_cast<std::uint8_t>(i * 11 + 5);
        CoopSession::Seeds x{1u, 2u}, y{3u, 4u}; s[0].GiveProgress(give, sizeof give); std::size_t got = 0u;
        for (int i = 0; i < 3000 && got == 0u; ++i) { ++air.now; (void)s[0].BeginStage(9u, x, air.now); s[1].Listen(air.now); got = s[1].TakeProgress(take, sizeof take, air.now); }
        CHECK(got == 360u && std::equal(give, give + 360, take) && s[1].other_stage() == 9u);
        CHECK(s[1].TakeProgress(take, 100u, air.now) == 0u && s[1].TakeProgress(take, sizeof take, air.now + 2000u) == 0u);
        bool in[2]{}; for (int i = 0; i < 5000 && !(in[0] && in[1]); ++i) { ++air.now; in[0] = in[0] || s[0].BeginStage(9u, x, air.now); in[1] = in[1] || s[1].BeginStage(9u, y, air.now); if (in[0]) s[0].Poll(air.now); if (in[1]) s[1].Poll(air.now); }
        CHECK(s[0].playing() && s[1].playing() && x == y);
        // The stage ends for both; the next one begins on one side first.
        s[0].LeaveStage(air.now); s[1].LeaveStage(air.now); CHECK(!s[0].playing() && !s[1].playing());
        for (int i = 0; i < 9000; ++i) { ++air.now; s[0].Listen(air.now); s[1].Listen(air.now); }
        give[0] ^= 1u; s[0].GiveProgress(give, sizeof give); got = 0u;
        for (int i = 0; i < 3000 && (got == 0u || take[0] != give[0]); ++i) { ++air.now; (void)s[0].BeginStage(10u, x, air.now); s[1].Listen(air.now); got = s[1].TakeProgress(take, sizeof take, air.now); }
        CHECK(got == 360u && take[0] == give[0] && s[1].other_stage() == 10u); }
    { // leaving, and vanishing
        Pair p; p.Open(); p.Tick(100); p.l[1].Close(); p.Tick(5);
        CHECK(p.l[1].end() == LinkEnd::LeftHere && p.l[0].end() == LinkEnd::LeftThere); }
    { Pair p; p.Open(); p.Tick(100); p.l[0].Start(p.air.now); p.l[1].Start(p.air.now); p.Tick(50); p.air.cut = true;
        p.Tick(4000); CHECK(p.l[0].state() == LinkState::Playing); p.Tick(1200);
        CHECK(p.l[0].end() == LinkEnd::Silent && p.l[1].end() == LinkEnd::Silent);
        CoopLink::Buttons out; CHECK(!p.l[0].Step(1u, out, p.air.now)); }
    { // one step at a time with nobody answering: waits, never invents buttons
        Pair p; p.Open(); p.Tick(100); p.l[0].Start(p.air.now); CoopLink::Buttons out;
        for (int i = 0; i < 100; ++i) CHECK(!p.l[0].Step(9u, out, p.air.now));
        CHECK(p.l[0].step() == 0u && p.l[0].waits() == 100u); }
    { // different games are noticed
        Pair p; p.Open(); p.Tick(100); p.l[0].Start(p.air.now); p.l[1].Start(p.air.now); p.l[0].Check(31u, 1u); p.l[1].Check(31u, 2u); p.Tick(50);
        CHECK(p.l[0].end() == LinkEnd::Diverged && p.l[1].end() == LinkEnd::Diverged); }
    { // rubbish
        Pair p; p.Open(); p.Tick(100); p.l[0].Start(p.air.now); p.l[1].Start(p.air.now); std::mt19937 r{3u};
        for (int i = 0; i < 20000; ++i) { std::vector<std::uint8_t> b(r() % 80u); for (auto& x : b) x = static_cast<std::uint8_t>(r());
            if (b.size() > 7u && i % 2) { const std::uint8_t h[8] = {0x32, 0x43, 0x52, 0x44, static_cast<std::uint8_t>(CoopLink::kVersion), static_cast<std::uint8_t>(r() % 6u), 0, static_cast<std::uint8_t>(r())}; std::copy(h, h + 8, b.begin()); if (b.size() > 11u) { b[8] = 5; b[9] = b[10] = b[11] = 0; } if (b.size() > 31u) { b[28] = 1; b[29] = b[30] = b[31] = 0; } if (b[5] == 3) b[5] = 2; }
            p.air.to[0].push_back({p.air.now, b}); if (i % 16 == 0) p.Tick(1); }
        p.Tick(100); CHECK(p.l[0].state() == LinkState::Playing && p.l[0].rejected() > 0u); }
    { // sessions: one after the other, the later one arriving late, with old packets about
        Air air; air.loss = 10; air.late = 30; air.twice = 10; End a{air, 0}, b{air, 1}; CoopSession s[2]; s[0].Connect(&a, true); s[1].Connect(&b, false);
        for (std::uint32_t stage = 1u; stage <= 6u; ++stage) {
            CoopSession::Seeds seeds[2] = {{stage * 10u, stage * 10u + 1u}, {7u, 8u}}; bool in[2]{}; std::uint32_t late = air.now + (stage % 2u ? 700u : 0u);
            for (int t = 0; !(in[0] && in[1]); ++t) { ++air.now; CHECK(t < 5000); for (int i = 0; i < 2; ++i) if (!in[i] && (i == int(stage % 2u) || air.now > late)) in[i] = s[i].BeginStage(stage, seeds[i], air.now); else s[i].Poll(air.now); }
            CHECK(seeds[1] == seeds[0] && seeds[0][0] == stage * 10u);
            std::uint32_t n[2]{}, sum[2]{};
            for (int t = 0; n[0] < 200u || n[1] < 200u; ++t) { ++air.now; CHECK(t < 60000); for (int i = 0; i < 2; ++i) { CoopLink::Buttons o; if (n[i] < 200u && air.now % 16u == 0u && s[i].Step(Press(i, n[i]), n[i], o, air.now)) { CHECK(s[i].playing()); ++n[i]; sum[i] = sum[i] * 31u + o.player[0] + o.player[1] * 7u; } else s[i].Poll(air.now); } }
            CHECK(sum[0] == sum[1] && s[0].link().checked() > 3u);
            for (int t = 0; t < 300; ++t) { ++air.now; s[0].Poll(air.now); s[1].Poll(air.now); } // loading
        }
        s[0].Disconnect(); for (int t = 0; t < 100; ++t) { ++air.now; s[1].Poll(air.now); } CHECK(!s[1].playing() && s[1].link().end() == LinkEnd::LeftThere);
        CoopLink::Buttons o; CHECK(s[1].Step(1u, 0u, o, air.now)); CHECK(!s[1].waiting()); }
    { // one plays a stage alone, then both meet again although their counts differ
        Air air; End a{air, 0}, b{air, 1}; CoopSession s[2]; s[0].Connect(&a, true); s[1].Connect(&b, false); CoopSession::Seeds x{1u, 2u}, y{3u, 4u};
        int t = 0; while (!s[0].BeginStage(1u, x, air.now)) { ++air.now; CHECK(++t < 130000); } CHECK(t >= 119000 && !s[0].playing());
        CoopLink::Buttons o; CHECK(s[0].Step(1u, 0u, o, air.now)); air.now += 1000u;
        bool in[2]{}; for (t = 0; !(in[0] && in[1]); ++t) { ++air.now; CHECK(t < 5000); if (!in[0]) in[0] = s[0].BeginStage(2u, x, air.now); else s[0].Poll(air.now); if (!in[1]) in[1] = s[1].BeginStage(2u, y, air.now); else s[1].Poll(air.now); }
        CHECK(s[0].playing() && s[1].playing() && x == y); }
    std::puts("coop_link: all tests passed");
}
