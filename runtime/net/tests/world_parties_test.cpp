// The list of parties, through a message server whose port is the first argument and which
// keeps what it hears in the file named second. Several consoles, one of them listening in.
#include "double_rock/world_parties.hpp"

#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace double_rock::net;
#define CHECK(x) do { if (!(x)) { std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while (0)

int main(int, char** words)
{
    const UdpAddress server{0x7F000001u, static_cast<std::uint16_t>(std::atoi(words[1]))};
    std::uint32_t now = 100000u;
    constexpr std::size_t kAll = 8;
    std::vector<std::unique_ptr<WorldParties>> p;
    for (std::size_t i = 0; i < kAll; ++i) {
        WorldParties::Random r{};
        for (std::size_t k = 0; k < r.size(); ++k) r[k] = static_cast<std::uint8_t>(k * 7u + i * 31u + 1u);
        p.push_back(std::make_unique<WorldParties>());
        p[i]->Open(i == 7 ? 10u : 9u, r, now);
        p[i]->AddServer(server);
        p[i]->SetOwn({0xCB007100u + static_cast<unsigned>(i), 24010u}, {0xC0A80100u + static_cast<unsigned>(i), 24010u});
    }
    const auto run = [&](std::uint32_t ms) { for (std::uint32_t t = 0; t < ms; t += 20u) { now += 20u; for (auto& x : p) x->Poll(now); usleep(400); } };
    const auto find = [&](std::size_t who, const char* name) -> const WorldParties::Party* {
        for (std::size_t i = 0; i < p[who]->count(); ++i) if (std::strcmp(p[who]->party(i).name, name) == 0) return &p[who]->party(i);
        return nullptr;
    };
    const auto pair = [&](std::size_t host, std::size_t guest) {
        CHECK(p[host]->matched() && p[guest]->matched());
        const auto &x = p[host]->match(), &y = p[guest]->match();
        CHECK(x.tag == y.tag && x.tag != 0u && x.host && !y.host);
        CHECK(x.outside.ip == 0xCB007100u + guest && y.outside.ip == 0xCB007100u + host && x.home.ip == 0xC0A80100u + guest);
    };
    run(1500);
    for (auto& x : p) CHECK(x->connected() && x->count() == 0u); // nobody has a party: an empty list
    p[0]->Host("Rock", 77u); p[1]->Host("Blues", 78u); run(3000);
    for (std::size_t i = 2; i < 7; ++i) CHECK(p[i]->count() == 2u && find(i, "Rock") != nullptr && find(i, "Rock")->id == 77u);
    CHECK(p[0]->count() == 1u && p[7]->count() == 0u); // not one's own; nothing of another game
    run(9000);
    CHECK(p[2]->count() == 2u); // said again and again, and still there once
    WorldParties::Key rock = find(2, "Rock")->key; const auto blues = find(2, "Blues")->key;
    // Two want the same one: the first gets in, the other learns that it is full.
    CHECK(p[2]->Join(rock) && p[3]->Join(rock));
    run(1500);
    CHECK(p[2]->matched() != p[3]->matched() && find(4, "Rock") == nullptr); // full: gone from every list
    const std::size_t in = p[2]->matched() ? 2 : 3, out = 5 - in;
    pair(0, in); run(7000); CHECK(p[out]->refused());
    CHECK(p[out]->Join(blues)); run(1500); pair(1, out);
    // The party goes on later under a new key; the old one leads nowhere.
    p[in]->Leave(); p[0]->Host("Rock", 79u); run(3000);
    CHECK(find(4, "Rock") != nullptr && find(4, "Rock")->key != rock);
    CHECK(p[5]->Join(find(5, "Rock")->key)); run(1500); pair(0, 5);
    // Closed, and one that vanishes without a word: both out of the list.
    p[4]->Host("Forte", 1u); run(2500); CHECK(find(6, "Forte") != nullptr);
    p[4]->Leave(); run(500); CHECK(find(6, "Forte") == nullptr);
    p[4]->Host("Forte", 1u); run(2500); CHECK(find(6, "Forte") != nullptr);
    p[4]->SetOwn({}, {}); run(8000); CHECK(find(6, "Forte") == nullptr);
    CHECK(!p[6]->Join(rock));
    for (auto& x : p) x->Close();
    // No address in anything the server heard.
    FILE* f = std::fopen(words[2], "rb"); std::string all; char part[4096];
    for (std::size_t n; (n = std::fread(part, 1, sizeof part, f)) != 0u;) all.append(part, n);
    std::fclose(f);
    CHECK(all.size() > 2000u && all.find("Rock") != std::string::npos);
    CHECK(all.find(std::string("\xCB\x00\x71", 3)) == std::string::npos && all.find("\xC0\xA8\x01") == std::string::npos);
    std::puts("world_parties: all tests passed");
}
