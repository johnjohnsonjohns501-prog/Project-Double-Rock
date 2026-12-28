#include "weapon_icons.hpp"

namespace double_rock::app {
namespace {
constexpr std::uint32_t kBegin = 0x80800000u, kEnd = 0x81700000u, kPiece = 0x10000u, kPage = 0x1000u;
constexpr unsigned kBytes = 128u; // a picture

struct Suit { std::uint32_t dark, light; };
struct Set {
    std::uint32_t usual; // where they normally are
    std::uint32_t first; // four bytes to find them by, then the sum of two pictures
    std::uint32_t sum;
    std::uint8_t count;
    std::uint8_t light, dark, accent; // which of the 16 values is which
    const std::int8_t* pictures;      // of each weapon, counted from the one found
    const Suit* suits;
};
constexpr std::int8_t kPictures9[] = {0, 1, 2, 3, 5, 4, 6, 7, 8, 9, 10};
constexpr Suit kSuits9[] = {
    {0x2138EFFFu, 0x5A96FFFFu}, {0xE7005AFFu, 0xFF9E39FFu}, {0xC07A10FFu, 0xF7BE39FFu}, {0x8400F7FFu, 0xA58EFFFFu},
    {0x008A84FFu, 0x00EFDEFFu}, {0x1F9A2AFFu, 0x4ADF4AFFu}, {0x2F66D8FFu, 0xF7BE39FFu}, {0xB83CC4FFu, 0xF779FFFFu},
    {0x737173FFu, 0xBDBEBDFFu}, {0xDE2800FFu, 0xFFFFFFFFu}, {0xDE2800FFu, 0xFFFFFFFFu}};
constexpr std::int8_t kPictures10[] = {8, 28, 29, 32, 30, 33, 34, 35, 0, 36, 37, 1, 2, 3};
constexpr Suit kSuits10[] = {
    {0x0071EFFFu, 0x39BEFFFFu}, {0xBD00FFFFu, 0xFFFFFFFFu}, {0x0071EFFFu, 0xBDE7FFFFu}, {0xCE4908FFu, 0xBDBEBDFFu},
    {0x00868CFFu, 0x9CFFF7FFu}, {0x737173FFu, 0xF7BE39FFu}, {0xBD00BDFFu, 0xFF71B5FFu}, {0x737173FFu, 0xFFFFFFFFu},
    {0xDE2800FFu, 0xF7BE39FFu}, {0xDE2800FFu, 0xFFFFFFFFu}, {0xDE2800FFu, 0xFFFFFFFFu}, {0x2138EFFFu, 0xF7BE39FFu},
    {0xDE2800FFu, 0xFFBEB5FFu}, {0x8400F7FFu, 0xD6CFFFFFu}};
constexpr Set kSet9{0x809C1220u, 0xCEEEEEEEu, 0x44C11F38u, 11u, 14u, 15u, 7u, kPictures9, kSuits9};
constexpr Set kSet10{0x809C3420u, 0x02222222u, 0xE478EB54u, 14u, 2u, 3u, 7u, kPictures10, kSuits10};

std::uint32_t Sum(const std::uint8_t* bytes, unsigned count) noexcept
{
    std::uint32_t sum = 0x811C9DC5u;
    for (unsigned i = 0u; i < count; ++i) sum = (sum ^ bytes[i]) * 16777619u;
    return sum;
}
// The other characters have their own instead of Rush's two, and their own buster.
int Picture(const Set& set, bool mm9, unsigned weapon, BottomScreen::Who who) noexcept
{
    const unsigned rush = weapon - 9u;
    if (who == BottomScreen::ProtoMan && rush < 2u) return mm9 ? static_cast<int>(15u + rush) : rush == 0u ? 39 : 41;
    if (!mm9 && who == BottomScreen::Bass && rush == 0u) return 43;
    return set.pictures[weapon];
}
} // namespace

void WeaponIcons::Begin(bool mm9) noexcept
{
    mm9_ = mm9;
    found_ = 0u;
    next_ = 0u;
    rounds_ = 0u;
    handed_ = false;
}

bool WeaponIcons::Here(const runtime::GuestMemory& memory, std::uint32_t address) const noexcept
{
    const std::uint8_t* const at = memory.RamRange(address, kBytes * 2u);
    return at != nullptr && Sum(at, kBytes * 2u) == (mm9_ ? kSet9 : kSet10).sum;
}

void WeaponIcons::Look(const runtime::GuestMemory& memory, BottomScreen& screen, BottomScreen::Who who) noexcept
{
    const Set& set = mm9_ ? kSet9 : kSet10;
    if ((handed_ && who == who_) || (found_ == 0u && rounds_ >= 4u)) return;
    who_ = who;
    if (found_ == 0u) {
        if (next_ == 0u) {
            next_ = kBegin;
            if (Here(memory, set.usual)) found_ = set.usual;
        }
        // 64 KB a time, by the first four bytes only: well under a millisecond.
        for (std::uint32_t page = 0u; page < kPiece && found_ == 0u; page += kPage) {
            const std::uint8_t* const piece = memory.RamRange(next_ + page, kPage);
            if (piece == nullptr) continue; // not used by the game
            for (std::uint32_t at = 0u; at < kPage; at += 32u)
                if ((static_cast<std::uint32_t>(piece[at]) << 24u | static_cast<std::uint32_t>(piece[at + 1u]) << 16u |
                     static_cast<std::uint32_t>(piece[at + 2u]) << 8u | piece[at + 3u]) == set.first &&
                    Here(memory, next_ + page + at)) {
                    found_ = next_ + page + at;
                    break;
                }
        }
        if (found_ == 0u && (next_ += kPiece) >= kEnd) {
            next_ = kBegin;
            ++rounds_;
        }
    }
    if (found_ != 0u) Hand(memory, screen);
}

void WeaponIcons::Hand(const runtime::GuestMemory& memory, BottomScreen& screen) noexcept
{
    const Set& set = mm9_ ? kSet9 : kSet10;
    for (unsigned w = 0u; w < set.count; ++w) {
        const std::uint8_t* const from =
            memory.RamRange(found_ + static_cast<std::uint32_t>(Picture(set, mm9_, w, who_)) * kBytes, kBytes);
        if (from == nullptr) return;
        const Suit suit = w != 0u || who_ == BottomScreen::MegaMan ? set.suits[w]
            : who_ == BottomScreen::ProtoMan ? Suit{0xDE2800FFu, 0xBDBEBDFFu} : Suit{0x737173FFu, 0xFF9E39FFu};
        std::uint32_t pixels[256];
        for (unsigned t = 0u; t < 4u; ++t)
            for (unsigned i = 0u; i < 64u; ++i) {
                const std::uint8_t two = from[t * 32u + i / 2u];
                const unsigned value = i % 2u == 0u ? two >> 4u : two & 15u;
                pixels[(t / 2u * 8u + i / 8u) * 16u + t % 2u * 8u + i % 8u] =
                    value == set.light ? suit.light : value == set.dark ? suit.dark
                    : value == set.accent ? 0xFFF0C8FFu : value == 0u ? 0u : 0x000000FFu;
            }
        screen.SetIcon(w, pixels);
    }
    handed_ = true;
}

} // namespace double_rock::app
