// Real sockets on this PC: rooms, a stranger, another game, and nothing beyond the home.
#include "double_rock/coop_session.hpp"
#include "double_rock/udp_transport.hpp"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace double_rock::net;
#define CHECK(x) do { if (!(x)) { std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while (0)

int main()
{
    const auto local = [](unsigned a, unsigned b, unsigned c, unsigned d) { return UdpTransport::Local(a << 24 | b << 16 | c << 8 | d); };
    CHECK(local(192, 168, 1, 20) && local(10, 0, 0, 7) && local(172, 16, 0, 1) && local(172, 31, 255, 1) && local(169, 254, 3, 3) && local(255, 255, 255, 255));
    CHECK(!local(8, 8, 8, 8) && !local(172, 15, 0, 1) && !local(172, 32, 0, 1) && !local(192, 169, 0, 1) && !local(11, 0, 0, 1) && !local(203, 0, 113, 9) && !local(100, 64, 0, 1) && !local(0, 0, 0, 0) && !local(224, 0, 0, 1));
    char name[UdpTransport::kNameText];
    CHECK(UdpTransport::CleanName("  My  room\n ", name) && std::strcmp(name, "My room") == 0);
    CHECK(UdpTransport::CleanName("abcdefghijklmnopqrstuvw", name) && std::strlen(name) == 16u);
    CHECK(!UdpTransport::CleanName("", name) && !UdpTransport::CleanName(" \x01\xC3\xA9", name));

    { // rooms: found by name, entered, and gone when closed
        UdpTransport h, wrong, right, other, blind;
        CHECK(h.Open(true, 9u, 11u) && right.Open(false, 9u, 33u) && other.Open(false, 10u, 44u) && blind.Open(false, 9u, 55u));
        std::uint32_t t = 1000u;
        const auto run = [&](int n) { for (int i = 0; i < n; ++i, t += 5u) { h.Poll(t); right.Poll(t); other.Poll(t); blind.Poll(t); usleep(60); } };
        right.Look(0x7F000009u); other.Look(0x7F000009u);
        run(400);
        CHECK(right.rooms() == 0u); // not opened yet
        h.OpenRoom("Living room");
        run(400);
        CHECK(right.rooms() == 1u && std::strcmp(right.room(0).name, "Living room") == 0 && !h.together());
        CHECK(other.rooms() == 1u && !other.Enter(other.room(0))); // seen, but another game
        blind.Enter({{0x7F000001u, UdpTransport::kPort}, 5u, 9u, 0u, "x"}); // not this room
        run(400);
        CHECK(!blind.together() && !h.together());
        blind.Close();
        const UdpTransport::Room found = right.room(0);
        CHECK(right.Enter(found));
        run(600);
        CHECK(h.together() && right.together());
        run(1000);
        CHECK(other.rooms() == 0u); // taken
        UdpTransport out; CHECK(out.Open(false, 9u, 66u));
        CHECK(out.Enter({{0x08080808u, UdpTransport::kPort}, 5u, 9u, 0u, "x"}) && !out.Send(reinterpret_cast<const std::uint8_t*>("x"), 1u)); }
    UdpTransport host, join, late;
    CHECK(host.Open(true, 9u, 1000u) && join.Open(false, 9u, 2000u) && late.Open(false, 9u, 3000u));
    std::uint32_t now = 1000u;
    const auto tick = [&] { now += 5u; usleep(200); };
    for (int i = 0; i < 100; ++i) { host.Poll(now); join.Poll(now); tick(); }
    CHECK(!host.together() && !join.together());
    const auto enter = [&](UdpTransport& who) { who.Look(0x7F000009u); for (int i = 0; i < 600 && who.rooms() == 0u; ++i) { host.Poll(now); who.Poll(now); tick(); } CHECK(who.rooms() == 1u && who.Enter(who.room(0))); };
    host.OpenRoom("A");
    late.Look(0x7F000009u);
    for (int i = 0; i < 600 && late.rooms() == 0u; ++i) { host.Poll(now); late.Poll(now); tick(); }
    CHECK(late.rooms() == 1u);
    const UdpTransport::Room room = late.room(0);
    enter(join);
    for (int i = 0; i < 400 && !(host.together() && join.together()); ++i) { host.Poll(now); join.Poll(now); tick(); }
    CHECK(host.together() && join.together() && host.Delay(17u) == CoopLink::kDelay);
    CHECK(late.Enter(room));
    for (int i = 0; i < 300; ++i) { late.Poll(now); host.Poll(now); join.Poll(now); tick(); }
    CHECK(!late.together()); // somebody else plays there

    CoopSession s[2];
    s[0].Connect(&host, true); s[1].Connect(&join, false);
    s[0].SetDelay(6u);
    CoopSession::Seeds seeds[2] = {{1u, 2u}, {3u, 4u}};
    bool in[2]{};
    for (int t = 0; !(in[0] && in[1]); ++t) {
        CHECK(t < 5000);
        for (int i = 0; i < 2; ++i) if (!in[i]) in[i] = s[i].BeginStage(4u, seeds[i], now); else s[i].Poll(now);
        tick();
    }
    CHECK(seeds[0] == seeds[1] && s[1].link().delay() == 6u);
    std::uint32_t n[2]{}, sum[2]{};
    const std::uint8_t noise[40]{0x32, 0x43, 0x52, 0x44, 2, 3};
    for (int t = 0; n[0] < 600u || n[1] < 600u; ++t) {
        CHECK(t < 60000);
        if (t % 7 == 0) late.Send(noise, sizeof(noise)); // a farewell from a stranger
        for (int i = 0; i < 2; ++i) {
            CoopLink::Buttons o;
            if (n[i] < 600u && s[i].Step(static_cast<std::uint16_t>(n[i] * (3u + i)), n[i], o, now)) {
                CHECK(s[i].playing()); ++n[i]; sum[i] = sum[i] * 31u + o.player[0] + o.player[1] * 7u;
            } else s[i].Poll(now);
        }
        tick();
    }
    CHECK(sum[0] == sum[1]);
    join.Close();
    for (int i = 0; i < 1700; ++i) { host.Poll(now); now += 5u; }
    CHECK(!host.together());
    // Somebody else, or the same player started anew, can take the place.
    for (int i = 0; i < 400 && !(host.together() && late.together()); ++i) { host.Poll(now); late.Poll(now); tick(); }
    CHECK(host.together() && late.together());

    // A console with another game or version knocks all the time: both are told, and the
    // right partner still gets in.
    {
        host.Close();
        UdpTransport h, wrong, right;
        CHECK(h.Open(true, 9u, 11u) && wrong.Open(false, 10u, 22u) && right.Open(false, 9u, 33u));
        h.OpenRoom("B");
        wrong.Enter({{0x7F000001u, UdpTransport::kPort}, 1u, 10u, 0u, "x"});
        for (int i = 0; i < 300 && !(h.other_game() && wrong.other_game()); ++i) { h.Poll(now); wrong.Poll(now); tick(); }
        CHECK(h.other_game() && wrong.other_game() && !h.together() && !wrong.together());
        right.Look(0x7F000009u);
        for (int i = 0; i < 600 && right.rooms() == 0u; ++i) { h.Poll(now); wrong.Poll(now); right.Poll(now); tick(); }
        CHECK(right.rooms() == 1u && right.Enter(right.room(0)));
        for (int i = 0; i < 400 && !(h.together() && right.together()); ++i) { h.Poll(now); wrong.Poll(now); right.Poll(now); tick(); }
        CHECK(h.together() && right.together() && !wrong.together() && !right.other_game());
    }
    { // the world: a server tells the address, both call, a stranger gets nothing
        const int server = socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in at{}; at.sin_family = AF_INET; at.sin_addr.s_addr = htonl(0x7F000001u);
        socklen_t length = sizeof(at);
        CHECK(bind(server, reinterpret_cast<sockaddr*>(&at), length) == 0 && getsockname(server, reinterpret_cast<sockaddr*>(&at), &length) == 0);
        const UdpAddress where{0x7F000001u, ntohs(at.sin_port)};
        UdpTransport a, b, stranger;
        CHECK(a.Open(false, 9u, 101u) && b.Open(false, 9u, 202u) && stranger.Open(false, 9u, 303u));
        a.AskOutside(where, now); a.CallBoth(where, where, 1u, true);
        std::uint8_t packet[128];
        CHECK(recv(server, packet, sizeof packet, MSG_DONTWAIT) < 0); // not without World()
        a.World(); b.World(); stranger.World();
        a.AskOutside(where, now);
        sockaddr_in from{}; length = sizeof(from);
        CHECK(recvfrom(server, packet, sizeof(packet), 0, reinterpret_cast<sockaddr*>(&from), &length) == 20);
        std::uint8_t answer[40]{1, 1, 0, 20}; std::memcpy(answer + 4, packet + 4, 16);
        const std::uint8_t body[20] = {0x80, 0x22, 0, 3, 'a', 'b', 'c', 0, 0, 0x20, 0, 8, 0, 1, 0x21 ^ 0x12, 0x12 ^ 0x34, 0x21 ^ 203, 0x12 ^ 0, 0xA4 ^ 113, 0x42 ^ 9};
        std::memcpy(answer + 20, body, 20);
        for (std::size_t cut = 20u; cut < 40u; ++cut) { sendto(server, answer, cut, 0, reinterpret_cast<sockaddr*>(&from), length); a.Poll(now); }
        CHECK(a.outside().port == 0u);
        sendto(server, answer, 40, 0, reinterpret_cast<sockaddr*>(&from), length);
        for (int i = 0; i < 50 && a.outside().port == 0u; ++i) { a.Poll(now); tick(); }
        CHECK(a.outside().port == 0x1234u && a.outside().ip == 0xCB007109u);
        const UdpAddress nowhere{0x7F000001u, 9u}, ha{0x7F000001u, a.port()}, hb{0x7F000001u, b.port()};
        stranger.CallBoth(ha, hb, 8u, false);
        a.CallBoth(nowhere, hb, 7u, true); // reached at home only
        for (int i = 0; i < 300; ++i) { a.Poll(now); stranger.Poll(now); tick(); }
        CHECK(!a.together() && !stranger.together());
        b.CallBoth(ha, nowhere, 7u, false);
        for (int i = 0; i < 500 && !(a.together() && b.together()); ++i) { a.Poll(now); b.Poll(now); stranger.Poll(now); tick(); }
        CHECK(a.together() && b.together() && a.host() && !b.host() && !stranger.together());
        const std::uint8_t word[3]{1, 2, 3}; std::uint8_t got[100];
        stranger.Send(word, 3u); CHECK(a.Send(word, 3u)); usleep(3000);
        std::size_t n = 0u; for (int i = 0; i < 100 && n != 3u; ++i) { n = b.Receive(got, sizeof got); usleep(200); }
        CHECK(n == 3u);
        close(server);
    }
    std::puts("udp_transport: all tests passed");
}
