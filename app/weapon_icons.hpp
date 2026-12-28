#pragma once

#include "bottom_screen.hpp"
#include "double_rock/guest_memory.hpp"

#include <cstdint>

namespace double_rock::app {

// The weapons' pictures for the touch screen, taken from the running game's own memory:
// nothing of the game is in this program. They are 16x16, four tiles of 8x8 with four
// bits a pixel, one weapon after the other.
class WeaponIcons {
public:
    void Begin(bool mm9) noexcept;
    // Looks for them a little at a time once a stage is being played, then hands them to
    // the screen, in the colours the character wears with each weapon.
    void Look(const runtime::GuestMemory& memory, BottomScreen& screen, BottomScreen::Who who) noexcept;
    bool found() const noexcept { return found_ != 0u; }

private:
    bool Here(const runtime::GuestMemory& memory, std::uint32_t address) const noexcept;
    void Hand(const runtime::GuestMemory& memory, BottomScreen& screen) noexcept;
    bool mm9_{};
    BottomScreen::Who who_{};
    bool handed_{};
    std::uint32_t found_{}, next_{};
    unsigned rounds_{};
};

} // namespace double_rock::app
