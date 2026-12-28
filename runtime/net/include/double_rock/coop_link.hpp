#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace double_rock::net {

// Two consoles, one game each, the same buttons in the same step on both. Knows
// nothing of the radio, the screen or the game: packets go through a Transport, and
// the caller says when a step wants its buttons. Not thread-safe.
class Transport {
public:
    virtual ~Transport() = default;
    virtual bool Send(const std::uint8_t* data, std::size_t size) noexcept = 0;
    // Bytes of one packet, 0 when there is none.
    virtual std::size_t Receive(std::uint8_t* data, std::size_t capacity) noexcept = 0;
};

enum class LinkState : std::uint8_t { Idle, Greeting, Ready, Playing, Closed };
enum class LinkEnd : std::uint8_t {
    None, LeftHere, LeftThere, Silent, OtherVersion, OtherGame, SameRole, Diverged
};
const char* LinkEndText(LinkEnd end) noexcept;

class CoopLink {
public:
    static constexpr std::uint32_t kVersion = 10u; // 10: player 2's bars are not the game's any more
    // Steps from a press to its effect: the least, and the most a slow line gets. The
    // host's number counts for both.
    static constexpr std::uint32_t kDelay = 2u, kLongestDelay = 12u;
    static constexpr std::uint32_t kWindow = 64u;    // steps remembered; a power of two
    static constexpr std::uint32_t kPerPacket = 32u; // buttons repeated in every packet
    static constexpr std::uint32_t kSilentMs = 5000u;
    static constexpr std::uint32_t kResendMs = 15u;
    static constexpr std::uint32_t kAdaptSteps = 32u, kLongWaitMs = 3u;
    static constexpr std::size_t kHeaderBytes = 32u;
    static constexpr std::size_t kPacketBytes = kHeaderBytes + kPerPacket * 2u;

    struct Buttons { std::uint16_t player[2]{}; };

    // `game` must be equal on both sides: the game, its version and what is played.
    // `session` counts how often the two have played: packets of an earlier one still on
    // their way are not taken for this one's. `seeds` are given to the other side.
    void Open(Transport& transport, bool host, std::uint32_t game, std::uint32_t session,
              const std::array<std::uint32_t, 2>& seeds, std::uint32_t now_ms,
              std::uint32_t delay = kDelay) noexcept;
    // Receives, resends, notices silence. Call often, also while a step waits.
    void Poll(std::uint32_t now_ms) noexcept;
    // Both sides are there: count steps from here.
    void Start(std::uint32_t now_ms) noexcept;
    // Step number `step()` wants its buttons. False: the other side's are not here yet,
    // ask again. `own` is taken once per step, whichever call it comes with first.
    bool Step(std::uint16_t own, Buttons& out, std::uint32_t now_ms) noexcept;
    // A number both games must agree on after the same step; compared when both are known.
    void Check(std::uint32_t step, std::uint32_t value) noexcept;
    void Close() noexcept;

    // What the other side plays, out of its greeting; for a side that is not there yet.
    static bool ReadGreeting(const std::uint8_t* data, std::size_t size, bool host, std::uint32_t& game) noexcept;
    std::uint32_t other_game() const noexcept { return other_game_; } // 0: not heard

    LinkState state() const noexcept { return state_; }
    LinkEnd end() const noexcept { return end_; }
    const std::array<std::uint32_t, 2>& other_seeds() const noexcept { return other_seeds_; }
    std::uint32_t session() const noexcept { return session_; }
    bool host() const noexcept { return host_; }
    std::uint32_t delay() const noexcept { return delay_; }
    std::uint32_t step() const noexcept { return step_; }
    bool other_waited() const noexcept { return other_waited_; } // lately, for this side
    std::uint32_t waits() const noexcept { return waits_; }       // calls of Step that had to wait
    std::uint32_t rejected() const noexcept { return rejected_; } // packets not understood
    std::uint32_t checked() const noexcept { return checked_; }   // numbers compared and equal

private:
    enum class Kind : std::uint8_t { Hello = 1u, Input = 2u, Bye = 3u };
    void Send(Kind kind, std::uint32_t now_ms) noexcept;
    void Take(const std::uint8_t* data, std::size_t size, std::uint32_t now_ms) noexcept;
    void Finish(LinkEnd end) noexcept;
    void Refuse(LinkEnd end, std::uint32_t now_ms) noexcept;
    void Compare() noexcept;
    void Adapt() noexcept;

    Transport* transport_{};
    LinkState state_{LinkState::Idle};
    LinkEnd end_{LinkEnd::None};
    std::uint32_t other_game_{};
    bool host_{}, heard_{}, was_heard_{}, taken_{};
    std::array<std::uint32_t, 2> seeds_{}, other_seeds_{};
    std::uint32_t game_{}, session_{}, step_{}, waits_{}, rejected_{}, checked_{};
    std::uint32_t delay_{kDelay}, least_delay_{kDelay};
    std::uint32_t asked_{}, long_waits_{}, calm_{};
    bool waited_lately_{}, other_waited_{};
    std::uint32_t last_heard_{}, last_sent_{};
    std::uint32_t own_end_{}, other_end_{}; // first step whose buttons are not known
    std::uint32_t other_needs_{};           // the first the other side has not got
    std::array<std::uint16_t, kWindow> own_{}, other_{};
    std::uint32_t own_check_step_{}, own_check_{}, other_check_step_{}, other_check_{};
};

} // namespace double_rock::net
