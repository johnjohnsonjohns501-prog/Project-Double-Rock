#pragma once

#include "double_rock/udp_transport.hpp"

#include <array>

namespace double_rock::net {

// Parties that anybody in the world can see and join. Whoever opens one says so again and
// again, with a name; a party is in the list only as long as its console is heard.
//
// The players find each other through public message servers (MQTT 3.1.1), without an
// account. Aloud goes only the name and a key made for this one visit. The address goes to
// the one who joins alone, locked with a secret only the two keys give (X25519,
// XChaCha20-Poly1305). That console does learn it: it has to, to play directly.
class WorldParties {
public:
    static constexpr std::size_t kServers = 2u, kKey = 32u, kParties = 24u;
    using Key = std::array<std::uint8_t, kKey>;
    static constexpr std::uint32_t kHereMs = 2000u, kGoneMs = 7000u, kOfferMs = 6000u;
    struct Party {
        Key key{};
        char name[UdpTransport::kNameText]{};
        std::uint32_t id{}, seen{}; // `id`: the same as on the Wi-Fi it is also seen in
        bool full{};                // it did not answer lately
    };

    struct Match {
        UdpAddress outside{}, home{}; // where the partner can be
        std::uint32_t tag{};          // known to the two only
        bool host{};                  // whose party it is
    };
    using Random = std::array<std::uint8_t, 64>;

    // `game`: only the same number meets. `random`: 64 bytes nobody can guess, new each time.
    void Open(std::uint32_t game, const Random& random, std::uint32_t now_ms) noexcept;
    void AddServer(const UdpAddress& server) noexcept;
    void Close() noexcept;
    // Own addresses; without the outside one nobody is offered anything.
    void SetOwn(const UdpAddress& outside, const UdpAddress& home) noexcept { outside_ = outside; home_ = home; }
    void Host(const char* name, std::uint32_t id) noexcept; // opens a party, seen by all
    bool Join(const Key& party) noexcept;
    void Leave() noexcept; // closes the own party, or gives up joining
    void Poll(std::uint32_t now_ms) noexcept;

    bool connected() const noexcept;
    bool joining() const noexcept { return role_ == Role::Joining; }
    // It did not answer: full, closed, or gone.
    bool refused() const noexcept { return refused_; }
    bool matched() const noexcept { return matched_; }
    const Match& match() const noexcept { return match_; }
    std::size_t count() const noexcept { return count_seen_; }
    const Party& party(std::size_t i) const noexcept { return seen_[i]; }

private:
    enum class Kind : std::uint8_t { Here = 1u, Offer = 2u, Accept = 3u, Left = 4u };
    enum class Role : std::uint8_t { None, Hosting, Joining };
    struct Server {
        UdpAddress at{};
        int socket{-1};
        std::uint8_t stage{}; // 0 none, 1 connecting, 2 greeted, 3 listening
        std::uint32_t since{}, sent{};
        std::size_t in_size{}, out_size{};
        std::uint8_t in[1536]{}, out[1024]{};
    };
    void NewKeys() noexcept;
    void Talk(Server& server) noexcept;
    void Drop(Server& server) noexcept;
    void Queue(Server& server, const std::uint8_t* data, std::size_t size) noexcept;
    void Say(Kind kind, const Key& to) noexcept;
    void Hear(const std::uint8_t* data, std::size_t size) noexcept;
    bool Secret(const Key& other, Key& key, std::uint32_t& tag) const noexcept;
    void Topic(bool all, char (&text)[48]) const noexcept;
    Party* Find(const Key& key) noexcept;

    std::array<Server, kServers> servers_{};
    std::array<Party, kParties> seen_{};
    std::size_t count_seen_{};
    char name_[UdpTransport::kNameText]{};
    Random pool_{};
    Key secret_{}, public_{}, other_{};
    std::uint32_t game_{}, count_{}, now_{}, id_{}, here_{}, offered_{}, said_{};
    Role role_{Role::None};
    bool matched_{}, refused_{};
    UdpAddress outside_{}, home_{};
    Match match_{};
};

} // namespace double_rock::net
