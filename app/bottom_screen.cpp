#include "bottom_screen.hpp"

#include "screen_font.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace double_rock::app {
namespace {
constexpr std::uint16_t Rgb(unsigned r, unsigned g, unsigned b) noexcept
{
    return static_cast<std::uint16_t>((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
}
constexpr std::uint16_t kWhite = Rgb(244, 248, 255), kSoft = Rgb(150, 172, 208), kFaint = Rgb(86, 106, 146);
constexpr std::uint16_t kPanel = Rgb(10, 18, 44), kEdge = Rgb(62, 92, 150);
constexpr std::uint16_t kBright = Rgb(92, 220, 255), kGood = Rgb(112, 236, 150);
constexpr std::uint16_t kLow = Rgb(255, 176, 64), kEmpty = Rgb(255, 84, 92);
constexpr std::uint16_t kPlayer2 = Rgb(216, 112, 24); // as the mark above it in the game
constexpr int kTileW = 36, kTileH = 42, kHeader = 24;
constexpr int kMiddleX = 160, kMiddleY = 132;
constexpr std::uint32_t kDimAfter = 45000u;

// In the order of the games' own tables.
constexpr const char* kNames9[] = {"MEGA BUSTER", "MAGMA BAZOOKA", "HORNET CHASER", "BLACK HOLE BOMB",
    "JEWEL SATELLITE", "TORNADO BLOW", "LASER TRIDENT", "PLUG BALL", "CONCRETE SHOT",
    "RUSH COIL", "RUSH JET", "", "", "", ""};
constexpr const char* kNames10[] = {"MEGA BUSTER", "TRIPLE BLADE", "WATER SHIELD", "COMMANDO BOMB",
    "CHILL SPIKE", "THUNDER WOOL", "REBOUND STRIKER", "WHEEL CUTTER", "SOLAR BLAZE",
    "RUSH COIL", "RUSH JET", "MIRROR BUSTER", "SCREW CRUSHER", "BALLADE CRACKER", ""};

const char* Name(bool mm9, unsigned weapon, BottomScreen::Who who) noexcept
{
    if (who == BottomScreen::ProtoMan && weapon == 0u) return "PROTO BUSTER";
    if (who == BottomScreen::ProtoMan && weapon == 9u) return "PROTO COIL";
    if (who == BottomScreen::ProtoMan && weapon == 10u) return "PROTO JET";
    if (who == BottomScreen::Bass && weapon == 0u) return "BASS BUSTER";
    if (who == BottomScreen::Bass && weapon == 9u) return "TREBLE BOOST";
    return (mm9 ? kNames9 : kNames10)[weapon];
}
unsigned Units(std::uint16_t energy) noexcept
{
    return std::min<unsigned>((energy + 255u) >> 8u, 28u);
}
std::uint16_t EnergyColor(unsigned units) noexcept
{
    return units == 0u ? kEmpty : units <= 7u ? kLow : kGood;
}
} // namespace

void BottomScreen::MarkDirty(int x0, int y0, int x1, int y1) noexcept
{
    x0 = std::max(x0, 0); y0 = std::max(y0, 0);
    x1 = std::min(x1, kWidth); y1 = std::min(y1, kHeight);
    if (x0 >= x1 || y0 >= y1) return;
    if (dirty_count_ == sizeof dirty_ / sizeof dirty_[0]) {
        dirty_[0] = {0, 0, kWidth, kHeight};
        dirty_count_ = 1u;
        return;
    }
    dirty_[dirty_count_++] = {x0, y0, x1, y1};
}

void BottomScreen::Blend(int x, int y, std::uint16_t color, unsigned alpha) noexcept
{
    if (x < 0 || y < 0 || x >= kWidth || y >= kHeight || alpha == 0u) return;
    std::uint16_t& at = canvas_[y * kWidth + x];
    if (alpha >= 16u) { at = color; return; }
    // Red and blue in one half, green in the other.
    const std::uint32_t a = (at | static_cast<std::uint32_t>(at) << 16u) & 0x07E0F81Fu;
    const std::uint32_t b = (color | static_cast<std::uint32_t>(color) << 16u) & 0x07E0F81Fu;
    const std::uint32_t mixed = ((a * (32u - alpha * 2u) + b * (alpha * 2u)) >> 5u) & 0x07E0F81Fu;
    at = static_cast<std::uint16_t>(mixed | mixed >> 16u);
}

// Corner pixels a rounded box leaves out, and the half covered ones beside them.
static unsigned Corner(int x, int y, int w, int h, int round) noexcept
{
    const int cx = x < round ? round - x : x >= w - round ? x - (w - round - 1) : 0;
    const int cy = y < round ? round - y : y >= h - round ? y - (h - round - 1) : 0;
    if (cx == 0 || cy == 0) return 16u;
    const float past = std::sqrt(static_cast<float>(cx * cx + cy * cy)) - static_cast<float>(round);
    return past <= 0.0f ? 16u : past >= 1.0f ? 0u : static_cast<unsigned>((1.0f - past) * 16.0f);
}

void BottomScreen::Box(int x, int y, int w, int h, int round, std::uint16_t color, unsigned alpha) noexcept
{
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) Blend(x + i, y + j, color, Corner(i, j, w, h, round) * alpha / 16u);
}

void BottomScreen::Frame(int x, int y, int w, int h, int round, std::uint16_t color, unsigned alpha) noexcept
{
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            const unsigned outer = Corner(i, j, w, h, round);
            const unsigned inner = i == 0 || j == 0 || i == w - 1 || j == h - 1
                ? 0u : Corner(i - 1, j - 1, w - 2, h - 2, std::max(round - 1, 0));
            if (outer > inner) Blend(x + i, y + j, color, (outer - inner) * alpha / 16u);
        }
}

// align: 0 from x on, 1 around x, 2 up to x. y is the top of the capitals' line.
int BottomScreen::Text(const Font& font, int x, int y, const char* text, std::uint16_t color, int align) noexcept
{
    const auto glyph = [&font](char c) -> const Glyph& {
        const unsigned at = static_cast<unsigned char>(c);
        return font.glyphs[at >= 32u && at < 127u ? at - 32u : at == 1u ? 95u : at == 2u ? 96u : 0u];
    };
    int width = 0;
    for (const char* c = text; *c != 0; ++c) width += glyph(*c).advance;
    x -= align == 1 ? width / 2 : align == 2 ? width : 0;
    for (const char* c = text; *c != 0; ++c) {
        const Glyph& g = glyph(*c);
        const std::uint8_t* row = font.pixels + g.at;
        for (int j = 0; j < g.height; ++j, row += (g.width + 1) / 2)
            for (int i = 0; i < g.width; ++i)
                Blend(x + g.left + i, y + g.top + j, color,
                      ((row[i / 2] >> (i % 2 * 4)) & 15u) * 17u / 15u);
        x += g.advance;
    }
    return width;
}

// A quiet night sky: a slope from blue to near black, two faint clouds, stars, and
// the edge of a planet at the bottom.
void BottomScreen::Background() noexcept
{
    std::uint32_t random = 0x2F6E2B1u;
    const auto next = [&random] {
        random ^= random << 13u; random ^= random >> 17u; random ^= random << 5u;
        return random;
    };
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x) {
            const float fy = static_cast<float>(y) / kHeight;
            float r = 5.0f + 7.0f * fy, g = 8.0f + 11.0f * fy, b = 24.0f + 30.0f * fy;
            const auto cloud = [&](float cx, float cy, float size, float cr, float cg, float cb) {
                const float dx = (static_cast<float>(x) - cx) / size, dy = (static_cast<float>(y) - cy) / (size * 0.62f);
                const float d = dx * dx + dy * dy;
                if (d < 1.0f) { const float k = (1.0f - d) * (1.0f - d); r += cr * k; g += cg * k; b += cb * k; }
            };
            cloud(70.0f, 90.0f, 150.0f, 34.0f, 10.0f, 62.0f);
            cloud(262.0f, 168.0f, 140.0f, 4.0f, 38.0f, 66.0f);
            const float px = static_cast<float>(x) - 160.0f, py = static_cast<float>(y) - 640.0f;
            const float edge = std::sqrt(px * px + py * py) - 420.0f; // the planet: inside is below 0
            if (edge < 0.0f) {
                const float k = std::exp(edge / 9.0f);
                r = 6.0f + 40.0f * k; g = 14.0f + 120.0f * k; b = 34.0f + 190.0f * k;
            } else {
                const float k = std::exp(-edge / 7.0f);
                r += 20.0f * k; g += 70.0f * k; b += 130.0f * k;
            }
            // A little noise, or 16 bits of colour show steps.
            const float noise = static_cast<float>(next() & 7u) - 3.5f;
            const auto level = [noise](float v) { return static_cast<unsigned>(std::clamp(v + noise, 0.0f, 255.0f)); };
            canvas_[y * kWidth + x] = Rgb(level(r), level(g), level(b));
        }
    for (int i = 0; i < 110; ++i) {
        const int x = static_cast<int>(next() % kWidth), y = static_cast<int>(next() % 214u);
        const unsigned light = 3u + next() % 11u;
        Blend(x, y, kWhite, light);
        if (light > 12u)
            for (int d : {-1, 1}) { Blend(x + d, y, kBright, 5u); Blend(x, y + d, kBright, 5u); }
    }
    std::memcpy(sky_, canvas_, sizeof sky_);
}

void BottomScreen::Restore(const Rect& area) noexcept
{
    for (int y = std::max(area.y0, 0); y < std::min(area.y1, kHeight); ++y)
        std::memcpy(canvas_ + y * kWidth + area.x0, sky_ + y * kWidth + area.x0,
                    static_cast<std::size_t>(area.x1 - area.x0) * 2u);
    MarkDirty(area.x0, area.y0, area.x1, area.y1);
}

void BottomScreen::Begin(bool mm9) noexcept
{
    mm9_ = mm9;
    now_ = State{};
    placed_ = 0u;
    pressed_ = -1;
    held_ = dimmed_ = false;
    awake_since_ = 0u;
    have_icon_ = 0u;
    dirty_count_ = 0u;
    whole_ = true;
    Background();
}

void BottomScreen::SetIcon(unsigned weapon, const std::uint32_t* pixels) noexcept
{
    if (weapon >= static_cast<unsigned>(kMost)) return;
    have_icon_ &= ~(1u << weapon);
    if (pixels != nullptr) {
        std::memcpy(icons_[weapon], pixels, sizeof icons_[weapon]);
        have_icon_ |= 1u << weapon;
    }
    whole_ = true;
}

void BottomScreen::Icon(unsigned weapon, int x, int y, int scale, bool grey) noexcept
{
    if ((have_icon_ >> weapon & 1u) == 0u) {
        // Until the game has loaded its picture: the first letters of the name.
        const char* const name = Name(mm9_, weapon, now_.character);
        const char* const second = std::strchr(name, ' ');
        const char letters[3] = {name[0], second != nullptr ? second[1] : '\0', '\0'};
        Text(scale > 2 ? kLargeFont : kMediumFont, x + kIcon * scale / 2, y + kIcon * scale / 2 - (scale > 2 ? 15 : 10),
             letters, grey ? kFaint : kSoft, 1);
        return;
    }
    for (int j = 0; j < kIcon * scale; ++j)
        for (int i = 0; i < kIcon * scale; ++i) {
            const std::uint32_t p = icons_[weapon][j / scale * kIcon + i / scale];
            if ((p & 0xFFu) < 128u) continue;
            unsigned r = p >> 24u, g = p >> 16u & 255u, b = p >> 8u & 255u;
            if (grey) r = g = b = (r * 3u + g * 6u + b) / 20u;
            Blend(x + i, y + j, Rgb(r, g, b), 16u);
        }
}

// Around the middle, equal steps along its edge, the first one at the top.
void BottomScreen::Place(unsigned count) noexcept
{
    placed_ = static_cast<std::uint8_t>(count);
    if (count == 0u) return;
    // Fuller than an ellipse towards the corners: more room for each, and for the middle.
    constexpr float kA = 137.0f, kB = 84.0f, kFull = 2.0f / 3.4f;
    constexpr int kFine = 1440;
    float length[kFine + 1];
    length[0] = 0.0f;
    const auto point = [](int i, float& x, float& y) {
        const float t = 6.2831853f * static_cast<float>(i) / kFine;
        const float c = std::cos(t), n = std::sin(t);
        x = std::copysign(std::pow(std::fabs(n), kFull), n) * kA;
        y = -std::copysign(std::pow(std::fabs(c), kFull), c) * kB;
    };
    float x0, y0;
    point(0, x0, y0);
    for (int i = 1; i <= kFine; ++i) {
        float x, y;
        point(i, x, y);
        length[i] = length[i - 1] + std::sqrt((x - x0) * (x - x0) + (y - y0) * (y - y0));
        x0 = x; y0 = y;
    }
    for (unsigned w = 0u, i = 0u; w < count; ++w) {
        while (length[i] < length[kFine] * static_cast<float>(w) / static_cast<float>(count)) ++i;
        float x, y;
        point(static_cast<int>(i), x, y);
        place_[w].x = static_cast<std::int16_t>(kMiddleX + std::lround(x) - kTileW / 2);
        place_[w].y = static_cast<std::int16_t>(kMiddleY + std::lround(y) - kTileH / 2);
    }
}

void BottomScreen::DrawTile(unsigned w) noexcept
{
    const int x = place_[w].x, y = place_[w].y;
    const bool owned = (now_.owned >> w & 1u) != 0u, chosen = now_.selected == w;
    const bool pressed = pressed_ == static_cast<int>(w);
    Restore({x - 2, y - 2, x + kTileW + 2, y + kTileH + 2});
    if (!owned) {
        Box(x + kTileW / 2 - 9, y + kTileH / 2 - 9, 18, 18, 9, kPanel, 7u);
        Frame(x + kTileW / 2 - 9, y + kTileH / 2 - 9, 18, 18, 9, kEdge, 5u);
        return;
    }
    Box(x, y, kTileW, kTileH, 7, pressed ? kEdge : kPanel, chosen || pressed ? 15u : 11u);
    if (chosen) Frame(x - 2, y - 2, kTileW + 4, kTileH + 4, 9, kBright, 7u);
    Frame(x, y, kTileW, kTileH, 7, chosen ? kBright : kEdge, chosen ? 16u : 10u);
    const unsigned units = Units(now_.energy[w]);
    Icon(w, x + 2, y + 2, 2, w != 0u && units == 0u);
    if (w != 0u) {
        Box(x + 4, y + 36, 28, 3, 0, kEdge, 6u);
        Box(x + 4, y + 36, static_cast<int>(units), 3, 0, EnergyColor(units), 16u);
    }
}

constexpr int kCarryW = 112, kCarryH = 20, kCarryX = kMiddleX - kCarryW / 2, kCarryY = 173;

void BottomScreen::DrawCarry() noexcept
{
    Restore({kCarryX - 1, kCarryY - 1, kCarryX + kCarryW + 1, kCarryY + kCarryH + 1});
    if (now_.carry == 0u) return;
    const bool ready = now_.carry >= 2u;
    Box(kCarryX, kCarryY, kCarryW, kCarryH, 10, carry_down_ ? kEdge : kPanel, 14u);
    Frame(kCarryX, kCarryY, kCarryW, kCarryH, 10, ready ? kGood : kEdge, ready ? 16u : 9u);
    Text(kSmallFont, kMiddleX, kCarryY + 1, now_.carry == 3u ? "PUT DOWN" : "CARRY", ready ? kWhite : kSoft, 1);
}

void BottomScreen::DrawHub() noexcept
{
    constexpr int kW = 164, kH = 100, kX = kMiddleX - kW / 2, kY = kMiddleY - kH / 2;
    Restore({kX, kY, kX + kW, kY + kH});
    const unsigned w = now_.selected;
    if (w >= now_.count) return;
    Icon(w, kMiddleX - 24, kY + 4, 3, false);
    Text(kMediumFont, kMiddleX, kY + 54, Name(mm9_, w, now_.character), kWhite, 1);
    if (w == 0u) return;
    const unsigned units = Units(now_.energy[w]);
    for (unsigned i = 0u; i < 28u; ++i)
        Box(kMiddleX - 56 + static_cast<int>(i) * 4, kY + 80, 3, 9, 0, i < units ? EnergyColor(units) : kEdge,
            i < units ? 16u : 5u);
}

void BottomScreen::DrawHeader() noexcept
{
    Restore({0, 0, kWidth, kHeader});
    // The ring's top tile reaches into the last lines of this strip.
    const bool sure = leave_asked_ != 0u;
    const char* const leave = sure ? "TAP AGAIN TO LEAVE" : "LEAVE";
    const int leave_wide = Text(kSmallFont, -1000, 0, leave, kWhite, 0) + 20;
    Box(8, 3, leave_wide, 18, 9, sure ? kEmpty : kPanel, 14u);
    Frame(8, 3, leave_wide, 18, 9, sure ? kWhite : kEdge, 12u);
    Text(kSmallFont, 8 + leave_wide / 2, 3, leave, kWhite, 1);
    if (sure && now_.playing) return; // no room for more
    char text[40];
    int right = kWidth - 9;
    if (now_.playing) {
        std::snprintf(text, sizeof text, "\2 %u", static_cast<unsigned>(now_.lives));
        right -= Text(kMediumFont, right, 2, text, kWhite, 2) + 10;
    }
    const char* words = nullptr;
    std::uint16_t color = kSoft;
    switch (now_.link) {
    case Link::One: break;
    case Link::Shared:
        if (now_.playing) {
            // A button: see OtherPlayer().
            std::snprintf(text, sizeof text, "PLAYER %u", now_.own_player + 1u);
            const int wide = Text(kSmallFont, -1000, 0, text, kWhite, 0) + 20;
            other_x_ = right - wide;
            Box(other_x_, 3, wide, 18, 9, now_.own_player == 0u ? kEdge : kPlayer2, 12u);
            Frame(other_x_, 3, wide, 18, 9, now_.own_player == 0u ? kBright : kWhite, 12u);
            Text(kSmallFont, other_x_ + wide / 2, 3, text, kWhite, 1);
            return;
        }
        words = "2 PLAYERS";
        color = kGood;
        break;
    case Link::Waiting: words = "WAITING"; color = kLow; break;
    case Link::SameStage: words = "WAITING"; color = kLow; break;
    case Link::Lost: words = now_.lost; color = kEmpty; break;
    case Link::Linked:
        std::snprintf(text, sizeof text, "PLAYER %u  %u MS", now_.own_player + 1u, static_cast<unsigned>(now_.delay_ms));
        words = text;
        color = kGood;
        break;
    }
    if (now_.playing && now_.big[0] != 0) { // news, for some seconds
        words = now_.big;
        color = kGood;
    }
    if (words != nullptr) {
        const int wide = Text(kSmallFont, right, 4, words, color, 2);
        Box(right - wide - 10, 9, 6, 6, 3, color, 16u);
    }
}

void BottomScreen::DrawTitlePage() noexcept
{
    Text(kLargeFont, kMiddleX, 62, mm9_ ? "MEGA MAN 9" : "MEGA MAN 10", kWhite, 1);
    Box(kMiddleX - 30, 94, 60, 2, 0, kBright, 12u);
    if (now_.link == Link::Shared) {
        constexpr const char* kShared[][3] = {{"", "PLAYER 1", "PLAYER 2"}, {"MOVE", "D-PAD", "X  Y  A  B"},
            {"JUMP, OK", "L", "R"}, {"SHOOT, BACK", "ZL", "ZR"}, {"MENU", "START", ""}};
        for (int i = 0; i < 5; ++i) {
            const int y = 110 + i * 18;
            Text(kSmallFont, 116, y, kShared[i][0], kSoft, 2);
            Text(kSmallFont, 174, y, kShared[i][1], i == 0 ? kBright : kWhite, 1);
            Text(kSmallFont, 256, y, kShared[i][2], i == 0 ? kLow : kWhite, 1);
        }
        Text(kSmallFont, kMiddleX, 202, "TAP CARRY BESIDE YOUR PARTNER, SHOOT TO THROW", kSoft, 1);
        return;
    }
    if (now_.big[0] != 0 || now_.small[0][0] != 0) {
        Text(kSmallFont, kMiddleX, 108, now_.small[0], kSoft, 1);
        Text(kMediumFont, kMiddleX, 130, now_.big, kGood, 1);
        Text(kSmallFont, kMiddleX, 158, now_.small[1], kWhite, 1);
        Text(kSmallFont, kMiddleX, 202, "TAP CARRY BESIDE YOUR PARTNER, SHOOT TO THROW", kSoft, 1);
        return;
    }
    constexpr const char* kLines[][2] = {{"MOVE", "D-PAD  \1  CIRCLE PAD"}, {"JUMP, OK", "A  \1  Y"},
                                         {"SHOOT, BACK", "B  \1  X"}, {"MENU", "START"},
                                         {"LEAVE THE GAME", "TAP LEAVE"}};
    int y = 110;
    for (const auto& line : kLines) {
        Text(kSmallFont, kMiddleX - 10, y, line[0], kSoft, 2);
        Text(kSmallFont, kMiddleX + 6, y, line[1], kWhite, 0);
        y += 18;
    }
}

int BottomScreen::Update(const State& state, const Touch& touch, std::uint32_t now) noexcept
{
    int choice = -1;
    if (awake_since_ == 0u) awake_since_ = now;
    const State before = now_;
    const bool other_page = state.playing != before.playing || (!state.playing && state.link != before.link) || state.count != before.count ||
        (!state.playing && (std::strcmp(state.big, before.big) != 0 || std::memcmp(state.small, before.small, sizeof state.small) != 0));
    now_ = state;
    now_.count = std::min<std::uint8_t>(state.count, kMost);
    // Never dark in a stage: the weapons would look black, and the first touch be lost.
    if (touch.down || other_page || state.playing || state.link != before.link) awake_since_ = now;

    int under = -1;
    if (now_.playing && other_page) Place(now_.count);
    // The first touch of a dark screen only lights it. Later the finger may slide.
    if (touch.down && !(dimmed_ && !held_) && now_.playing && now_.can_choose) {
        int nearest = 27 * 27;
        for (unsigned w = 0u; w < now_.count; ++w) {
            const int dx = place_[w].x + kTileW / 2 - touch.x, dy = place_[w].y + kTileH / 2 - touch.y;
            if ((now_.owned >> w & 1u) != 0u && dx * dx + dy * dy < nearest) {
                nearest = dx * dx + dy * dy;
                under = static_cast<int>(w);
            }
        }
    }
    const std::uint32_t asked_before = leave_asked_;
    if (leave_asked_ != 0u && now - leave_asked_ > 3000u) leave_asked_ = 0u;
    if (touch.down && !held_ && !dimmed_ && touch.y < 26 && touch.x < (leave_asked_ != 0u ? 160 : 76)) {
        leave_ = leave_asked_ != 0u;
        leave_asked_ = leave_ ? 0u : now;
        under = -1;
    }
    const bool carry_was = carry_down_;
    if (touch.down && !held_ && !dimmed_ && now_.playing && now_.carry != 0u && touch.x >= kCarryX &&
        touch.x < kCarryX + kCarryW && touch.y >= kCarryY - 4 && touch.y < kCarryY + kCarryH) {
        carry_down_ = carry_tapped_ = true;
    }
    if (!touch.down) carry_down_ = false;
    if (carry_down_) under = -1;
    const bool leave_changed = (asked_before != 0u) != (leave_asked_ != 0u);
    // The name in the corner, before the tile that reaches up to it.
    if (touch.down && !held_ && !dimmed_ && now_.playing && now_.link == Link::Shared && touch.y < 26 && touch.x >= other_x_ - 6) {
        other_tapped_ = true;
        under = -1;
    }
    const int was = pressed_;
    if (under != pressed_) {
        if (under >= 0) choice = under;
        pressed_ = under;
    }
    if (touch.down && dimmed_) {
        dimmed_ = false;
        ShowAll();
    }
    held_ = touch.down;
    if (!dimmed_ && now - awake_since_ > kDimAfter) {
        dimmed_ = true;
        ShowAll();
    } else if (dimmed_ && awake_since_ == now) {
        dimmed_ = false;
        ShowAll();
    }

    if (whole_ || other_page) {
        whole_ = false;
        dirty_count_ = 0u;
        Restore({0, 0, kWidth, kHeight});
        if (!now_.playing) DrawTitlePage();
        else {
            for (unsigned w = 0u; w < now_.count; ++w) DrawTile(w);
            DrawHub();
            DrawCarry();
        }
        DrawHeader();
        if (now_.playing) DrawTile(0u); // over the header's last lines
        dirty_count_ = 0u;
        ShowAll();
        return choice;
    }
    if (leave_changed || std::strcmp(before.big, now_.big) != 0 || before.lives != now_.lives || before.link != now_.link || before.own_player != now_.own_player ||
        before.delay_ms / 10u != now_.delay_ms / 10u) {
        DrawHeader();
        if (now_.playing) DrawTile(0u);
    } else {
        now_.delay_ms = before.delay_ms; // not worth a new picture
    }
    if (!now_.playing) return choice;
    bool hub = before.selected != now_.selected;
    for (unsigned w = 0u; w < now_.count; ++w) {
        const bool other = Units(before.energy[w]) != Units(now_.energy[w]);
        const int at = static_cast<int>(w);
        if (other || ((before.owned ^ now_.owned) >> w & 1u) != 0u || (was != pressed_ && (at == was || at == pressed_)) ||
            (before.selected != now_.selected && (w == before.selected || w == now_.selected)))
            DrawTile(w);
        hub = hub || (other && w == now_.selected);
    }
    if (hub) DrawHub();
    if (hub || before.carry != now_.carry || carry_was != carry_down_) DrawCarry();
    return choice;
}

void BottomScreen::DrawRow(int i) noexcept
{
    const Button& b = buttons_[i];
    const bool pressed = button_down_ == i, small = b.h < 26;
    Restore({b.x - 1, b.y - 1, b.x + b.w + 1, b.y + b.h + 1});
    Box(b.x, b.y, b.w, b.h, 8, pressed ? kEdge : kPanel, pressed ? 15u : 12u);
    Frame(b.x, b.y, b.w, b.h, 8, pressed ? kBright : kEdge, pressed ? 16u : 10u);
    const Font& font = small ? kSmallFont : kMediumFont;
    const int text = b.y + (b.h - (small ? 18 : 22)) / 2;
    const int wide = Text(kSmallFont, -1000, 0, b.key, kWhite, 0);
    const int cap = std::max(wide + 10, 20);
    Box(b.x + 6, b.y + (b.h - 18) / 2, cap, 18, 9, small ? kEdge : kBright, small ? 9u : 14u);
    Text(kSmallFont, b.x + 6 + cap / 2, b.y + (b.h - 18) / 2, b.key, small ? kWhite : kPanel, 1);
    Text(font, b.x + 14 + cap, text, b.label, kWhite, 0);
}

// Words into lines, around the middle. Returns where the next line would be.
int BottomScreen::Wrapped(const char* text, int y) noexcept
{
    while (*text != 0 && y < kHeight - 12) {
        const char look = *text >= 3 && *text <= 5 ? *text++ : 0;
        const Font& font = look == 3 ? kLargeFont : kSmallFont;
        char line[64];
        std::size_t length = 0u, words = 0u;
        while (text[length] != 0 && text[length] != '\n' && length < sizeof line - 1u) {
            line[length] = text[length];
            line[++length] = 0;
            if (text[length] != 0 && text[length] != ' ' && text[length] != '\n') continue;
            if (words != 0u && Text(font, -1000, 0, line, kWhite, 0) > kWidth - 28) {
                length = words;
                break;
            }
            words = length;
        }
        line[length] = 0;
        text += length;
        while (*text == ' ') ++text;
        if (*text == '\n') ++text;
        Text(font, kMiddleX, y, line, look == 5 ? kLow : look != 0 ? kWhite : kSoft, 1);
        y += length == 0u ? 8 : look == 3 ? 34 : 17;
    }
    return y;
}

void BottomScreen::ShowPage(const Page& page) noexcept
{
    dimmed_ = held_ = false;
    finger_since_page_ = false;
    button_down_ = -1;
    button_count_ = 0;
    whole_ = true; // the game's page starts anew after this one
    Restore({0, 0, kWidth, kHeight});
    if (page.title != nullptr) Text(kMediumFont, 9, 3, page.title, kWhite, 0);
    if (page.side != nullptr) Text(kSmallFont, kWidth - 9, 5, page.side, kSoft, 2);
    Box(9, 27, kWidth - 18, 1, 0, kBright, 7u);
    const auto button = [this](const Page::Row& row, int x, int y, int w, int h) {
        Button& b = buttons_[button_count_];
        b.x = x; b.y = y; b.w = w; b.h = h; b.id = row.id;
        std::snprintf(b.key, sizeof b.key, "%s", row.key);
        std::snprintf(b.label, sizeof b.label, "%s", row.label);
        DrawRow(button_count_++);
    };
    int rows = 0;
    while (rows < 6 && page.rows[rows].label != nullptr) ++rows;
    int y = 36;
    if (page.text != nullptr) y = Wrapped(page.text, y) + 4;
    if (page.percent >= 0) {
        Box(40, y + 6, 240, 8, 4, kEdge, 6u);
        Box(40, y + 6, std::clamp(page.percent * 240 / 100, 8, 240), 8, 4, kBright, 16u);
    }
    int step = 34;
    const int bottom = page.back.label != nullptr || page.foot != nullptr ? 210 : 234;
    // Never one over the other: a tap would mean the wrong one.
    if (rows > 0) step = std::clamp((bottom - y) / rows, 22, 34);
    y = std::max(y, std::min(bottom - rows * step, 44 + (bottom - 44 - rows * step) / 2));
    for (int i = 0; i < rows; ++i) button(page.rows[i], 20, y + i * step, kWidth - 40, step - 4);
    if (page.back.label != nullptr) {
        const int cap = std::max(Text(kSmallFont, -1000, 0, page.back.key, kWhite, 0) + 10, 20);
        button(page.back, 9, 213, cap + 26 + Text(kSmallFont, -1000, 0, page.back.label, kWhite, 0), 22);
    }
    if (page.foot != nullptr) Text(kSmallFont, kWidth - 9, 216, page.foot, kSoft, 2);
    dirty_count_ = 0u;
    ShowAll();
}

std::uint32_t BottomScreen::TouchPage(const Touch& touch) noexcept
{
    if (!touch.down) finger_since_page_ = true;
    if (!finger_since_page_) return 0u; // the finger that opened this page
    int under = -1;
    for (int i = 0; touch.down && i < button_count_; ++i) {
        const Button& b = buttons_[i];
        if (touch.x >= b.x - 4 && touch.x < b.x + b.w + 4 && touch.y >= b.y - 2 && touch.y < b.y + b.h + 4) under = i;
    }
    const int was = button_down_;
    if (under == was) return 0u;
    button_down_ = under;
    if (was >= 0) DrawRow(was);
    if (under >= 0) DrawRow(under);
    return !touch.down && was >= 0 ? buttons_[was].id : 0u;
}

bool BottomScreen::Present(std::uint16_t* screen) noexcept
{
    if (dirty_count_ == 0u) return false;
    for (unsigned i = 0u; i < dirty_count_; ++i) {
        const Rect& area = dirty_[i];
        for (int x = area.x0; x < area.x1; ++x) {
            const std::uint16_t* from = canvas_ + area.y0 * kWidth + x;
            std::uint16_t* to = screen + x * kHeight + (kHeight - 1 - area.y0);
            for (int y = area.y0; y < area.y1; ++y, from += kWidth, --to)
                *to = dimmed_ ? static_cast<std::uint16_t>((*from & 0xF7DEu) >> 1u) : *from;
        }
    }
    dirty_count_ = 0u;
    return true;
}

} // namespace double_rock::app
