#pragma once

#include "double_rock/coop_link.hpp"

namespace double_rock::net {

// Two consoles that stay together: before a game, during it, and after it. A game (CoopSession)
// begins and ends inside a party and never takes the party with it.
//
// Each side only ever says how things are with it, again and again; nothing is a command that
// could be lost or come twice. Put between the game and any way to the other console: what
// belongs to the party is kept here, everything else goes through unchanged.
class Party final : public Transport {
public:
    static constexpr std::uint32_t kTellMs = 250u, kGoneMs = 6000u;
    static constexpr std::size_t kNameText = 17u;
    enum class Phase : std::uint8_t {
        Lobby = 1u, // together, no game
        Game = 2u,  // in the game that `round` counts
        Left = 3u,  // has left the party, or closed it
        Removed = 4u, // host: the other one is not wanted here
    };
    struct Member {
        Phase phase{Phase::Lobby};
        std::uint8_t round{};     // the last game this side was in; the host counts them
        std::uint8_t character{}; // as MegaCoop has them
        bool ready{};
        std::uint32_t content{};  // a bit for each extra content that can be played
        char name[kNameText]{};
    };

    void Open(Transport& way, bool host, std::uint32_t now_ms) noexcept;
    void Close(std::uint32_t now_ms) noexcept; // says good-bye; the way itself stays open
    bool open() const noexcept { return way_ != nullptr; }
    bool host() const noexcept { return host_; }

    // What this side is; told at once when changed. Not the phase, which only the three
    // functions below change.
    const Member& own() const noexcept { return own_; }
    void SetOwn(std::uint8_t character, bool ready, std::uint32_t content, const char* name) noexcept;
    const Member& other() const noexcept { return other_; }
    bool heard() const noexcept { return heard_; } // the other side has said something

    void Poll(std::uint32_t now_ms) noexcept;  // between games: also takes what has come
    void Tell(std::uint32_t now_ms) noexcept;  // during one: only says

    // The host's: from now on both are in a new game. The other console goes there too as
    // soon as it hears of it (Called), whatever it does.
    bool CanStart() const noexcept;
    bool StartGame(std::uint32_t now_ms) noexcept;
    bool Called() const noexcept;
    void Follow(std::uint32_t now_ms) noexcept;
    // Either side's: the game is over, for both. The party goes on.
    void EndGame(std::uint32_t now_ms) noexcept;
    bool OtherEnded() const noexcept; // the other side has done that, or has left
    void Remove(std::uint32_t now_ms) noexcept; // the host's: out of the party

    bool Gone(std::uint32_t now_ms) const noexcept; // left, or silent for too long
    bool removed() const noexcept { return heard_ && !host_ && other_.phase == Phase::Removed; }

    bool Send(const std::uint8_t* data, std::size_t size) noexcept override;
    std::size_t Receive(std::uint8_t* data, std::size_t capacity) noexcept override;

private:
    static constexpr std::size_t kBytes = 40u;
    void Say() noexcept;
    bool Read(const std::uint8_t* data, std::size_t size) noexcept;
    Transport* way_{};
    Member own_{}, other_{};
    std::uint32_t now_{}, told_{}, heard_at_{};
    bool host_{}, heard_{}, changed_{};
};

} // namespace double_rock::net
