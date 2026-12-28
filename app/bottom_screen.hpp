#pragma once

#include <cstdint>

namespace double_rock::app {

struct Font;

// What the touch screen shows during a game: the weapons in a ring, the one in use in
// the middle, and who is playing. Drawn into its own picture, and only where something
// changed: in most steps nothing at all is drawn. No 3DS calls in here, so
// tests/bottom_screen_preview.cpp can draw it on a computer.
class BottomScreen {
public:
    static constexpr int kWidth = 320, kHeight = 240, kMost = 15, kIcon = 16;
    enum class Link : std::uint8_t { One, Shared, Waiting, SameStage, Linked, Lost };
    enum Who : std::uint8_t { MegaMan, ProtoMan, Bass };
    struct State {
        bool playing{};                 // a player is in a stage
        std::uint8_t selected{}, count{}, lives{}, health{};
        Who character{MegaMan};
        std::uint8_t health2{};         // the other player's
        std::uint32_t owned{};
        std::uint16_t energy[kMost]{};  // 256 a unit, 28 units
        Link link{Link::One};
        std::uint8_t own_player{};
        std::uint16_t delay_ms{};
        const char* lost{"PARTNER LEFT"}; // why the connection is no more
        bool can_choose{true};
        // The carry button, in co-op only: 0 none, 1 too far away, 2 carry, 3 put down.
        std::uint8_t carry{};
        // Two consoles: what the other player does, instead of the list of buttons.
        char big[40]{}, small[2][56]{};
    };
    struct Touch {
        bool down{};
        int x{}, y{};
    };

    // A page before or after the game: a text, then buttons to press or to tap.
    struct Page {
        struct Row {
            const char* key;   // what is written on the button, "A"
            const char* label;
            std::uint32_t id;  // what TouchPage returns for it
        };
        const char* title{};
        const char* side{};    // at the right of the title
        // Lines end at \n or where they are full. The first character of a line may
        // choose how it looks: \3 large, \4 white, \5 a warning.
        const char* text{};
        Row rows[6]{};         // up to the first without a label
        Row back{};            // the small one at the bottom
        const char* foot{};
        int percent{-1};       // of a bar; below 0: none
    };

    void Begin(bool mm9) noexcept;
    void ShowPage(const Page& page) noexcept;
    // The id of the button that was tapped, once, when the finger leaves it; or 0.
    std::uint32_t TouchPage(const Touch& touch) noexcept;
    // A weapon's picture out of the game's own data: 16x16, 0xRRGGBBAA, or null.
    void SetIcon(unsigned weapon, const std::uint32_t* pixels) noexcept;
    // Returns the weapon to change to, or -1. Times are in milliseconds.
    int Update(const State& state, const Touch& touch, std::uint32_t now) noexcept;
    // Two players on one console: whose weapons are shown is changed by a tap on the
    // name in the top corner. True once for each tap.
    bool OtherPlayer() noexcept { const bool tapped = other_tapped_; other_tapped_ = false; return tapped; }
    // The carry button. True once for each tap.
    bool CarryTapped() noexcept { const bool tapped = carry_tapped_; carry_tapped_ = false; return tapped; }
    // The button in the top left corner, tapped and tapped again. True once.
    bool Leave() noexcept { const bool leave = leave_; leave_ = false; return leave; }
    // Copies what changed; the 3DS keeps this screen in columns from the bottom up.
    // Returns whether anything was copied.
    bool Present(std::uint16_t* screen) noexcept;
    void ShowAll() noexcept { MarkDirty(0, 0, kWidth, kHeight); }
    const std::uint16_t* picture() const noexcept { return canvas_; }
    bool dimmed() const noexcept { return dimmed_; }

private:
    struct Rect { int x0, y0, x1, y1; };
    void Background() noexcept;
    void Restore(const Rect& area) noexcept;
    void MarkDirty(int x0, int y0, int x1, int y1) noexcept;
    void Blend(int x, int y, std::uint16_t color, unsigned alpha) noexcept; // of 16
    void Box(int x, int y, int w, int h, int round, std::uint16_t color, unsigned alpha) noexcept;
    void Frame(int x, int y, int w, int h, int round, std::uint16_t color, unsigned alpha) noexcept;
    int Text(const Font& font, int x, int y, const char* text, std::uint16_t color, int align) noexcept;
    void Icon(unsigned weapon, int x, int y, int scale, bool grey) noexcept;
    void Place(unsigned count) noexcept;
    void DrawTile(unsigned weapon) noexcept;
    void DrawHub() noexcept;
    void DrawHeader() noexcept;
    void DrawTitlePage() noexcept;
    void DrawRow(int i) noexcept;
    int Wrapped(const char* text, int y) noexcept;

    bool mm9_{}, whole_{true}, dimmed_{}, held_{}, other_tapped_{}, leave_{}, carry_tapped_{}, carry_down_{};
    void DrawCarry() noexcept;
    std::uint32_t leave_asked_{}; // when it was tapped first; 0: not
    int other_x_{kWidth};
    State now_{};
    std::uint8_t placed_{};
    int pressed_{-1};
    std::uint32_t awake_since_{};
    std::uint32_t have_icon_{};
    std::uint32_t icons_[kMost][kIcon * kIcon]{};
    struct { std::int16_t x, y; } place_[kMost]{};
    struct Button { int x, y, w, h; char key[8], label[40]; std::uint32_t id; } buttons_[7]{};
    int button_count_{}, button_down_{-1};
    bool finger_since_page_{};
    Rect dirty_[24]{};
    unsigned dirty_count_{};
    std::uint16_t canvas_[kWidth * kHeight]{}, sky_[kWidth * kHeight]{};
};

} // namespace double_rock::app
