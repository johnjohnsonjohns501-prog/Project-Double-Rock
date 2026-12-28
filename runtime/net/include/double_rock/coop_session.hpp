#pragma once

#include "double_rock/coop_link.hpp"

#include <array>

namespace double_rock::net {

// Between the game's steps and the link. Every start of a stage is a link of its own:
// both wait at its first step until the other is there too, take over the host's
// numbers, and count steps from there.
class CoopSession {
public:
    using Seeds = std::array<std::uint32_t, 2>;

    void Connect(Transport* transport, bool host) noexcept;
    // For the stages that begin from now on; the host's number counts.
    void SetDelay(std::uint32_t steps) noexcept { delay_ = steps; }
    void Disconnect() noexcept;
    bool connected() const noexcept { return transport_ != nullptr; }
    bool host() const noexcept { return host_; }

    // First step of a stage. False: wait. `seeds` are ours before, the host's after.
    bool BeginStage(std::uint32_t stage, Seeds& seeds, std::uint32_t now_ms) noexcept;
    // Any step after. False: wait.
    bool Step(std::uint16_t own, std::uint32_t check, CoopLink::Buttons& out,
              std::uint32_t now_ms) noexcept;
    void Poll(std::uint32_t now_ms) noexcept;
    // The stage is over, on both sides at the same step: the menus are everybody's own.
    void LeaveStage(std::uint32_t now_ms) noexcept;
    // Between stages, often: whether the other side already waits in one.
    void Listen(std::uint32_t now_ms) noexcept;
    // The stage the other side is in or waits in, as given to its BeginStage; 0: unknown.
    std::uint32_t other_stage() const noexcept { return other_stage_; }

    // Player 1's place in the game, which player 2 takes over instead of picking the same
    // by hand. The host gives it before BeginStage; it goes out while a stage waits.
    static constexpr std::size_t kMostProgress = 480u;
    void GiveProgress(const std::uint8_t* data, std::size_t size) noexcept;
    // Bytes copied; 0 unless the host waits in a stage now and all of it has come.
    std::size_t TakeProgress(std::uint8_t* data, std::size_t capacity, std::uint32_t now_ms) const noexcept;

    // Two consoles play in step now; once this is false the game goes on alone.
    bool playing() const noexcept { return !left_ && link_.state() == LinkState::Playing; }
    bool waiting() const noexcept { return waiting_; }
    const CoopLink& link() const noexcept { return link_; }

private:
    Transport* transport_{};
    CoopLink link_{};
    // After this long at the start of a stage the game goes on for one.
#ifdef DR_PATIENCE_MS // the test partner on a PC, which waits for a person
    static constexpr std::uint32_t kPatienceMs = DR_PATIENCE_MS;
#else
    static constexpr std::uint32_t kPatienceMs = 120000u;
#endif
    void SendProgress(std::uint32_t now_ms) noexcept;
    void ReadProgress(const std::uint8_t* data, std::size_t size, std::uint32_t now_ms) noexcept;
    std::array<std::uint8_t, kMostProgress> progress_{};
    std::size_t progress_size_{};
    std::uint32_t progress_sum_{}, progress_parts_{}, progress_at_{}; // host: sent; else: heard
    std::uint32_t other_stage_{}, heard_{};
    std::uint32_t stages_{}, since_{}, delay_{CoopLink::kDelay};
    std::uint32_t left_at_{};
    bool host_{}, waiting_{}, opened_{}, left_{};
};

} // namespace double_rock::net
