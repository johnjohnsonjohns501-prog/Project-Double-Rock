#pragma once

#include "double_rock/guest_memory.hpp"

#include <cstdint>

namespace double_rock::runtime {

// libctru reports Circle Pad / C-stick axes in a signed range centred on zero.
// Wii PAD expects an unsigned byte with 0x80 at centre. Clamp the hardware
// range before scaling so calibration outliers cannot wrap the guest value.
constexpr std::uint8_t New3dsAxisToWii(std::int16_t value) noexcept
{
    std::int32_t clamped = value;
    if (clamped < -156) clamped = -156;
    if (clamped > 156) clamped = 156;

    if (clamped < 0)
        return static_cast<std::uint8_t>(128 + (clamped * 128) / 156);
    return static_cast<std::uint8_t>(128 + (clamped * 127) / 156);
}

// Platform-neutral snapshot of the New 3DS controls used by the MM9 adapter.
// app/main.cpp translates libctru's KEY_* values and sampled axes into this
// structure; tests can exercise the complete mapping without libctru.
struct New3dsInputSample {
    bool a{};
    bool b{};
    bool x{};
    bool y{};
    bool start{};
    bool dpad_left{};
    bool dpad_right{};
    bool dpad_down{};
    bool dpad_up{};
    bool zl{};
    bool zr{};
    bool l{};
    bool r{};

    std::int16_t circle_x{};
    std::int16_t circle_y{};

    bool cstick_analog{};
    std::int16_t cstick_x{};
    std::int16_t cstick_y{};
    bool cstick_left{};
    bool cstick_right{};
    bool cstick_down{};
    bool cstick_up{};
};

// Present the New 3DS as one connected standard GameCube controller on Wii
// SI channel 0. PAD_* button masks are consumed by GuestMemory's SI packet
// implementation; analog values use the Wii PAD 0..255 range, centre 128.
inline WiiPadState MapNew3dsInputToWiiPad(
    const New3dsInputSample& sample) noexcept
{
    WiiPadState pad{};
    pad.connected = true;

    if (sample.a) pad.buttons |= 0x0100u;
    if (sample.b) pad.buttons |= 0x0200u;
    if (sample.x) pad.buttons |= 0x0400u;
    if (sample.y) pad.buttons |= 0x0800u;
    if (sample.start) pad.buttons |= 0x1000u;
    if (sample.dpad_left) pad.buttons |= 0x0001u;
    if (sample.dpad_right) pad.buttons |= 0x0002u;
    if (sample.dpad_down) pad.buttons |= 0x0004u;
    if (sample.dpad_up) pad.buttons |= 0x0008u;
    if (sample.zl || sample.zr) pad.buttons |= 0x0010u;
    if (sample.r) pad.buttons |= 0x0020u;
    if (sample.l) pad.buttons |= 0x0040u;

    pad.trigger_left = sample.l ? 255u : 0u;
    pad.trigger_right = sample.r ? 255u : 0u;
    pad.stick_x = New3dsAxisToWii(sample.circle_x);
    pad.stick_y = New3dsAxisToWii(sample.circle_y);

    if (sample.cstick_analog) {
        pad.cstick_x = New3dsAxisToWii(sample.cstick_x);
        pad.cstick_y = New3dsAxisToWii(sample.cstick_y);
    } else {
        // Older hardware / unavailable IRRST service: retain directional
        // C-stick input, with opposing directions cancelling to neutral.
        if (sample.cstick_left && !sample.cstick_right)
            pad.cstick_x = 0u;
        else if (sample.cstick_right && !sample.cstick_left)
            pad.cstick_x = 255u;
        if (sample.cstick_down && !sample.cstick_up)
            pad.cstick_y = 0u;
        else if (sample.cstick_up && !sample.cstick_down)
            pad.cstick_y = 255u;
    }

    return pad;
}

} // namespace double_rock::runtime
