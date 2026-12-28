#include "double_rock/new3ds_input.hpp"

#include <cstdint>
#include <cstdio>

namespace {
unsigned failures = 0u;

void Check(bool condition, const char* name)
{
    if (condition)
        std::printf("[PASS] %s\n", name);
    else {
        std::printf("[FAIL] %s\n", name);
        ++failures;
    }
}
} // namespace

int main()
{
    using double_rock::runtime::MapNew3dsInputToWiiPad;
    using double_rock::runtime::New3dsAxisToWii;
    using double_rock::runtime::New3dsInputSample;

    Check(New3dsAxisToWii(0) == 128u,
          "analog axis centre maps to the Wii neutral value");
    Check(New3dsAxisToWii(-156) == 0u,
          "negative full deflection maps to zero");
    Check(New3dsAxisToWii(156) == 255u,
          "positive full deflection maps to 255");
    Check(New3dsAxisToWii(-78) == 64u,
          "negative half deflection is scaled into the Wii range");
    Check(New3dsAxisToWii(78) == 191u,
          "positive half deflection is scaled into the Wii range");
    Check(New3dsAxisToWii(-32768) == 0u,
          "negative calibration outliers clamp instead of wrapping");
    Check(New3dsAxisToWii(32767) == 255u,
          "positive calibration outliers clamp instead of wrapping");

    const auto neutral = MapNew3dsInputToWiiPad(New3dsInputSample{});
    Check(neutral.connected && neutral.buttons == 0u,
          "neutral snapshot reports one connected controller with no buttons");
    Check(neutral.stick_x == 128u && neutral.stick_y == 128u &&
          neutral.cstick_x == 128u && neutral.cstick_y == 128u,
          "both sticks default to the Wii neutral position");

    New3dsInputSample allButtons{};
    allButtons.a = true;
    allButtons.b = true;
    allButtons.x = true;
    allButtons.y = true;
    allButtons.start = true;
    allButtons.dpad_left = true;
    allButtons.dpad_right = true;
    allButtons.dpad_down = true;
    allButtons.dpad_up = true;
    allButtons.zl = true;
    allButtons.zr = true;
    allButtons.l = true;
    allButtons.r = true;
    const auto mappedButtons = MapNew3dsInputToWiiPad(allButtons);
    Check(mappedButtons.buttons == 0x1F7Fu,
          "all digital controls map to the expected GameCube PAD masks");
    Check(mappedButtons.trigger_left == 255u &&
          mappedButtons.trigger_right == 255u,
          "L and R provide full analog trigger values");

    New3dsInputSample zLeft{};
    zLeft.zl = true;
    New3dsInputSample zRight{};
    zRight.zr = true;
    Check(MapNew3dsInputToWiiPad(zLeft).buttons == 0x0010u &&
          MapNew3dsInputToWiiPad(zRight).buttons == 0x0010u,
          "either ZL or ZR maps to the GameCube Z button");

    New3dsInputSample analog{};
    analog.circle_x = -156;
    analog.circle_y = 156;
    analog.cstick_analog = true;
    analog.cstick_x = 78;
    analog.cstick_y = -78;
    const auto analogPad = MapNew3dsInputToWiiPad(analog);
    Check(analogPad.stick_x == 0u && analogPad.stick_y == 255u,
          "Circle Pad axes preserve full analog deflection");
    Check(analogPad.cstick_x == 191u && analogPad.cstick_y == 64u,
          "New 3DS C-stick preserves intermediate analog positions");

    New3dsInputSample fallback{};
    fallback.cstick_left = true;
    fallback.cstick_up = true;
    const auto fallbackPad = MapNew3dsInputToWiiPad(fallback);
    Check(fallbackPad.cstick_x == 0u && fallbackPad.cstick_y == 255u,
          "digital C-stick fallback maps directions to extremes");

    fallback.cstick_right = true;
    fallback.cstick_down = true;
    const auto opposingPad = MapNew3dsInputToWiiPad(fallback);
    Check(opposingPad.cstick_x == 128u && opposingPad.cstick_y == 128u,
          "opposing digital C-stick directions cancel to neutral");

    std::printf("New 3DS input tests: %u failure(s)\n", failures);
    return failures == 0u ? 0 : 1;
}
