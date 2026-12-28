#include "double_rock/mega_coop.hpp"

namespace double_rock::runtime {
namespace {
// Addresses of the US WiiWare game, found by comparing memory and by reading its code.
constexpr std::uint32_t kReadySteps = 30u;
constexpr std::int32_t kPixel = 256; // of the positions, of a picture 256 wide
constexpr std::uint32_t kDead = 7u;
constexpr std::uint32_t kJumping = 2u; // after standing and walking
constexpr std::uint32_t kReturnSteps = 180u; // three seconds
constexpr std::uint32_t kClimbing = 3u, kSliding = 4u;
constexpr std::uint32_t kLostSteps = 30u, kLostLong = 75u; // out of the picture
// Memory between the console's own words and the game, which nothing uses (Nintendo's
// start-up code ends at 0x80001800, the interrupt vectors are below it).
constexpr std::uint32_t kSpareObject = 0x80001800u;
constexpr std::uint32_t kSpareSuit = 0x80001A40u;   // after that object
constexpr std::uint32_t kShotPictures = 321u;        // of the 640 numbers of loaded things
// 501, 502 and 504 are never used: the games' own end at 337, and those given out while
// playing start at 512.
constexpr std::uint32_t kWaitForWeapon = 180u; // steps: a hit or a door takes less
constexpr std::uint32_t kSayCarry = 24u;   // among the weapons and characters both consoles tell
constexpr std::uint8_t kCarrySteps = 20u; // a press waits this long for the partner to be near
constexpr std::uint32_t kSuit = 320u;                // player 1's
constexpr std::uint32_t kOnePlayerRooms = 0x80061EF0u; // Mega Man 10, after the first room
// Player 2's rooms there: number, pictures of 64 bytes, lines of colours. The game gives
// the suit 768 pictures; the largest character has 659, and with 768 two of Endless
// Attack's enemies would find no room.
constexpr std::uint16_t kSecondRooms[3][3] = {{326u, 660u, 2u}, {327u, 64u, 0u}, {331u, 0u, 1u}};
constexpr std::uint16_t kUp = 1u, kDownKey = 2u, kLeft = 4u, kRight = 8u, kJump = 0x10u, kShoot = 0x20u;
constexpr std::int32_t kHands = 21 * kPixel; // of the carrying pose, above the feet
constexpr std::int32_t kThrowUp = -1536, kHopUp = -1216; // the game's own jump is -1280
constexpr std::uint8_t kThrowSteps = 14u;
constexpr std::uint32_t kWeaponIdle = 1u;    // of the states of a weapon being fired
constexpr std::uint32_t kFrame = 64u;        // on the game's stack, for its functions

std::uint32_t Action(const GuestMemory& memory, std::uint32_t object) noexcept
{
    std::uint32_t word = 0u;
    return memory.Load32(object + 0x10u, word) ? (word >> 16u) & 0xFFu : 0xFFu;
}
bool Down(const GuestMemory& memory, std::uint32_t object) noexcept
{
    std::uint16_t health = 0u;
    std::uint32_t flags = 0u;
    return !memory.Load16(object + 184u, health) || health == 0u ||
           !memory.Load32(object + 160u, flags) || (flags & 0x200u) != 0u ||
           Action(memory, object) == kDead;
}
void Copy32(GuestMemory& memory, std::uint32_t to, std::uint32_t from) noexcept
{
    std::uint32_t word = 0u;
    if (memory.Load32(from, word)) memory.Write32(to, word);
}

bool InMemory2(std::uint32_t address) noexcept
{
    return (address & 3u) == 0u && ((address >= 0x80004000u && address < 0x81800000u) ||
                                    (address >= 0x90000000u && address < 0x94000000u));
}
bool InMemory(std::uint32_t address) noexcept
{
    return address >= kSpareObject && address < 0x81800000u && (address & 3u) == 0u;
}
} // namespace

// Both games come from one engine; Mega Man 9's functions were found by comparing their
// code with Mega Man 10's, then read.
struct MegaCoop::Layout {
    std::uint32_t input_end, stage_mark; // the entries that are hooked
    std::uint32_t mark_kept, mark_none;  // where the game goes on after the second
    std::uint32_t mark_base;             // what it then has in r8
    std::uint32_t stage;                 // characters and buttons
    std::uint32_t slots;                 // 16 bytes each, the object first
    std::uint32_t second;                // player 2's among them
    std::uint32_t script, before, held, pressed; // from `stage`; buttons u16 per player
    std::uint32_t create;                // (stage, slot, description)
    std::uint32_t begin, playing;        // an object's routine: at first, under control
    std::uint32_t set_up;                // what the game makes player 1 with
    std::uint32_t second_table;          // lives, character, energies; 0: kept here
    std::uint32_t object_table, table_bytes;
    std::uint32_t stage_id;              // the stage's number; Mega Man 10: in the upper half
    std::uint32_t seeds[2];              // the game's random numbers, the C library's
    std::uint32_t empty;                 // a function that only returns
    std::uint32_t pads[2], pad_held, pad_pressed;
    std::uint32_t bars;                  // the game's own three are in bars + 8, 12 and 16
    std::uint32_t free_actions;          // those the game counts as free movement
    std::uint32_t stage_flags;           // bit 0: a player is down
    std::uint32_t down_count;            // steps player 1 has been down; 30: explode
    std::uint32_t earlier, weapon, state_flags, edges; // in an object
    std::uint32_t flags_playing;         // what state_flags has under control
    std::uint32_t pool, object_bytes;    // 0: the game has room for more than one player
    // (object, weapon): changes it as the game's menu does. Of the table in an object:
    // lives, character, energies (u16), and a bit for each weapon owned.
    std::uint32_t set_weapon, selected, owned, weapons;
    std::uint32_t camera;                // left and top of the picture, as it is drawn
    // Suits: what is loaded (in an object), the table of loaded things, the colours of
    // all suits, the list of colours to copy, and whose colours the energy bar has.
    std::uint32_t suit, loaded, suits, colors, bar_kind;
    std::uint32_t shot_colors;           // the rest of a shot's colours, 24 bytes
    // Numbers of player 2's rooms: suit, pictures of shots, their colours. Mega Man 10
    // makes them itself and leaves them empty; in Mega Man 9 the suit gets the second,
    // unused line of player 1's, and the other two are made by MakeRoom.
    std::uint32_t second_suit, second_pictures, second_colors;
    bool make_rooms;
    std::uint32_t set_pose;              // (object, pose)
    // The number of a character's pictures, by character and kind of pose; the tables of
    // the files the pictures come from; the room for a player 2 who is somebody else.
    std::uint32_t pictures, files, own_room;
    // The game's scenes: what runs, and from `progress` on the stage, the lives, weapons
    // and everything else that a stage starts from.
    std::uint32_t scenes, progress, progress_end;
    // In an object: the middle of the picture, two words. Mega Man 10 lets nobody climb who
    // is above it, and fills it in for player 1 only; 0: the game has no such thing.
    std::uint32_t middle;
    std::uint32_t main;                  // what the whole game does, and after it
    std::uint32_t difficulty;            // Mega Man 10: a byte outside the scenes; 0: none
};

namespace {
constexpr std::uint32_t kStage10 = 0x805100F8u, kStage9 = 0x80304CB4u;
}
// The US WiiWare games.
const MegaCoop::Layout MegaCoop::kMm10{
    kInputEnd10, kStageMark10, 0x8003E844u, 0x8003E8F4u, 0x8050FFD0u,
    kStage10, kStage10 + 44u, kStage10 + 44u + 16u, 302u, 460u, 468u, 476u,
    0x800401A8u, 0x80064DD0u, 0x80064DE8u, 0x80075D7Cu, 0x80535AA0u, 336u, 68u,
    0x8053671Cu, {0x805359D0u, 0x8067B900u}, 0x80016340u,
    {0x80453488u, 0x804543B8u}, 3856u, 3864u, 0x8050D3A8u,
    0x8013u, 0x80510304u, 0x8067CB39u, 204u, 0xF0u, 0x108u, 500u,
    0x20u, 0u, 0u,
    0x8007402Cu, 272u, 368u, 15u, 0x80467608u,
    260u, 0x80596D38u, 0x802EE950u, 0x8059DF68u, 325u, 0x802EEAB0u,
    326u, 327u, 331u, false, 0x80079218u, 0x802EE8E8u, 0x80457598u, 326u,
    0x805336E8u, 8952u, 9312u, 580u, 0x8050D3F0u, 0x80510668u};
// Slot 1 is the boss's here (its health goes to the bar at the right), so player 2 has
// the last of the twelve.
const MegaCoop::Layout MegaCoop::kMm9{
    kInputEnd9, kStageMark9, 0x8007DD44u, 0x8007DDF4u, 0x80304B90u,
    kStage9, kStage9 + 44u, kStage9 + 44u + 11u * 16u, 246u, 372u, 380u, 388u,
    0x800815CCu, 0x800ABB58u, 0x800ABB70u, 0x800B709Cu, 0u, 332u, 60u,
    0x80316214u, {0x80316204u, 0x804ED8F8u}, 0x8000D854u,
    {0x80319DA0u, 0x80319DA0u + 2156u}, 2136u, 2144u, 0x80301308u,
    0x13u, 0x80304E68u, 0x804EE970u, 200u, 0xECu, 0x104u, 424u,
    0x10u, 0x804EE8ACu, 552u,
    0x800B5894u, 268u, 356u, 11u, 0x80396D38u,
    256u, 0x8037CC40u, 0x8027EBA8u, 0x8038B2F8u, 324u, 0x8027ECD8u,
    502u, 501u, 504u, true, 0x800B9F74u, 0x8027EB54u, 0x80383E70u, 502u,
    0x803140C0u, 8532u, 8832u, 0u, 0x80301420u, 0u};

void MegaCoop::SetGame(bool mm9) noexcept { at_ = mm9 ? &kMm9 : &kMm10; }

void MegaCoop::Enable(bool on) noexcept
{
    enabled_ = on;
    suit_line_ = 0u;
    room_twice_ = false;
    rooms_left_ = 0u;
    remote_ = own_ = ready_steps_ = 0u;
    kept_ = false;
    LetGo();
    flying_ = 0u;
    for (int i = 0; i < 2; ++i) buttons_[i] = mute_[i] = 0u, posed_[i] = repose_[i] = false, throwing_[i] = 0u;
    told_ = known_ = own_room_ = false;
    present_ = begun_ = agreed_ = starting_ = false;
    lost_steps_ = lost_ = 0u;
    for (int i = 0; i < 2; ++i) wanted_[i] = said_[i] = due_[i] = carry_asked_[i] = 0u, carry_wanted_[i] = false;
    carry_there_ = carry_near_ = false;
}

bool MegaCoop::Free(std::uint32_t action) const noexcept
{
    return action < 32u && ((1u << action) & at_->free_actions) != 0u;
}

std::uint16_t MegaCoop::GameButtons(std::uint32_t remote) noexcept
{
    // Remote held sideways: its up is the screen's left.
    std::uint16_t game = 0u;
    if ((remote & 0x0008u) != 0u) game |= 0x0004u; // left
    if ((remote & 0x0004u) != 0u) game |= 0x0008u; // right
    if ((remote & 0x0002u) != 0u) game |= 0x0001u; // up
    if ((remote & 0x0001u) != 0u) game |= 0x0002u; // down
    if ((remote & 0x0100u) != 0u) game |= 0x0010u; // 2: jump
    if ((remote & 0x0200u) != 0u) game |= 0x0020u; // 1: shoot
    return game;
}

void MegaCoop::Run(ppc::PPCState& state, Call call, std::uint32_t function) noexcept
{
    state.gpr[1] = saved_.gpr[1] - kFrame;
    state.lr = at_->input_end;
    state.pc = function;
    call_ = call;
}

void MegaCoop::LookAtArms(const GuestMemory& memory) noexcept
{
    for (std::uint32_t i = 0u; i < 2u; ++i) {
        std::uint32_t object = 0u, routine = 0u, word = 0u;
        Arms arms{};
        if ((i == 0u || enabled_) &&
            memory.Load32((i == 0u ? at_->slots : at_->second), object) && InMemory(object) &&
            memory.Load32(object + 0x18u, routine) &&
            (routine == at_->playing || routine == at_->begin)) {
            const std::uint32_t table = object + at_->object_table;
            arms.there = true;
            arms.count = static_cast<std::uint8_t>(at_->weapons);
            if (memory.Load32(object + at_->selected, word)) arms.selected = static_cast<std::uint8_t>(word >> 24u);
            if (memory.Load32(table, word)) {
                arms.lives = static_cast<std::uint8_t>(word >> 24u);
                arms.character = static_cast<std::uint8_t>(word >> 16u);
            }
            for (std::uint32_t w = 0u; w < at_->weapons; ++w)
                memory.Load16(table + 2u + w * 2u, arms.energy[w]);
            memory.Load32(object + at_->owned, arms.owned);
            std::uint16_t health = 0u;
            memory.Load16(object + 184u, health);
            arms.health = static_cast<std::uint8_t>(health > 255u ? 0u : health);
        }
        arms_[i] = arms;
    }
}

void MegaCoop::LoadSuit(ppc::PPCState& state, GuestMemory& memory) noexcept
{
    const bool mm9 = at_ == &kMm9;
    const std::uint32_t suit = mm9 ? state.gpr[3] : state.gpr[4], kind = (mm9 ? state.gpr[4] : state.gpr[5]) & 0xFFFFu;
    state.pc = state.lr & ~std::uint32_t{3u};
    // 640 kinds of loaded things, each a number of 96 entries: how many lines of sixteen
    // colours it has, and the first of them.
    const auto look = [&](std::uint32_t which, std::uint32_t& line, std::uint32_t& lines) {
        std::uint32_t word = 0u;
        line = lines = 0u;
        if (!memory.Load32((at_->loaded + 7832u + which) & ~3u, word)) return;
        const std::uint32_t entry = word >> (24u - (which & 3u) * 8u) & 0xFFu;
        if (entry == 0xFFu) return;
        if (memory.Load32(at_->loaded + 5656u + (entry & 0xFFu) * 16u + 4u, word)) lines = word & 0xFFu;
        if (memory.Load32(at_->loaded + 5656u + (entry & 0xFFu) * 16u + 8u, word)) line = word >> 24u;
    };
    const auto copy = [&](std::uint32_t from, std::uint32_t line, std::uint32_t bytes, std::uint32_t skip = 0u) {
        std::uint32_t count = 0u, word = 0u;
        if (!memory.Load32(at_->colors, count) || count >= 32u) return false;
        const std::uint32_t at = at_->colors + 4u + count * 12u;
        memory.Load32(at, word);
        memory.Write32(at, 0x40000000u | bytes);
        memory.Write32(at + 4u, 512u + line * 32u + skip);
        memory.Write32(at + 8u, from);
        return memory.Write32(at_->colors, count + 1u);
    };
    std::uint32_t from = at_->suits + suit * 16u, line = 0u, lines = 0u, second = 0u;
    look(kind, line, lines);
    const bool other = enabled_ && lines >= 2u && memory.Load32(at_->second, second) && InMemory(second) &&
                       state.gpr[31] == second;
    if (other) {
        if (suit == 0u) {
            // With the buster both would be blue: orange, as the mark above player 2.
            for (std::uint32_t i = 0u; i < 16u; i += 4u) Copy32(memory, kSpareSuit + i, from + i);
            memory.Write32(kSpareSuit + 4u, 0xDB43FE4Cu);
            from = kSpareSuit;
        }
        const bool moved = own_room_ && kind == at_->own_room;
        std::uint32_t own = moved ? line : line + 1u;
        if (moved) look(kSuit, line, lines); // player 1's, which the rest is counted from
        if (moved && lines < 2u) return;
        if (!moved && at_->second_suit != 0u) {
            std::uint32_t first = own, count = 0u;
            look(at_->second_suit, first, count);
            if (count >= 2u && first > line) own = first;
            else if (!at_->make_rooms) return;
        }
        bool all = copy(from, own, 16u);
        // What else player 1 has: from where the game keeps the colours it has loaded.
        if (all && at_->second_suit != 0u)
            all = copy(at_->colors + 904u + line * 32u + 16u, own, 16u, 16u) &&
                  copy(at_->colors + 904u + (line + 1u) * 32u, own + 1u, 32u);
        if (all) suit_line_ = static_cast<std::uint8_t>(own - line);
        look(at_->second_colors, line, lines);
        if (all && lines != 0u) all = copy(from, line, 8u) && copy(at_->shot_colors, line, 24u, 8u);
        if (!all) memory.Write8(second + at_->suit, 0xFEu); // the list is full: in the next step
        return; // the bar beside the health bar is player 1's
    }
    copy(from, line, 16u);
    look(at_->bar_kind, line, lines);
    copy(from, line, 8u);
}

void MegaCoop::MakeRoom(ppc::PPCState& state, GuestMemory&) noexcept
{
    // (table, pictures, colours, where, number, flags) in r3 to r8.
    if (rooms_left_ != 0u) {
        // Mega Man 10 sets up Challenges and Endless Attack for one player. Without rooms
        // of its own player 2 had player 1's suit: whoever changed weapons changed both.
        const auto& room = kSecondRooms[3u - rooms_left_--];
        state.gpr[3] = room_asked_[0];
        state.gpr[4] = room[1];
        state.gpr[5] = room[2];
        state.gpr[6] = 0u;
        state.gpr[7] = room[0];
        state.gpr[8] = 3u;
        state.lr = rooms_left_ != 0u ? state.pc : room_asked_[6];
    } else if (enabled_ && !at_->make_rooms && state.gpr[7] == kSuit && state.lr == kOnePlayerRooms) {
        rooms_left_ = 3u;
        room_asked_[0] = state.gpr[3];
        room_asked_[6] = state.lr;
        state.lr = state.pc; // back to here
    } else if (room_twice_) {
        room_twice_ = false;
        for (std::uint32_t i = 0u; i < 6u; ++i) state.gpr[3u + i] = room_asked_[i];
        state.lr = room_asked_[6];
    } else if (enabled_ && at_->make_rooms && (state.gpr[7] == kShotPictures || state.gpr[7] == at_->bar_kind || state.gpr[7] == kSuit)) {
        room_twice_ = true;
        for (std::uint32_t i = 0u; i < 6u; ++i) room_asked_[i] = state.gpr[3u + i];
        room_asked_[6] = state.lr;
        state.gpr[7] = state.gpr[7] == kShotPictures ? at_->second_pictures
                       : state.gpr[7] == kSuit ? at_->own_room : at_->second_colors;
        state.lr = state.pc; // back to here
    }
    state.gpr[9] = state.gpr[3] + state.gpr[7]; // the instruction that is hooked
    state.pc += 4u;
}

// A shot has who fired it in +52; what comes out of a shot has the shot there.
bool MegaCoop::OfSecond(const GuestMemory& memory, std::uint32_t object) const noexcept
{
    std::uint32_t second = 0u;
    if (!enabled_ || !memory.Load32(at_->second, second) || !InMemory(second)) return false;
    for (int i = 0; i < 3; ++i) {
        if (!memory.Load32(object + 52u, object) || !InMemory(object)) return false;
        if (object == second) return true;
    }
    return false;
}

void MegaCoop::ChoosePictures(ppc::PPCState& state, GuestMemory& memory) noexcept
{
    const std::uint32_t object = state.gpr[3];
    std::uint32_t number = state.gpr[4] & 0xFFFFu, word = 0u;
    if (number == kShotPictures && OfSecond(memory, object) &&
        memory.Load32((at_->loaded + 7192u + at_->second_pictures) & ~3u, word) &&
        (word >> (24u - (at_->second_pictures & 3u) * 8u) & 0xFFu) != 0xFFu)
        number = at_->second_pictures;
    std::uint8_t flags = 0u;
    memory.Read8(object + 11u, flags);
    memory.Write16(object + 40u, static_cast<std::uint16_t>(number));
    memory.Write8(object + 11u, flags | 4u);
    state.gpr[0] = flags | 4u;
    state.pc = state.lr & ~std::uint32_t{3u};
}

void MegaCoop::ChooseColors(ppc::PPCState& state, GuestMemory& memory) noexcept
{
    const std::uint32_t object = state.gpr[3];
    std::uint32_t number = state.gpr[4] & 0xFFFFu, word = 0u;
    if (number == at_->bar_kind && OfSecond(memory, object) &&
        memory.Load32((at_->loaded + 7832u + at_->second_colors) & ~3u, word) &&
        (word >> (24u - (at_->second_colors & 3u) * 8u) & 0xFFu) != 0xFFu)
        number = at_->second_colors;
    // Mega Man 10's shots have the colours of the suit; for player 2 it knows none.
    if (!at_->make_rooms && (number == 0u || number == kSuit) && suit_line_ != 0u && OfSecond(memory, object)) {
        number = kSuit;
        memory.Write8(object + 0x2Cu, suit_line_);
    }
    std::uint8_t flags = 0u;
    memory.Read8(object + 12u, flags);
    memory.Write8(object + 13u, static_cast<std::uint8_t>(number));
    memory.Write8(object + 12u, flags | 1u);
    memory.Write8(object + 14u, static_cast<std::uint8_t>(number >> 8u));
    state.gpr[5] = flags;
    state.gpr[4] = flags | 1u;
    state.gpr[0] = number >> 8u;
    state.pc = state.lr & ~std::uint32_t{3u};
}

void MegaCoop::LookAtPlaces(const GuestMemory& memory) noexcept
{
    std::uint32_t left = 0u, top = 0u, place = 0u;
    std::int32_t x[2]{}, y[2]{};
    bool good = enabled_ && present_ && !starting_ && memory.Load32(at_->camera, left) && memory.Load32(at_->camera + 4u, top);
    for (std::uint32_t i = 0u; good && i < 2u; ++i) {
        std::uint32_t object = 0u, px = 0u, py = 0u;
        good = memory.Load32(i == 0u ? at_->slots : at_->second, object) && InMemory(object) &&
               memory.Load32(object + 0x60u, px) && memory.Load32(object + 0x64u, py);
        x[i] = static_cast<std::int32_t>(px - left) / kPixel;
        y[i] = static_cast<std::int32_t>(py - top) / kPixel;
        good = good && x[i] >= 0 && x[i] < 256 && y[i] >= 0 && y[i] < 256;
        if (i == 1u) good = good && !Down(memory, object);
    }
    // Player 2's health and the energy of its weapon, in the 28 parts of the game's bars.
    // The game has no place for them beside player 1's; they come and go with those.
    std::uint32_t bars = 0u, own = 0u;
    std::uint8_t shown = 0u;
    const Arms& arms = arms_[1];
    if (enabled_ && present_ && !starting_ && arms.there && memory.Load32(at_->bars + 8u, own) &&
        InMemory(own) && memory.Read8(own + 139u, shown) && shown != 0u) {
        bars = 0x80000000u | std::min<std::uint32_t>(arms.health, 28u);
        if (arms.selected != 0u && arms.selected < arms.count)
            bars |= 0x10000u | std::min<std::uint32_t>((arms.energy[arms.selected] + 255u) >> 8u, 28u) << 8u;
    }
    bars_.store(bars, std::memory_order_relaxed);
    if (good) place = 0x80000000u | static_cast<std::uint32_t>(y[1]) << 10u | static_cast<std::uint32_t>(x[1]);
    place_.store(place, std::memory_order_relaxed);
}

// One step's requests, from the screen of this console or from both of them.
bool MegaCoop::ChangeWeapon(ppc::PPCState& state, GuestMemory& memory) noexcept
{
    const bool linked = enabled_ && partner_ != nullptr && partner_->playing();
    for (std::uint32_t i = 0u; i < 2u; ++i) {
        if (!linked) {
            // Waits a second at most for a moment in which the player moves freely.
            if (wanted_[i] != 0u && due_[i] == 0u) due_[i] = wanted_[i];
            wanted_[i] = 0u;
        }
        if (due_[i] == 0u) continue;
        std::uint32_t object = 0u, routine = 0u, owned = 0u, word = 0u, chain = 0u;
        const std::uint32_t weapon = due_[i] - 1u;
        if ((i != 0u && !present_) || ++wanted_steps_[i] > kWaitForWeapon || weapon >= std::min<std::uint32_t>(at_->weapons, 14u) ||
            !memory.Load32((i == 0u ? at_->slots : at_->second), object) || !InMemory(object) ||
            !memory.Load32(object + at_->owned, owned) || (owned & (1u << weapon)) == 0u ||
            !memory.Load32(object + at_->selected, word) || (word >> 24u) == weapon) {
            due_[i] = 0u;
            wanted_steps_[i] = 0u;
            continue;
        }
        // On a ladder too, as the game's own quick change does, but not in the middle of a
        // shot: there the pose is the shot's.
        std::uint32_t state_now = 0u;
        memory.Load32(object + at_->weapon, state_now);
        const std::uint32_t action = Action(memory, object);
        if (!memory.Load32(object + 0x18u, routine) || routine != at_->playing ||
            !(Free(action) || (action == kClimbing && (state_now & 0xFFu) == kWeaponIdle)) || Down(memory, object) ||
            !memory.Load32(state.gpr[1], chain) ||
            !memory.Write32(state.gpr[1] - kFrame, state.gpr[1]))
            continue;
        due_[i] = 0u;
        wanted_steps_[i] = 0u;
        // What the game's quick change does as well (0x80073B78 in Mega Man 10): the old
        // weapon's shot is over, or the new one goes on in the middle of it and does not
        // fire. And as its menu does, no colour of a charged shot stays.
        std::uint32_t next = 0u;
        memory.Load32(object + at_->weapon + 4u, next);
        memory.Write32(object + at_->weapon, (state_now & 0xFFFFFF00u) | kWeaponIdle);
        memory.Write32(object + at_->weapon + 4u, (state_now & 0xFFu) << 8u | (next >> 24u));
        memory.Write8(object + at_->weapon + 8u, static_cast<std::uint8_t>(next >> 16u));
        if (at_ == &kMm10 && memory.Load32(object + at_->state_flags, word))
            memory.Write32(object + at_->state_flags, word | 0x00040000u); // this bit is another thing in Mega Man 9
        std::uint8_t shown = 0u;
        if (memory.Read8(object + at_->suit + 1u, shown) && shown == (at_ == &kMm9 ? 14u : 15u))
            memory.Write8(object + at_->suit + 1u, 0xFFu);
        saved_ = state;
        state.gpr[3] = object;
        state.gpr[4] = weapon;
        Run(state, Call::Weapon, at_->set_weapon);
        return true;
    }
    return false;
}

void MegaCoop::LetGo() noexcept
{
    if (carrier_ != 0u) repose_[carrier_ - 1u] = true;
    carrier_ = 0u;
}

// Once per step, before the game moves the players. `held` are their buttons, in and out.
void MegaCoop::Lift(GuestMemory& memory, const std::uint32_t (&object)[2],
                    std::uint16_t (&held)[2]) noexcept
{
    std::uint32_t word = 0u;
    std::int32_t x[2]{}, y[2]{};
    bool able[2]{};
    std::uint16_t raw[2]{held[0], held[1]}, pressed[2]{};
    for (std::uint32_t i = 0u; i < 2u; ++i) {
        std::uint32_t routine = 0u;
        pressed[i] = static_cast<std::uint16_t>(raw[i] & ~buttons_[i]);
        buttons_[i] = raw[i];
        mute_[i] &= raw[i];
        memory.Load32(object[i] + 0x60u, word), x[i] = static_cast<std::int32_t>(word);
        memory.Load32(object[i] + 0x64u, word), y[i] = static_cast<std::int32_t>(word);
        able[i] = memory.Load32(object[i] + 0x18u, routine) && routine == at_->playing &&
                  Action(memory, object[i]) <= kJumping && !Down(memory, object[i]);
        if (throwing_[i] != 0u && --throwing_[i] == 0u) repose_[i] = true;
    }
    const auto apart = [&](std::int32_t limit_x, std::int32_t limit_y) {
        const std::int32_t dx = x[0] - x[1], dy = y[0] - y[1];
        return dx > limit_x || dx < -limit_x || dy > limit_y || dy < -limit_y;
    };
    const bool together = able[0] && able[1];
    carry_there_ = together;
    carry_near_ = together && !apart(20 * kPixel, 12 * kPixel);
    // On one console the button counts at once, on two when both have heard of it.
    for (std::uint32_t i = 0u; partner_ == nullptr && i < 2u; ++i)
        if (carry_wanted_[i]) carry_wanted_[i] = false, carry_asked_[i] = kCarrySteps;
    if (carrier_ != 0u && (!together || apart(48 * kPixel, 64 * kPixel))) LetGo();
    if (carrier_ == 0u && flying_ == 0u && carry_near_) {
        for (std::uint32_t i = 0u; i < 2u && carrier_ == 0u; ++i) {
            std::uint32_t speed = 0u;
            if (carry_asked_[i] == 0u ||
                !memory.Load32(object[i] + 108u, speed) || speed != 0u)
                continue;
            carrier_ = static_cast<std::uint8_t>(i + 1u);
            carried_from_[0] = x[i];
            carried_from_[1] = y[i];
            mute_[i] |= kShoot;
            pressed[i] = 0u;
            carry_asked_[0] = carry_asked_[1] = 0u;
            repose_[i] = true;
            ++stats_.lifted;
        }
    }
    if (carrier_ != 0u) {
        const std::uint32_t c = carrier_ - 1u, d = c ^ 1u;
        std::uint32_t looks = 0u, other = 0u;
        memory.Load32(object[c] + 8u, looks);
        memory.Load32(object[d] + 8u, other);
        const bool jumps = (pressed[d] & kJump) != 0u, throws = (pressed[c] & kShoot) != 0u,
                   lets = carry_asked_[c] != 0u;
        // Where the carrier will be after this step, as far as the last one tells.
        const auto step = [](std::int32_t now, std::int32_t before) {
            const std::int32_t moved = now - before;
            return moved > 8 * kPixel || moved < -8 * kPixel ? 0 : moved;
        };
        memory.Write32(object[d] + 0x60u, static_cast<std::uint32_t>(x[c] + step(x[c], carried_from_[0])));
        memory.Write32(object[d] + 0x64u, static_cast<std::uint32_t>(y[c] + step(y[c], carried_from_[1]) - kHands));
        memory.Write32(object[d] + 108u, 0u);
        carried_from_[0] = x[c];
        carried_from_[1] = y[c];
        mute_[c] |= pressed[c] & kShoot;
        mute_[d] |= raw[d] & kJump;
        if (jumps || throws) {
            memory.Write32(object[d] + 108u, static_cast<std::uint32_t>(jumps ? kHopUp : kThrowUp));
            flying_ = static_cast<std::uint8_t>(d + 1u);
            flight_ = jumps ? 0u : (looks & 0x1000u) != 0u ? kRight : kLeft;
            if (!jumps) {
                throwing_[c] = kThrowSteps;
                ++stats_.thrown;
            }
            LetGo();
        } else if (lets) {
            carry_asked_[0] = carry_asked_[1] = 0u;
            LetGo();
        } else {
            // Both look the same way; who is carried does not walk, and the other
            // neither shoots nor slides.
            memory.Write32(object[d] + 8u, (other & ~std::uint32_t{0x1000u}) | (looks & 0x1000u));
            held[d] &= kShoot;
            held[c] &= static_cast<std::uint16_t>(~(kShoot | kDownKey));
        }
    }
    if (flying_ != 0u) {
        const std::uint32_t d = flying_ - 1u;
        std::uint32_t speed = 0u;
        memory.Load32(object[d] + 108u, speed);
        if (!able[d] || static_cast<std::int32_t>(speed) >= 0) {
            flying_ = 0u;
        } else {
            // The way up is as high as with the jump button held.
            if (flight_ != 0u) held[d] = static_cast<std::uint16_t>((held[d] & ~(kLeft | kRight)) | flight_);
            held[d] |= kJump;
            mute_[d] &= static_cast<std::uint16_t>(~kJump);
        }
    }
    for (std::uint32_t i = 0u; i < 2u; ++i) {
        held[i] &= static_cast<std::uint16_t>(~mute_[i]);
        if (carry_asked_[i] != 0u) --carry_asked_[i];
    }
}

std::uint32_t MegaCoop::PictureNumber(const GuestMemory& memory, std::uint32_t character,
                                      std::uint32_t pose) const noexcept
{
    std::uint32_t table = 0u;
    std::uint16_t number = 0u;
    if (!memory.Load32(at_->pictures + character * 4u, table) || !InMemory(table) ||
        !memory.Load16(table + ((pose >> 16u) & 0x7Fu) * 2u, number))
        return 0u;
    return number;
}

bool MegaCoop::Room(const GuestMemory& memory, std::uint32_t number) const noexcept
{
    std::uint32_t word = 0u;
    return memory.Load32((at_->loaded + 7192u + number) & ~3u, word) &&
           (word >> (24u - (number & 3u) * 8u) & 0xFFu) != 0xFFu;
}

// The game copies the pictures of one character out of its files, which stay in memory.
// Those of another are used where they are. As 0x8001D494 finds them.
bool MegaCoop::FindPictures(GuestMemory& memory, std::uint32_t number, bool put) const noexcept
{
    if (number == 0u || number >= 512u) return false;
    for (std::uint32_t kind = 0u; kind < 2u; ++kind) { // pixels, then shapes and steps
        std::uint32_t at = 0u;
        if (number < 384u) {
            std::uint32_t table = 0u, file = 0u, start = 0u, end = 0u;
            if (!memory.Load32(at_->files + 8200u + kind * 8u, table) || !InMemory2(table) ||
                !memory.Load32(at_->files + 8196u + kind * 8u, file) || file >= 256u ||
                !memory.Load32(at_->files + 8236u + file * 4u, at) ||
                !memory.Load32(table + 4u + number * 4u, start) ||
                !memory.Load32(table + 8u + number * 4u, end) || end <= start)
                return false;
            at += start / 2u;
        } else {
            // A file of its own, "f180.bin" and "o180.bin", from a download.
            constexpr char kDigits[] = "0123456789abcdef";
            const char name[9]{kind == 0u ? 'f' : 'o', kDigits[number >> 8u], kDigits[number >> 4u & 15u],
                               kDigits[number & 15u], '.', 'b', 'i', 'n', '\0'};
            std::uint32_t files = 0u;
            memory.Load32(at_->files + 8232u, files);
            for (std::uint32_t i = 0u; i < files && i < 256u && at == 0u; ++i) {
                const std::uint32_t entry = at_->files + 9264u + i * 80u;
                std::uint8_t letter = 0u;
                std::uint32_t skip = 0u;
                while (skip < 2u && memory.Read8(entry + skip, letter) && (letter == '.' || letter == '/')) ++skip;
                std::uint32_t same = 0u;
                while (same < 9u && memory.Read8(entry + skip + same, letter) &&
                       letter == static_cast<std::uint8_t>(name[same]))
                    ++same;
                if (same == 9u) memory.Load32(at_->files + 8236u + i * 4u, at);
            }
        }
        if (!InMemory2(at)) return false;
        if (put) memory.Write32(at_->files + (kind == 0u ? 4u : 2052u) + number * 4u, at);
    }
    return true;
}

void MegaCoop::SetPose(ppc::PPCState& state, GuestMemory& memory) noexcept
{
    for (std::uint32_t i = 0u; enabled_ && i < 2u; ++i) {
        std::uint32_t object = 0u;
        if (!memory.Load32((i == 0u ? at_->slots : at_->second), object) || object == 0u || object != state.gpr[3])
            continue;
        const std::uint32_t pose = asked_[i] = state.gpr[4];
        posed_[i] = true;
        if (i == 1u && own_room_) (void)FindPictures(memory, PictureNumber(memory, character_, pose), true);
        if (!carry_poses_ || (carrier_ != i + 1u && throwing_[i] == 0u)) break;
        const std::uint32_t kind = pose & 0xFFu;
        std::uint32_t with = 0u; // the same pose with raised arms
        switch (kind) {
        case 0u: case 9u: case 21u: with = 27u; break;
        case 1u: case 10u: with = 28u; break;
        case 2u: case 11u: case 22u: with = 0x0200001Du; break;
        case 3u: case 12u: case 23u: with = 30u; break;
        case 4u: with = 31u; break;
        case 8u: with = 36u; break;
        default: break;
        }
        if (with != 0u && carrier_ != i + 1u) with = with == 30u ? 35u : with == 36u ? 0u : 34u;
        if (with != 0u) state.gpr[4] = with;
        break;
    }
    // The instruction that is hooked: stwu r1,-32(r1).
    memory.Write32(state.gpr[1] - 32u, state.gpr[1]);
    state.gpr[1] -= 32u;
    state.pc += 4u;
}

// Lifting and letting go change no movement, so the game sets no pose by itself.
bool MegaCoop::Repose(ppc::PPCState& state, GuestMemory& memory) noexcept
{
    for (std::uint32_t i = 0u; i < 2u; ++i) {
        if (!repose_[i]) continue;
        repose_[i] = false;
        std::uint32_t object = 0u, routine = 0u, chain = 0u;
        if (!posed_[i] || !memory.Load32((i == 0u ? at_->slots : at_->second), object) ||
            !InMemory(object) || !memory.Load32(object + 0x18u, routine) || routine != at_->playing ||
            !memory.Load32(state.gpr[1], chain) || !memory.Write32(state.gpr[1] - kFrame, state.gpr[1]))
            continue;
        saved_ = state;
        state.gpr[3] = object;
        state.gpr[4] = asked_[i];
        Run(state, Call::Pose, at_->set_pose);
        return true;
    }
    return false;
}

bool MegaCoop::CanCreate(const GuestMemory& memory, std::uint32_t& player) const noexcept
{
    std::uint32_t other = 0u, routine = 0u, link = 0u;
    return memory.Load32(at_->slots, player) && InMemory(player) &&
           memory.Load32(at_->second, other) && other == 0u &&
           memory.Load32(player + 0x18u, routine) && routine == at_->playing &&
           memory.Load32(player + 0x1Cu, link) && link == at_->slots &&
           (partner_ == nullptr || (partner_->playing() && known_));
}

// Mega Man 9 has room for a single player object. A second one is added to the list of
// free ones as 0x800E8ABC makes that list; the game's own reset (0x800E8BB8) takes it
// back like the first.
bool MegaCoop::MakeRoom(GuestMemory& memory, std::uint32_t player) const noexcept
{
    if (at_->pool == 0u) return true;
    std::uint32_t pool = 0u, free = 0u, node = 0u, word = 0u;
    if (!memory.Load32(at_->pool, pool) || !InMemory(pool) || !memory.Load32(pool + 16u, free))
        return false;
    if (free != 0u) return true;
    // Still in the list of those in use?
    if (!memory.Load32(pool + 20u, node)) return false;
    for (int i = 0; node != pool + 20u; ++i)
        if (node == kSpareObject || i == 8 || !InMemory(node) || !memory.Load32(node + 4u, node))
            return false;
    for (std::uint32_t at = 0u; at < at_->object_bytes; at += 4u)
        memory.Write32(kSpareObject + at, 0u);
    memory.Load32(pool + 4u, word);
    memory.Write32(kSpareObject + 8u, (word >> 16u) << 24u);
    Copy32(memory, kSpareObject + 0x20u, player + 0x20u); // whose pictures
    memory.Write32(pool + 16u, kSpareObject);
    return memory.Write16(pool + 10u, 1u);
}

bool MegaCoop::Create(ppc::PPCState& state, GuestMemory& memory) noexcept
{
    std::uint32_t player = 0u, x = 0u, y = 0u, kind = 0u, chain = 0u;
    if (!CanCreate(memory, player)) {
        ready_steps_ = 0u;
        return false;
    }
    // Not in a row: who runs, jumps and is hit from the first moment on had to wait for
    // the second player until the first quiet half second.
    if (!Free(Action(memory, player)) || ++ready_steps_ < kReadySteps) return false;
    ready_steps_ = 0u;
    if (!memory.Load32(player + 0x60u, x) || !memory.Load32(player + 0x64u, y) ||
        !memory.Load32(player + 8u, kind) || !MakeRoom(memory, player))
        return false;
    character_ = static_cast<std::uint8_t>(kind >> 16u); // its pictures are loaded
    const std::uint8_t choice = partner_ != nullptr ? others_choice_ : choice_;
    if (choice < 4u && choice != character_ && Room(memory, at_->own_room) &&
        FindPictures(memory, PictureNumber(memory, choice, 0u), false))
        character_ = choice;
    // kind, character, player's number, look, x, y, facing right, no mirror
    const std::uint32_t stack = state.gpr[1] - kFrame, description = stack + 32u;
    if (!memory.Load32(state.gpr[1], chain) || !memory.Write32(stack, state.gpr[1]) ||
        !memory.Write32(description, (kind & 0xFF000000u) |
                                         static_cast<std::uint32_t>(character_) << 16u | 0x0100u) ||
        !memory.Write32(description + 4u, x) || !memory.Write32(description + 8u, y) ||
        !memory.Write32(description + 12u, 0x01000000u))
        return false;
    saved_ = state;
    state.gpr[1] = stack;
    state.gpr[3] = at_->stage;
    state.gpr[4] = (at_->second - at_->slots) / 16u;
    state.gpr[5] = description;
    state.lr = at_->input_end;
    state.pc = at_->create;
    call_ = Call::Slot;
    ++stats_.created;
    return true;
}

// Whoever dies, the game (0x80069154) marks the stage, waits until player 1 has been
// down for 30 steps and explodes the character. While player 1 lives, player 2 does not
// wait; then the same setup again, and player 2 is beside player 1.
bool MegaCoop::Return(ppc::PPCState& state, GuestMemory& memory) noexcept
{
    std::uint32_t player = 0u, object = 0u;
    if (starting_ || !memory.Load32(at_->slots, player) || !InMemory(player) ||
        !memory.Load32(at_->second, object) || !InMemory(object) ||
        Action(memory, object) != kDead) {
        down_steps_ = 0u;
        return false;
    }
    if (Down(memory, player)) return false;
    std::uint32_t word = 0u;
    if (memory.Load32(object + 0x10u, word))
        memory.Write8(at_->down_count, ((word >> 8u) & 0xFFu) == 1u ? 30u : 0u);
    if (++down_steps_ < kReturnSteps || !Free(Action(memory, player))) return false;
    down_steps_ = 0u;
    saved_ = state;
    if (!SetUp(state, memory)) return false;
    ++stats_.returned;
    return true;
}

// The slot has the object; now the game's own setup makes it a complete player, with
// that player's energies.
bool MegaCoop::SetUp(ppc::PPCState& state, GuestMemory& memory) noexcept
{
    std::uint32_t object = 0u;
    if (!memory.Load32(at_->second, object) || !InMemory(object)) return false;
    state.gpr[3] = object;
    state.gpr[4] = at_->second_table;
    if (at_->second_table != 0u) {
        // (object, table, player's number, character, 1 to beam in, 0)
        // With a table, the character is the one in there.
        memory.Write8(at_->second_table + 1u, character_);
        state.gpr[5] = 1u;
        state.gpr[6] = character_;
        state.gpr[7] = state.gpr[8] = 0u;
    } else {
        // (object, no table: a new one, character, 1 to beam in, 0)
        state.gpr[5] = character_;
        state.gpr[6] = state.gpr[7] = 0u;
    }
    Run(state, Call::Player, at_->set_up);
    return true;
}

// The game leaves a new character hidden, waiting for a stage script. These are the
// fields in which player 1, under control, differs from that. Only once the object's
// own start has run, in the step after: it sets them too.
void MegaCoop::StartPlaying(GuestMemory& memory, std::uint32_t object,
                            std::uint32_t player) noexcept
{
    std::uint32_t routine = 0u, word = 0u;
    if (!memory.Load32(object + 0x18u, routine) || routine != at_->playing) return;
    starting_ = false;
    if (memory.Load32(object + 8u, word)) memory.Write32(object + 8u, word | 0x00000100u);
    if (memory.Load32(object + 0x10u, word)) memory.Write32(object + 0x10u, word & 0xFF000000u);
    memory.Write32(object + at_->state_flags, at_->flags_playing);
    // The weapon's state, and the action once more, which the weapon goes by.
    memory.Write32(object + at_->weapon, 0x09000001u);
    memory.Write32(object + at_->weapon + 4u, 0x00000100u);
    if (memory.Load32(object + at_->weapon + 8u, word))
        memory.Write32(object + at_->weapon + 8u, word & 0x0000FFFFu);
    if (at_->second_table == 0u) {
        // The energies from before, or full ones; the weapons are those player 1 has.
        for (std::uint32_t i = 1u; kept_ && i < at_->table_bytes / 4u; ++i)
            memory.Write32(object + at_->object_table + i * 4u, energies_[i]);
    }
    // The weapons are those player 1 has; one that is new comes with full energy (Mega
    // Man 10 leaves player 2 without any in Time Attack).
    std::uint32_t had = 0u, owned = 0u;
    if (memory.Load32(object + at_->owned, had) && memory.Load32(player + at_->owned, owned)) {
        for (std::uint32_t w = 0u; at_->second_table != 0u && w < at_->weapons; ++w)
            if (((owned & ~had) >> w & 1u) != 0u)
                memory.Write16(object + at_->object_table + 2u + w * 2u, kFullEnergy);
        memory.Write32(object + at_->owned, owned);
    }
    // Beside player 1: place, and the places of the steps before.
    Copy32(memory, object + 0x60u, player + 0x60u);
    Copy32(memory, object + 0x64u, player + 0x64u);
    for (std::uint32_t at = at_->earlier; at < at_->earlier + 16u; at += 4u) Copy32(memory, object + at, player + at);
    // Palette and where the pictures are: the stage has loaded player 1's only.
    for (std::uint32_t at = 0x20u; at < 0x30u; at += 4u) Copy32(memory, object + at, player + at);
    // Somebody else than player 1: into the room of its own, which the game fills when
    // the pose is set and the number of the pictures is another one.
    std::uint32_t first = 0u;
    memory.Load32(player + 8u, first);
    own_room_ = ((first >> 16u) & 0xFFu) != character_;
    if (own_room_) {
        memory.Write16(object + 40u, static_cast<std::uint16_t>(at_->own_room));
        memory.Write16(object + 36u, 0xFFFFu);
        repose_[1] = true;
        // The game made player 2 in player 1's room first: that one's pictures and
        // colours are loaded again.
        memory.Write16(player + 36u, 0xFFFFu);
        memory.Write8(player + at_->suit, 0xFEu);
        repose_[0] = true;
    }
    memory.Write8(object + at_->suit, 0xFEu); // none yet: the game loads it, see LoadSuit
}

void MegaCoop::Accompany(GuestMemory& memory, std::uint32_t object,
                         std::uint32_t player) noexcept
{
    // The edges of the picture, which the game sets for player 1 (0x800403AC).
    for (std::uint32_t at = at_->edges; at < at_->edges + 16u; at += 4u) Copy32(memory, object + at, player + at);
    for (std::uint32_t at = 0u; at_->middle != 0u && at < 8u; at += 4u)
        Copy32(memory, object + at_->middle + at, player + at_->middle + at);
    // Its colours are so many lines after player 1's.
    std::uint32_t word = 0u;
    if (suit_line_ != 0u && memory.Load32(object + 0x2Cu, word) && (word >> 24u) != (own_room_ ? 0u : suit_line_))
        memory.Write32(object + 0x2Cu, (word & 0x00FFFFFFu) | (own_room_ ? 0u : std::uint32_t{suit_line_} << 24u));
    // Energies outlive the object, as player 1's do.
    for (std::uint32_t at = 0u; at < at_->table_bytes; at += 4u) {
        if (at_->second_table != 0u)
            Copy32(memory, at_->second_table + at, object + at_->object_table + at);
        else
            memory.Load32(object + at_->object_table + at, energies_[at / 4u]);
    }
    kept_ = true;

    KeepTogether(memory, object, player);
}

// The game changes areas when either player leaves by a ladder, and takes only that one
// along. So whoever is out of the picture for a while appears beside the other. Only the
// game's own memory counts here: two consoles must come to the same result.
void MegaCoop::KeepTogether(GuestMemory& memory, std::uint32_t object,
                            std::uint32_t player) noexcept
{
    const std::uint32_t who[2]{player, object};
    std::uint32_t x[2]{}, y[2]{}, left = 0u, top = 0u, word = 0u;
    if (!memory.Load32(at_->camera, left) || !memory.Load32(at_->camera + 4u, top)) return;
    bool out[2]{};
    for (std::uint32_t i = 0u; i < 2u; ++i) {
        if (!memory.Load32(who[i] + 0x60u, x[i]) || !memory.Load32(who[i] + 0x64u, y[i])) return;
        const std::int32_t h = static_cast<std::int32_t>(x[i] - left) / kPixel;
        const std::int32_t v = static_cast<std::int32_t>(y[i] - top) / kPixel;
        out[i] = h < -8 || h > 264 || v < 0 || v > 248; // the place is that of the feet
    }
    const std::uint32_t lost = out[0] ? 0u : 1u, other = lost ^ 1u;
    // The dead are the game's; and who is carried goes where the other goes.
    if (out[0] == out[1] || carrier_ != 0u || Down(memory, player) || Down(memory, object) || lost != lost_) {
        lost_ = lost;
        lost_steps_ = 0u;
        return;
    }
    const std::uint32_t action = Action(memory, who[other]);
    // A script that holds player 1 is not to be disturbed.
    if (lost == 0u && Action(memory, player) > kSliding && !Free(Action(memory, player))) return;
    // Where somebody stands is a good place; on a ladder or in the air only after a while.
    ++lost_steps_;
    if (!(Free(action) && lost_steps_ >= kLostSteps) && lost_steps_ < kLostLong) return;
    lost_steps_ = 0u;
    const std::uint32_t to = who[lost], from = who[other];
    Copy32(memory, to + 0x60u, from + 0x60u);
    Copy32(memory, to + 0x64u, from + 0x64u);
    for (std::uint32_t at = at_->earlier; at < at_->earlier + 16u; at += 4u) Copy32(memory, to + at, from + at);
    for (std::uint32_t at = 104u; at < 112u; at += 4u) memory.Write32(to + at, 0u); // at rest
    std::uint32_t climbing = 0u;
    if (memory.Load32(to + 0x10u, word) && memory.Load32(from + 0x10u, climbing))
        memory.Write32(to + 0x10u, action == kClimbing ? climbing : word & 0xFF000000u);
    ++(lost == 0u ? stats_.taken_along : stats_.fetched);
}

// 0x8003E830..0x8003E840 in Mega Man 10: is the stage marked? Then the script that ends it begins.
void MegaCoop::OnStageMark(ppc::PPCState& state, GuestMemory& memory) noexcept
{
    std::uint32_t mark = 0u, player = 0u, object = 0u;
    memory.Load32(at_->stage_flags, mark);
    if (enabled_ && (mark & 1u) != 0u && memory.Load32(at_->slots, player) && InMemory(player) &&
        memory.Load32(at_->second, object) && InMemory(object) &&
        Down(memory, object) && !Down(memory, player)) {
        mark &= ~std::uint32_t{1u}; // only player 2: the stage goes on
        memory.Write32(at_->stage_flags, mark);
    }
    state.gpr[8] = at_->mark_base;
    state.gpr[0] = mark & 1u;
    state.pc = (mark & 1u) != 0u ? at_->mark_kept : at_->mark_none;
}

namespace {
constexpr std::uint32_t kSceneStage = 0u, kSceneSelect = 2u, kSceneBoss = 4u;
constexpr std::uint32_t kModeOpening = 3u, kModeSetUp = 12u, kModeTitle = 5u, kModePlay = 6u, kModeMenus = 7u, kModeStory = 14u, kModeName = 15u;
constexpr std::uint32_t kEnterStage = 0x700u, kBackToSelect = 0x102u;
constexpr std::uint32_t kHandsOn = 180u, kLongMenus = 1500u; // readings
constexpr std::uint32_t kPlus = 0x10u, kConfirm = 0x100u, kDown = 1u;
}

bool MegaCoop::asks_name() const noexcept { return follows() && !at_select_ && menu_steps_ > kLongMenus; }

std::uint32_t MegaCoop::Steer(const GuestMemory& memory, std::uint32_t remote) noexcept
{
    at_select_ = false;
    std::uint32_t scene = 0u;
    if (!follows() || !memory.Load32(at_->scenes, scene)) return Allowed(remote);
    // A press lasts six readings, and the game gets time to answer it.
    const std::uint32_t turn = ++steered_ % 28u;
    const bool first = turn < 6u, second = turn >= 14u && turn < 20u;
    if (scene >> 24u == kSceneSelect) {
        at_select_ = true;
        menu_steps_ = 0u;
        std::uint8_t progress[512];
        if (partner_->TakeProgress(progress, sizeof progress) == 0u) return 0u;
        return first ? kDown : second ? kConfirm : 0u; // any stage: SetScene knows better
    }
    if (scene >> 24u == kSceneBoss || (scene >> 24u == kSceneStage && scene >> 8u != 0u)) {
        menu_steps_ = 0u;
        return Allowed(remote);
    }
    // The title and the menus: + or the first choice leads on everywhere. But a console on
    // which the game was never played asks for a name, and that is for the player to give:
    // the own buttons count here, and while they are used nothing else is pressed.
    ++menu_steps_;
    if (remote != 0u) hands_on_ = kHandsOn;
    if (hands_on_ != 0u) {
        --hands_on_;
        steered_ = 0u;
        return remote;
    }
    return first ? kPlus : second ? kConfirm : 0u;
}

void MegaCoop::SetScene(ppc::PPCState& state, GuestMemory& memory) noexcept
{
    auto& r = state.gpr;
    std::uint32_t next = r[4], scene = 0u;
    if (enabled_ && r[3] == at_->scenes) {
        memory.Load32(r[3], scene);
        if (follows() && scene >> 24u == kSceneSelect && (next & 0xFFu) != kSceneSelect) {
            // Whatever was chosen here: player 1's stage, with player 1's progress.
            next = !UnpackProgress(memory) ? kBackToSelect : entry_ != 0u ? entry_ : kEnterStage;
            entering_ = next == entry_;
        } else if (follows() && (next & 0xFFu) != kSceneStage && (next & 0xFFu) != kSceneSelect &&
                   (next & 0xFFu) != kSceneBoss) {
            next = kBackToSelect; // what follows a stage is for player 1 to see
        }
        // Time attack, endless attack and challenges are set up in scenes of their own on
        // the way to the stage. Player 2 goes the same way, and then has what player 1 had.
        const std::uint32_t part = next >> 8u & 0xFFu;
        if (follows()) {
            if (entering_ && next == kEnterStage) {
                entering_ = false;
                if (!UnpackProgress(memory)) next = kBackToSelect;
            }
        } else if ((next & 0xFFu) == kSceneSelect || next == 0u) {
            entry_ = 0u;
        } else if ((next & 0xFFu) == kSceneStage && part >= 2u && part <= 6u) {
            entry_ = next;
        }
        // Endless attack picks its rooms before the stage begins: from the same numbers.
        if (next == kEnterStage && partner_ != nullptr)
            for (int i = 0; i < 2; ++i) {
                if (follows()) memory.Write32(at_->seeds[i], entry_seeds_[i]);
                else memory.Load32(at_->seeds[i], entry_seeds_[i]);
            }
        if ((next & 0xFFu) != kSceneStage && partner_ != nullptr) partner_->LeaveStage();
        if (next == kEnterStage) respawn_ = false;
        else if (next == 0x800u) respawn_ = true;
    }
    // The function itself.
    r[0] = 0u;
    r[4] = next;
    r[5] = next >> 24u;
    r[6] = next >> 16u & 0xFFu;
    r[7] = next >> 8u & 0xFFu;
    memory.Write32(r[3], __builtin_bswap32(next));
    memory.Write32(r[3] + 4u, 0u);
    memory.Write32(r[3] + 8u, 0u);
    state.pc = state.lr & ~std::uint32_t{3u};
}

void MegaCoop::SetMode(ppc::PPCState& state, GuestMemory& memory) noexcept
{
    auto& r = state.gpr;
    const std::uint32_t mode = r[4] & 0xFFu;
    if (r[3] == at_->main && follows() && (mode == kModeMenus || (at_ == &kMm10 && (mode == kModeStory || mode == kModeName)))) {
        r[4] = kModePlay;
        // As the menus begin a new game: its first scene sets everything up and leads to
        // the stage select.
        memory.Write32(at_->scenes, 0u);
        memory.Write32(at_->scenes + 4u, 0u);
        memory.Write32(at_->scenes + 8u, 0u);
    }
    // Where the game has never been played it goes from its start to a first set-up, which
    // asks for a name and makes the save file, and from there to where it otherwise goes at
    // once. Player 2 needs neither: the set-up comes when they play alone, and until then
    // nothing is kept on the SD card (unsaved).
    std::uint32_t now = 0u;
    memory.Load32(at_->main + 4u, now);
    if (r[3] == at_->main && mode == kModeSetUp && follows() && now >> 24u == 0u) {
        r[4] = kModeOpening;
        unsaved_ = true;
    }
    if (r[3] == at_->main && enabled_ && partner_ != nullptr) {
        // A game has been left when a stage had begun, or from the stage select. The pages
        // for loading are part of the same mode, but nobody has played there yet; and the
        // prompts of the save file are not an end.
        const std::uint32_t to = r[4] & 0xFFu;
        std::uint32_t scene = 0u;
        memory.Load32(at_->scenes, scene);
        const bool choosing = now >> 24u == kModePlay && scene >> 24u == kSceneSelect;
        if ((in_play_ || choosing) && (to == kModeTitle || to == kModeMenus)) in_play_ = false, left_mode_ = true;
    }
    // The function itself.
    r[0] = 0u;
    r[5] = r[4] >> 24u;
    r[6] = r[4] >> 16u & 0xFFu;
    r[7] = r[4] >> 8u & 0xFFu;
    memory.Write32(r[3] + 4u, __builtin_bswap32(r[4]));
    memory.Write32(r[3] + 8u, 0u);
    state.pc = state.lr & ~std::uint32_t{3u};
}

// Endless attack and the like run inside the menus' own mode, which goes on when they end.
void MegaCoop::Watch(const GuestMemory& memory) noexcept
{
    std::uint32_t mode = 0u;
    if (!in_play_ || partner_ == nullptr || play_mode_ >> 24u != kModeMenus || !memory.Load32(at_->main + 4u, mode) ||
        mode == play_mode_)
        return;
    in_play_ = false;
    left_mode_ = true;
}

// What a stage starts from, as it goes from player 1's console to player 2's.
std::uint32_t MegaCoop::PackProgress(const GuestMemory& memory, std::uint8_t (&bytes)[512]) const noexcept
{
    const std::uint32_t size = at_->progress_end - at_->progress;
    for (std::uint32_t i = 0u; i < size; ++i)
        if (!memory.Read8(at_->scenes + at_->progress + i, bytes[i])) return 0u;
    bytes[size] = 0u;
    if (at_->difficulty != 0u && !memory.Read8(at_->difficulty, bytes[size])) return 0u;
    for (std::uint32_t i = 0u; i < 4u; ++i) {
        bytes[size + 1u + i] = static_cast<std::uint8_t>(entry_ >> 8u * i);
        bytes[size + 5u + i] = static_cast<std::uint8_t>(entry_seeds_[0] >> 8u * i);
        bytes[size + 9u + i] = static_cast<std::uint8_t>(entry_seeds_[1] >> 8u * i);
    }
    return size + 13u;
}

bool MegaCoop::UnpackProgress(GuestMemory& memory) noexcept
{
    std::uint8_t bytes[512];
    const std::uint32_t size = at_->progress_end - at_->progress;
    if (partner_->TakeProgress(bytes, sizeof bytes) != size + 13u) return false;
    for (std::uint32_t i = 0u; i < size; ++i) memory.Write8(at_->scenes + at_->progress + i, bytes[i]);
    if (at_->difficulty != 0u) memory.Write8(at_->difficulty, bytes[size]);
    const auto word = [&](std::uint32_t at) {
        std::uint32_t value = 0u;
        for (std::uint32_t i = 0u; i < 4u; ++i) value |= static_cast<std::uint32_t>(bytes[size + at + i]) << 8u * i;
        return value;
    };
    entry_ = word(1u);
    entry_seeds_[0] = word(5u);
    entry_seeds_[1] = word(9u);
    return true;
}

// With a partner: this step's buttons of both players, the same on both consoles.
bool MegaCoop::Agree(GuestMemory& memory) noexcept
{
    std::uint32_t player = 0u, routine = 0u;
    if (!memory.Load32(at_->slots, player) || !InMemory(player) ||
        !memory.Load32(player + 0x18u, routine))
        return true;
    if (routine != at_->begin) {
        begun_ = false;
    } else if (!begun_) {
        std::uint32_t seeds[2]{};
        std::uint32_t stage = 0u;
        memory.Load32(at_->stage_id, stage);
        if (at_ == &kMm10) stage = (stage >> 16u | stage << 16u) & ~std::uint32_t{0x80u}; // a mark while it begins
        for (int i = 0; i < 2; ++i) memory.Load32(at_->seeds[i], seeds[i]);
        std::uint32_t kind = 0u;
        memory.Load32(player + 8u, kind);
        // Never 0, which means unknown: the character of player 1 above the stage.
        // Whoever plays on alone starts at a later place after a death: nobody can join there.
        if (respawn_ && !partner_->playing()) {
            begun_ = true;
            return true;
        }
        if (partner_->own_player() == 0u && !waiting_) {
            std::uint8_t progress[512];
            if (const std::uint32_t size = PackProgress(memory, progress); size != 0u)
                partner_->GiveProgress(progress, size);
        }
        const std::uint32_t game = ((kind >> 16u) & 0x7Fu) << 24u | 0x80000000u | (stage & 0xFFFFFFu);
        if (!partner_->BeginStage(game, seeds)) return false;
        in_play_ = true;
        memory.Load32(at_->main + 4u, play_mode_);
        for (int i = 0; i < 2; ++i) memory.Write32(at_->seeds[i], seeds[i]);
        begun_ = true;
        told_ = known_ = false;
    }
    if (!partner_->playing()) return true;
    std::uint32_t check = 0u;
    const auto add = [&](std::uint32_t address) {
        std::uint32_t word = 0u;
        memory.Load32(address, word);
        check = (check ^ word) * 16777619u;
    };
    for (std::uint32_t i = 0u; i < 2u; ++i) {
        std::uint32_t object = 0u;
        add(at_->seeds[i]);
        if (memory.Load32((i == 0u ? at_->slots : at_->second), object) && InMemory(object))
            for (const std::uint32_t at : {0x10u, 0x60u, 0x64u, 0xB8u}) add(object + at);
    }
    // The six buttons, and above them a weapon chosen on the touch screen. It is said
    // until it comes back as said by this console, and counts once.
    const std::uint32_t own = partner_->own_player() & 1u;
    if (wanted_[0] == 0u) wanted_[0] = wanted_[1];
    wanted_[1] = 0u;
    carry_wanted_[0] = carry_wanted_[0] || carry_wanted_[1];
    carry_wanted_[1] = false;
    // Player 2 says first who that is, 16 and more, which are no weapons.
    std::uint32_t mark = own == 1u && !told_ ? 16u + choice_
                         : wanted_[0] == 0u && carry_wanted_[0] ? kSayCarry : wanted_[0];
    // The same once more counts only after a moment without: until then it would look as
    // if it was still the first, and would be said forever.
    if (mark == said_[own] && (mark < 16u || mark == kSayCarry)) mark = 0u;
    const std::uint32_t say = GameButtons(own_) | mark << 8u;
    if (!partner_->Step(static_cast<std::uint16_t>(say), check, both_)) return false;
    for (std::uint32_t i = 0u; i < 2u; ++i) {
        const std::uint8_t said = static_cast<std::uint8_t>((both_[i] >> 8u) & 0x1Fu);
        if (said == kSayCarry) {
            if (said != said_[i]) {
                carry_asked_[i] = kCarrySteps;
                if (i == own) carry_wanted_[0] = false;
            }
        } else if (said >= 16u) {
            if (i == 1u) {
                others_choice_ = static_cast<std::uint8_t>(said - 16u);
                known_ = told_ = true;
            }
        } else if (said != 0u && said != said_[i]) {
            due_[i] = said;
            wanted_steps_[i] = 0u;
            if (i == own && said == wanted_[0]) wanted_[0] = 0u;
        }
        said_[i] = said;
        both_[i] &= 0x3Fu;
    }
    return true;
}

void MegaCoop::OnInputEnd(ppc::PPCState& state, GuestMemory& memory) noexcept
{
    if (enabled_ && partner_ != nullptr && call_ == Call::None && !agreed_) {
        if (waiting_) state.lr = waiting_lr_;
        waiting_ = !Agree(memory);
        if (waiting_) {
            // The same step once more, through an empty function: a hook has to go
            // somewhere, and sound and picture are served between the blocks.
            waiting_lr_ = state.lr;
            state.lr = at_->input_end;
            state.pc = at_->empty;
            return;
        }
        agreed_ = true;
    }
    if (call_ == Call::Slot && SetUp(state, memory)) return;
    if (call_ == Call::Player) starting_ = true;
    if (call_ != Call::None) {
        // Back from the game's functions: everything as it was before them.
        saved_.memory_fault = state.memory_fault;
        saved_.timebase = state.timebase;
        state = saved_;
        call_ = Call::None;
    } else if ((enabled_ && (Create(state, memory) || Return(state, memory) ||
                             Repose(state, memory))) ||
               ChangeWeapon(state, memory)) {
        return;
    }
    LookAtArms(memory);
    LookAtPlaces(memory);

    agreed_ = false;
    std::uint16_t held = 0u, before = 0u;
    const std::uint32_t work = at_->stage;
    if (enabled_ && partner_ != nullptr && partner_->playing()) {
        // Player 1 may be the other console. As in 0x800402CC, a script comes first.
        std::uint16_t script = 0u;
        memory.Load16(work + at_->script, script);
        std::uint32_t word = both_[0];
        if (script == 0xFFFFu) word = 0xFFFFu;
        else if (script != 0u)
            word = (word & 0x60u) | (script == 0xFFFEu ? 0x8000u : std::uint32_t{script});
        memory.Write16(work + at_->held, static_cast<std::uint16_t>(word));
        memory.Write32(at_->pads[0] + at_->pad_held, both_[0]);
        memory.Write32(at_->pads[0] + at_->pad_pressed, both_[0] & ~std::uint32_t{first_before_});
        first_before_ = both_[0];
    }

    // What the replaced instructions do: player 1's new presses.
    if (memory.Load16(work + at_->held, held) && memory.Load16(work + at_->before, before))
        memory.Write16(work + at_->pressed, static_cast<std::uint16_t>(held & ~before));
    state.gpr[4] = held;
    if (at_ == &kMm9) {
        std::uint32_t word = 0u;
        memory.Load32(work + 244u, word);
        state.gpr[3] = before;
        state.gpr[0] = (word >> 16u) & 0x80u; // a stage script is running
        state.pc = state.gpr[0] != 0u ? 0x8008136Cu : 0x80081378u;
    } else {
        state.gpr[0] = static_cast<std::uint32_t>(held & ~before);
        state.pc = state.lr & ~std::uint32_t{3u};
    }
    if (!enabled_) return;

    std::uint32_t object = 0u, player = 0u;
    const bool present = memory.Load32(at_->second, object) && InMemory(object);
    if (present_ && !present) ++stats_.lost;
    if (!present) suit_line_ = 0u;
    if (!present) {
        LetGo();
        flying_ = 0u;
        posed_[0] = posed_[1] = false;
    }
    present_ = present;
    for (std::uint32_t i = 0u; i < 2u; ++i) {
        std::uint32_t whose = 0u;
        std::uint16_t health = 0u;
        if (memory.Load32((i == 0u ? at_->slots : at_->second), whose) && InMemory(whose))
            memory.Load16(whose + 184u, health);
        stats_.health[i] = static_cast<std::uint8_t>(health);
    }
    if (!present || !memory.Load32(at_->slots, player) || !InMemory(player) ||
        !memory.Load16(work + at_->held + 2u, before))
        return;
    if (starting_) StartPlaying(memory, object, player);
    else Accompany(memory, object, player);
    ++stats_.steps;
    // A partner who has left stands still.
    held = partner_ == nullptr ? GameButtons(remote_) : partner_->playing() ? both_[1]
                                                                           : std::uint16_t{0u};
    std::uint16_t first = 0u, first_before = 0u;
    if (!starting_ && memory.Load16(work + at_->held, first) && memory.Load16(work + at_->before, first_before)) {
        std::uint16_t both[2]{first, held};
        const std::uint32_t objects[2]{player, object};
        Lift(memory, objects, both);
        held = both[1];
        if (both[0] != first) {
            const auto fresh = static_cast<std::uint16_t>(both[0] & ~first_before);
            const std::uint32_t taken = first & ~std::uint32_t{both[0]};
            memory.Write16(work + at_->held, both[0]);
            memory.Write16(work + at_->pressed, fresh);
            state.gpr[4] = both[0];
            if (at_ == &kMm10) state.gpr[0] = fresh;
            for (const std::uint32_t at : {at_->pad_held, at_->pad_pressed}) {
                std::uint32_t pad = 0u;
                if (memory.Load32(at_->pads[0] + at, pad)) memory.Write32(at_->pads[0] + at, pad & ~taken);
            }
        }
    }
    memory.Write16(work + at_->before + 2u, before);
    memory.Write16(work + at_->held + 2u, held);
    memory.Write16(work + at_->pressed + 2u, static_cast<std::uint16_t>(held & ~before));
    // The shot button is also looked up in the player's own controller.
    memory.Write32(at_->pads[1] + at_->pad_held, held);
    memory.Write32(at_->pads[1] + at_->pad_pressed, static_cast<std::uint32_t>(held & ~before));
}

} // namespace double_rock::runtime
