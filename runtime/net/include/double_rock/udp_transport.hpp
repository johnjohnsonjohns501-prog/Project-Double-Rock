#pragma once

#include "double_rock/coop_link.hpp"

namespace double_rock::net {

// Two consoles on one home network, directly: there is no server between them. Plain UDP
// sockets, so it also runs on a PC. Knows nothing of the game.
//
// Unless World() was called, nothing ever leaves that network: packets go to and are taken from local addresses only
// (Local), and are marked not to be passed on by a router. So nobody outside can learn the
// home's internet address from the game, and no server is asked for it.
//
// Before anything else the two knock: small packets until each has heard the other. The
// same packets measure how long the way takes and keep a home router's way open while
// nobody plays. Only the one who knocked is listened to.
struct UdpAddress {
    std::uint32_t ip{};   // first number of the address highest
    std::uint16_t port{};
    bool operator==(const UdpAddress& other) const noexcept
    {
        return ip == other.ip && port == other.port;
    }
};

class UdpTransport final : public Transport {
public:
    UdpTransport() = default;
    ~UdpTransport() override { Close(); }
    static constexpr std::uint16_t kPort = 24010u;
    static constexpr std::uint32_t kKnockMs = 100u, kKeepMs = 1000u, kGoneMs = 8000u;

    // `game`: only consoles with the same number play together. `key` may be anything.
    bool Open(bool host, std::uint32_t game, std::uint32_t key) noexcept;
    void Close() noexcept;
    bool open() const noexcept { return socket_ >= 0; }
    static bool Local(std::uint32_t ip) noexcept;

    // Playing with somebody elsewhere, whom WorldRooms found: only this makes the line leave
    // the home network. AskOutside asks a public server (STUN, RFC 5389) how this console
    // looks from there. Then both call each other, at both places the other may be, which
    // opens the way through most home routers. `tag`: known to the two only; whoever knocks
    // without it gets no answer.
    void World() noexcept;
    void AskOutside(const UdpAddress& server, std::uint32_t now_ms) noexcept;
    const UdpAddress& outside() const noexcept { return outside_; } // port 0: not known
    std::uint16_t port() const noexcept { return port_; }
    void CallBoth(const UdpAddress& outside, const UdpAddress& home, std::uint32_t tag, bool host) noexcept;
    void Forget() noexcept; // the partner; the outside address stays
    bool host() const noexcept { return host_; }

    // Rooms. The host names its own; the other looks for them and enters one.
    static constexpr std::size_t kNameText = 17u; // sixteen letters and the end
    static constexpr std::size_t kRooms = 8u;
    static constexpr std::uint32_t kRoomMs = 4000u; // without a sign of it: closed
    struct Room {
        UdpAddress at{};
        std::uint32_t tag{}, game{}, seen{};
        char name[kNameText]{};
    };
    void OpenRoom(const char* name) noexcept;
    std::uint32_t tag() const noexcept { return tag_; }
    // Looks for rooms until one is entered. `own`: this console's address, or 0.
    void Look(std::uint32_t own) noexcept;
    void Refresh() noexcept { room_count_ = 0u; next_ = 0u; looked_ = now_ - kLookMs; }
    std::size_t rooms() const noexcept { return room_count_; }
    const Room& room(std::size_t i) const noexcept { return rooms_[i]; }
    // False: another game's or version's.
    bool Enter(const Room& room) noexcept;
    // Letters, figures and signs that everybody can read; false if nothing is left.
    static bool CleanName(const char* text, char (&name)[kNameText]) noexcept;
    // Knocks and answers. Often before the game, and between stages. `measure` false:
    // called too seldom for the time an answer takes to mean anything.
    void Poll(std::uint32_t now_ms, bool measure = true) noexcept;

    bool together() const noexcept { return answered_ >= kAnswers; }
    bool gone(std::uint32_t now_ms) const noexcept { return together() && now_ms - heard_ > kGoneMs; }
    // Somebody with another game or version called a moment ago. Only news: the one who
    // is waited for can still come.
    bool other_game() const noexcept { return other_game_ && now_ - other_game_at_ < 3000u; }
    std::uint32_t round_trip() const noexcept { return trip_; }
    // Steps between a press and its effect that this way needs, when a step of the game
    // takes that long.
    std::uint32_t Delay(std::uint32_t step_ms) const noexcept;

    bool Send(const std::uint8_t* data, std::size_t size) noexcept override;
    std::size_t Receive(std::uint8_t* data, std::size_t capacity) noexcept override;

    // Lets somebody else carry the packets to and from the socket, such as a thread that may
    // wait for it. Null: directly. The two Socket functions may be called from there.
    class Wire {
    public:
        virtual ~Wire() = default;
        virtual bool SendTo(const UdpAddress& to, const std::uint8_t* data, std::size_t size) noexcept = 0;
        virtual std::size_t ReceiveFrom(UdpAddress& from, std::uint8_t* data, std::size_t capacity) noexcept = 0;
    };
    void Through(Wire* wire) noexcept { wire_ = wire; }
    bool SocketSend(const UdpAddress& to, const std::uint8_t* data, std::size_t size) const noexcept;
    std::size_t SocketReceive(UdpAddress& from, std::uint8_t* data, std::size_t capacity) const noexcept;

private:
    static constexpr std::uint32_t kAnswers = 10u, kTimes = 16u, kLookMs = 400u;
    void Knock(std::uint8_t kind, std::uint32_t stamp) noexcept;
    bool SendTo(const UdpAddress& to, const std::uint8_t* data, std::size_t size) noexcept;
    bool Own(const std::uint8_t* data, std::size_t size, const UdpAddress& from) noexcept;

    int socket_{-1};
    Wire* wire_{};
    void Search() noexcept;
    void TellRoom(const UdpAddress& to) noexcept;
    void HearRoom(const std::uint8_t* data, const UdpAddress& from) noexcept;
    std::uint32_t other_game_at_{};
    bool host_{}, calling_{}, other_game_{}, measure_{true}, looking_{};
    std::uint32_t opened_{}, tag_{}, own_{}, next_{}, looked_{};
    Room rooms_[kRooms]{};
    bool world_{};
    std::uint16_t port_{};
    UdpAddress outside_{}, server_{}, home_{};
    std::uint32_t asked_{};
    std::size_t room_count_{};
    char name_[kNameText]{};
    UdpAddress other_{};
    std::uint32_t game_{}, key_{}, other_key_{}, now_{}, knocked_{}, heard_{};
    std::uint32_t answered_{}, trip_{}, uneven_{};
    std::uint32_t times_[kTimes]{}; // the last answers' times
};

} // namespace double_rock::net
