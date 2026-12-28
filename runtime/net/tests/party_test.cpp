// A party of two, over a way that loses, doubles and reorders packets.
#include "double_rock/party.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <vector>

using namespace double_rock::net;
#define CHECK(x) do { if (!(x)) { std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while (0)
using Phase = Party::Phase;

struct Way final : Transport {
    std::deque<std::vector<std::uint8_t>>* to{}; std::deque<std::vector<std::uint8_t>> in; unsigned lose{};
    bool cut{};
    bool Send(const std::uint8_t* d, std::size_t n) noexcept override
    {
        if (cut || static_cast<unsigned>(std::rand()) % 100u < lose) return true;
        std::vector<std::uint8_t> p(d, d + n);
        if (lose != 0u && std::rand() % 4 == 0) to->push_front(p); else to->push_back(p);
        if (lose != 0u && std::rand() % 6 == 0) to->push_back(p);
        return true;
    }
    std::size_t Receive(std::uint8_t* d, std::size_t n) noexcept override
    {
        if (in.empty()) return 0u;
        auto p = in.front(); in.pop_front();
        if (p.size() > n) return 0u;
        std::memcpy(d, p.data(), p.size()); return p.size();
    }
};

int main()
{
    for (unsigned lose : {0u, 40u}) for (int seed = 0; seed < 200; ++seed) {
        std::srand(static_cast<unsigned>(seed));
        Way a, b; a.to = &b.in; b.to = &a.in; a.lose = b.lose = lose;
        Party host, guest; std::uint32_t now = 5000u;
        const auto run = [&](std::uint32_t ms) { for (std::uint32_t t = 0; t < ms; t += 16u) { now += 16u; host.Poll(now); guest.Poll(now); } };
        host.Open(a, true, now); guest.Open(b, false, now);
        host.SetOwn(7u, true, 0x1Fu, "Rock");
        CHECK(!host.CanStart());
        run(4000);
        CHECK(host.heard() && guest.heard() && !host.CanStart() && !host.StartGame(now)); // not ready yet
        CHECK(std::strcmp(guest.other().name, "Rock") == 0 && guest.other().content == 0x1Fu && !guest.Called());
        guest.SetOwn(3u, true, 3u, "Forte");
        run(4000);
        CHECK(host.other().character == 3u && host.other().ready && host.CanStart() && !guest.CanStart());
        for (int game = 0; game < 5; ++game) {
            CHECK(host.StartGame(now) && !host.CanStart());
            for (int i = 0; i < 400 && !guest.Called(); ++i) run(16);
            CHECK(guest.Called()); guest.Follow(now); CHECK(!guest.Called());
            run(3000);
            CHECK(!host.OtherEnded() && !guest.OtherEnded() && host.other().phase == Phase::Game);
            Party &first = game % 2 == 0 ? host : guest, &second = game % 2 == 0 ? guest : host;
            first.EndGame(now); CHECK(!first.OtherEnded());
            for (int i = 0; i < 400 && !second.OtherEnded(); ++i) run(16);
            CHECK(second.OtherEnded()); CHECK(!guest.Called()); // not called back into the old one
            second.EndGame(now); CHECK(!second.OtherEnded());
            run(3000);
            CHECK(!guest.Called() && host.CanStart() && !host.Gone(now) && !guest.Gone(now));
        }
        // Both leave the same game at once.
        host.StartGame(now); for (int i = 0; i < 400 && !guest.Called(); ++i) run(16);
        guest.Follow(now); run(3000); host.EndGame(now); guest.EndGame(now); run(3000);
        CHECK(host.CanStart() && !guest.Called());
        // What belongs to a game goes through untouched.
        a.lose = b.lose = 0u; run(100);
        const std::uint8_t x[3]{1, 2, 3}; std::uint8_t y[64];
        host.Send(x, 3); CHECK(guest.Receive(y, 64) == 3u && y[2] == 3u);
        if (seed % 3 == 0) { host.Remove(now); run(100); CHECK(guest.removed() && guest.Gone(now) && !host.open()); }
        else if (seed % 3 == 1) { guest.Close(now); run(100); CHECK(host.Gone(now) && !guest.open()); }
        else { a.cut = b.cut = true; run(5000); CHECK(!host.Gone(now)); run(2000); CHECK(host.Gone(now) && guest.Gone(now) && !guest.removed()); }
    }
    std::puts("party: all tests passed");
}
