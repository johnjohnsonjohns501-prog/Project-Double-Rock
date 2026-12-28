#pragma once

#include "bottom_screen.hpp"

#include <3ds.h>

namespace double_rock::app {

// The pages before and after the game, on the touch screen. A button's id is the key it
// stands for, so a tap and a press are one thing to whoever asks for Keys().
class Pages {
public:
    explicit Pages(BottomScreen& screen) noexcept : screen_(screen) {}
    void Show(const BottomScreen::Page& page) noexcept
    {
        screen_.ShowPage(page);
        Present();
    }
    // Once a picture. Keys that went down, those tapped among them.
    u32 Keys() noexcept
    {
        hidScanInput();
        BottomScreen::Touch touch{};
        if ((hidKeysHeld() & KEY_TOUCH) != 0u) {
            touchPosition at;
            hidTouchRead(&at);
            touch = {true, at.px, at.py};
        }
        const u32 tapped = screen_.TouchPage(touch);
        Present();
        return hidKeysDown() | tapped;
    }

private:
    void Present() noexcept
    {
        u16 width = 0u, height = 0u;
        u8* const pixels = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, &width, &height);
        if (screen_.Present(reinterpret_cast<std::uint16_t*>(pixels)))
            GSPGPU_FlushDataCache(pixels, static_cast<u32>(width) * height * 2u);
    }
    BottomScreen& screen_;
};

} // namespace double_rock::app
