#pragma once

#include "double_rock/armv6k_codegen.hpp"
#include "double_rock/guest_memory.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace double_rock::runtime {

// The other player when that one has a console too. Every call may say "not yet"
// (false); the game then stands still at that step and asks again.
class CoopPartner {
public:
    virtual ~CoopPartner() = default;
    // The first step of a stage; `seeds` become equal on both sides.
    virtual bool BeginStage(std::uint32_t stage, std::uint32_t (&seeds)[2]) noexcept = 0;
    // Our buttons in, those of player 1 and 2 out. `check` must be equal on both.
    virtual bool Step(std::uint16_t own, std::uint32_t check, std::uint16_t (&both)[2]) noexcept = 0;
    virtual bool playing() const noexcept = 0;
    virtual std::uint32_t own_player() const noexcept { return 0u; } // which one this console is
    // Player 1's console gives its place in the game, before BeginStage; player 2's takes
    // it, once player 1 waits in a stage. 0: not yet.
    virtual void GiveProgress(const std::uint8_t*, std::size_t) noexcept {}
    virtual std::size_t TakeProgress(std::uint8_t*, std::size_t) noexcept { return 0u; }
    virtual void LeaveStage() noexcept {} // the stage is over, for both
    virtual bool linked() const noexcept { return true; }
};

// Two players in Mega Man 9 and 10, on what the Wii games still have of its unfinished
// two-player mode: numbered character slots, buttons and weapon energy per player. The
// player's own routine serves both; what is missing in the game is somebody to
// create player 2 and to fill in that player's buttons. Both happen at the end of the
// game's own input function, which runs once per step: a press is never lost, and two
// consoles given the same buttons do the same in the same step.
class MegaCoop {
public:
    struct Stats {
        std::uint32_t created{}, lost{}; // times player 2 appeared, and went
        std::uint32_t steps{};           // game steps with both players present
        std::uint32_t fetched{};         // times player 2 was brought back to player 1
        std::uint32_t taken_along{};     // and player 1 to player 2
        std::uint32_t returned{};        // times player 2 came back after a death
        std::uint32_t lifted{}, thrown{};
        std::uint8_t health[2]{};
    };
    void Enable(bool on) noexcept;
    bool enabled() const noexcept { return enabled_; }
    bool present() const noexcept { return present_; }
    const Stats& stats() const noexcept { return stats_; }
    // The controllers at this console, in the form of WiiRemoteButtons(). With a partner
    // only the first one counts, for whichever player this console is.
    void SetButtons(std::uint32_t first, std::uint32_t second) noexcept
    {
        own_ = first;
        remote_ = second;
    }
    void SetPartner(CoopPartner* partner) noexcept { partner_ = partner; }
    // With a partner, menus opened on one console only would part the games.
    std::uint32_t Allowed(std::uint32_t remote) const noexcept
    {
        return enabled_ && partner_ != nullptr && partner_->playing() ? remote & 0x030Fu : remote;
    }

    // Player 2 with a console of their own does not go through the menus: the console goes
    // to the stage select by itself, waits there for player 1's stage, and enters it with
    // player 1's progress. What the game is to see of the buttons, once per reading.
    bool follows() const noexcept
    {
        return enabled_ && partner_ != nullptr && partner_->own_player() == 1u && partner_->linked();
    }
    std::uint32_t Steer(const GuestMemory& memory, std::uint32_t remote) noexcept;
    bool at_select() const noexcept { return at_select_; } // following, and waiting there
    bool asks_name() const noexcept; // following, but the menus want the player
    // The game's function that sets what comes next: (scenes, number).
    void SetScene(ppc::PPCState& state, GuestMemory& memory) noexcept;

    // The carry button of the touch screen: lifts the partner who stands beside this
    // player, or puts them down. The only way to lift; shoot throws.
    void PressCarry(std::uint32_t player) noexcept { carry_wanted_[player & 1u] = true; }
    enum class Carry : std::uint8_t { None, TooFar, Ready, Holds, Held };
    Carry carry(std::uint32_t player) const noexcept
    {
        if (!enabled_ || !carry_there_) return Carry::None;
        if (carrier_ != 0u) return carrier_ == (player & 1u) + 1u ? Carry::Holds : Carry::Held;
        return carry_near_ ? Carry::Ready : Carry::TooFar;
    }

    // Who player 2 is; for a console of its own, who this player wants to be there. The
    // game's numbers; kLikeFirst: the same as player 1. When the pictures of that one are
    // not there (downloaded characters), player 2 is like player 1.
    static constexpr std::uint8_t kLikeFirst = 7u;
    void ChooseCharacter(std::uint8_t character) noexcept { choice_ = character < 4u ? character : kLikeFirst; }

    // Entered instead of the last part of the game's input function (0x800402CC),
    // which this also does. Player 1's buttons are untouched.
    // For the touch screen: what the players carry, as of the last game step, and a
    // weapon chosen there. The game's own function changes it, in the next step in
    // which the player moves freely; with a partner both consoles do so in the same one.
    static constexpr std::uint32_t kWeapons = 15u;
    static constexpr std::uint16_t kFullEnergy = 28u * 256u;
    struct Arms {
        bool there{};              // a player is in a stage
        std::uint8_t selected{}, lives{}, character{}, health{};
        std::uint8_t count{};      // of the game's weapons
        std::uint32_t owned{};     // a bit each
        std::uint16_t energy[kWeapons]{};
    };
    // Where player 2 stands in the picture of 256x224, while it can be seen: for the
    // mark above its head, as both players look the same. Read by another thread.
    struct Place { bool seen{}; std::int16_t x{}, y{}; };
    Place second_place() const noexcept
    {
        const std::uint32_t v = place_.load(std::memory_order_relaxed);
        return {(v >> 31u) != 0u, static_cast<std::int16_t>(v & 0x3FFu), static_cast<std::int16_t>(v >> 10u & 0x3FFu)};
    }
    // Player 2's bars, 0 to 28; energy is -1 with the buster, which needs none.
    struct Bars { bool shown{}; std::int32_t health{}, energy{-1}; };
    Bars second_bars() const noexcept
    {
        const std::uint32_t v = bars_.load(std::memory_order_relaxed);
        return {(v >> 31u) != 0u, static_cast<std::int32_t>(v & 0xFFu),
                (v >> 16u & 1u) != 0u ? static_cast<std::int32_t>(v >> 8u & 0xFFu) : -1};
    }
    const Arms& arms(std::uint32_t player) const noexcept { return arms_[player & 1u]; }
    void SelectWeapon(std::uint32_t player, std::uint32_t weapon) noexcept
    {
        wanted_[player & 1u] = static_cast<std::uint8_t>(weapon + 1u);
        wanted_steps_[player & 1u] = 0u;
    }

    // The game's function that puts a suit's colours where the player's pictures look
    // for them. Both players shared that place; player 2 now has the second of the two
    // the game keeps for a player and never fills. Everything else as in the original.
    void LoadSuit(ppc::PPCState& state, GuestMemory& memory) noexcept;
    static constexpr std::uint32_t kLoadSuit9 = 0x800ABA48u, kLoadSuit10 = 0x80064CC0u;
    static constexpr std::uint32_t kLoadSuitWords9[4] = {0x9421FFF0u, 0x7C0802A6u, 0x3CA08038u, 0x90010014u};
    static constexpr std::uint32_t kLoadSuitWords10[4] = {0x9421FFF0u, 0x7C0802A6u, 0x3CC08059u, 0x90010014u};

    // The pictures of shots: Mega Man 9 has room for one weapon at a time, whichever was
    // set up last. Player 2's shots get a room and colours of their own, which the game
    // makes itself: when it makes the one for player 1, it is sent through once more.
    void MakeRoom(ppc::PPCState& state, GuestMemory& memory) noexcept;
    // Two short functions of the game: whose pictures and whose colours an object has.
    void ChoosePictures(ppc::PPCState& state, GuestMemory& memory) noexcept;
    void ChooseColors(ppc::PPCState& state, GuestMemory& memory) noexcept;
    struct Entry { std::uint32_t at, words[4]; };
    static constexpr Entry kMakeRoom9{0x800AA050u, {0x7D233A14u, 0x88090C10u, 0x280000FFu, 0x41820014u}},
                           kMakeRoom10{0x80064564u, {0x7D233A14u, 0x88090C10u, 0x280000FFu, 0x41820014u}},
                           kPictures9{0x800E9810u, {0x8803000Bu, 0xB0830028u, 0x60000004u, 0x9803000Bu}},
                           kPictures10{0x800941D8u, {0x8803000Bu, 0xB0830028u, 0x60000004u, 0x9803000Bu}},
                           kColors9{0x800E9A84u, {0x88A3000Cu, 0x5480C63Eu, 0x9883000Du, 0x60A40001u}},
                           kColors10{0x8009444Cu, {0x88A3000Cu, 0x5480C63Eu, 0x9883000Du, 0x60A40001u}};

    // Up and the shot button beside the other player lift that one, as the unfinished
    // game's pictures show: the shot button throws, with down it sets down, and who is
    // carried may shoot, or jump off. This is the game's function that sets a player's
    // pose; while carrying, the poses with raised arms take the place of the usual ones.
    void SetPose(ppc::PPCState& state, GuestMemory& memory) noexcept;
    static constexpr Entry kSetPose9{0x800B9F74u, {0x9421FFE0u, 0x7C0802A6u, 0x5485473Fu, 0x90010024u}},
                           kSetPose10{0x80079218u, {0x9421FFE0u, 0x7C0802A6u, 0x5485473Fu, 0x90010024u}};
    static constexpr Entry kSetScene9{0x8008C07Cu, {0x38000000u, 0x5487C63Eu, 0x5486863Eu, 0x5485463Eu}},
                           kSetScene10{0x8004C440u, {0x38000000u, 0x5487C63Eu, 0x5486863Eu, 0x5485463Eu}};
    // The function that changes what the whole game does: start, title, menus, play. The
    // title leads to the menus, where a new save asks for a name; a console that follows goes
    // from the title to playing instead, as the menus do it, and to the stage select there.
    // Nothing is written to its save.
    void SetMode(ppc::PPCState& state, GuestMemory& memory) noexcept;
    void Watch(const GuestMemory& memory) noexcept; // once per reading of the buttons
    // With a partner: this console has gone from playing back to the title or the menus.
    bool left_mode() const noexcept { return left_mode_; }
    // Player 2 plays without the first set-up of the game: there is no save to write to.
    bool unsaved() const noexcept { return unsaved_; }
    void ForgetLeaving() noexcept { left_mode_ = in_play_ = false; }
    // The game's memory is gone, and with it everything seen in it.
    void Restarted() noexcept
    {
        ForgetLeaving();
        unsaved_ = entering_ = false;
        entry_ = 0u;
        arms_[0] = arms_[1] = Arms{};
        place_.store(0u, std::memory_order_relaxed);
        bars_.store(0u, std::memory_order_relaxed);
    }
    static constexpr Entry kSetMode9{0x800316C8u, {0x5487C63Eu, 0x5486863Eu, 0x5485463Eu, 0x38000000u}},
                           kSetMode10{0x8002B4E4u, {0x5487C63Eu, 0x5486863Eu, 0x5485463Eu, 0x38000000u}};
    // The poses are put into the game files when building (tools/make_carry_poses.py).
    void HaveCarryPoses(bool have) noexcept { carry_poses_ = have; }
    std::uint32_t carrier() const noexcept { return carrier_; } // 0: nobody, 1, 2

    static constexpr std::uint32_t kInputEnd10 = 0x80040394u, kInputEnd9 = 0x8008134Cu;
    void OnInputEnd(ppc::PPCState& state, GuestMemory& memory) noexcept;

    // Entered where the game asks whether the stage has been lost.
    static constexpr std::uint32_t kStageMark10 = 0x8003E830u, kStageMark9 = 0x8007DD30u;
    void SetGame(bool mm9) noexcept;
    void OnStageMark(ppc::PPCState& state, GuestMemory& memory) noexcept;

    static std::uint16_t GameButtons(std::uint32_t remote) noexcept;

private:
    enum class Call : std::uint8_t { None, Slot, Player, Weapon, Pose };
    void Lift(GuestMemory& memory, const std::uint32_t (&object)[2], std::uint16_t (&held)[2]) noexcept;
    bool Repose(ppc::PPCState& state, GuestMemory& memory) noexcept;
    void LetGo() noexcept;
    bool Agree(GuestMemory& memory) noexcept;
    std::uint32_t PackProgress(const GuestMemory& memory, std::uint8_t (&bytes)[512]) const noexcept;
    bool UnpackProgress(GuestMemory& memory) noexcept;
    void Run(ppc::PPCState& state, Call call, std::uint32_t function) noexcept;
    bool ChangeWeapon(ppc::PPCState& state, GuestMemory& memory) noexcept;
    void LookAtPlaces(const GuestMemory& memory) noexcept;
    void LookAtArms(const GuestMemory& memory) noexcept;
    struct Layout; // where each game keeps what is used here
    static const Layout kMm9, kMm10;
    const Layout* at_{&kMm10};
    std::uint32_t energies_[15]{};
    bool kept_{};
    bool Free(std::uint32_t action) const noexcept;
    void KeepTogether(GuestMemory& memory, std::uint32_t object, std::uint32_t player) noexcept;
    bool MakeRoom(GuestMemory& memory, std::uint32_t player) const noexcept;
    bool CanCreate(const GuestMemory& memory, std::uint32_t& player) const noexcept;
    bool Create(ppc::PPCState& state, GuestMemory& memory) noexcept;
    bool Return(ppc::PPCState& state, GuestMemory& memory) noexcept;
    bool SetUp(ppc::PPCState& state, GuestMemory& memory) noexcept;
    void StartPlaying(GuestMemory& memory, std::uint32_t object, std::uint32_t player) noexcept;
    void Accompany(GuestMemory& memory, std::uint32_t object, std::uint32_t player) noexcept;
    bool carry_poses_{};
    std::uint8_t carrier_{}, flying_{};  // player + 1
    std::uint8_t throwing_[2]{};         // steps the pose of throwing still lasts
    bool repose_[2]{}, posed_[2]{};
    std::uint32_t asked_[2]{};           // the pose the game set last
    std::uint16_t buttons_[2]{}, mute_[2]{}; // before; not for the game until let go
    std::int32_t carried_from_[2]{};     // where the carrier was
    std::uint32_t flight_{};             // the direction thrown
    CoopPartner* partner_{};
    std::uint32_t steered_{}, hands_on_{}, menu_steps_{};
    bool left_mode_{}, in_play_{}, unsaved_{};
    std::uint32_t play_mode_{}, entry_{}; // entry_: the scene that set up the mode; 0: the main game
    std::uint32_t entry_seeds_[2]{};
    bool entering_{};
    bool at_select_{}, respawn_{}; // the stage begins again after a death
    bool FindPictures(GuestMemory& memory, std::uint32_t number, bool put) const noexcept;
    std::uint32_t PictureNumber(const GuestMemory& memory, std::uint32_t character, std::uint32_t pose) const noexcept;
    bool Room(const GuestMemory& memory, std::uint32_t number) const noexcept;
    std::uint8_t choice_{kLikeFirst}, others_choice_{kLikeFirst};
    bool told_{}, known_{}, own_room_{}; // the choice; player 2's pictures are in an own room
    bool OfSecond(const GuestMemory& memory, std::uint32_t object) const noexcept;
    std::uint8_t suit_line_{};      // player 2's colours: so many lines after player 1's
    std::uint32_t room_asked_[7]{}; // what the game asked for, while player 2's is made
    bool room_twice_{};
    std::uint8_t rooms_left_{};
    std::atomic<std::uint32_t> place_{}, bars_{};
    Arms arms_[2]{};
    // Weapon + 1: asked for here; what the last common step said; to be done.
    bool carry_wanted_[2]{}, carry_there_{}, carry_near_{};
    std::uint8_t carry_asked_[2]{}; // steps left in which it still counts
    std::uint8_t wanted_[2]{}, said_[2]{}, due_[2]{};
    std::uint16_t wanted_steps_[2]{};
    bool agreed_{}, begun_{}, waiting_{};
    std::uint32_t waiting_lr_{};
    std::uint16_t both_[2]{}, first_before_{};
    std::uint32_t own_{};
    bool enabled_{}, present_{}, starting_{};
    Call call_{Call::None};
    std::uint8_t character_{};
    std::uint32_t remote_{}, ready_steps_{}, down_steps_{};
    ppc::PPCState saved_{};
    std::uint32_t lost_{}, lost_steps_{}; // who is out of the picture, and for how long
    Stats stats_{};
};

} // namespace double_rock::runtime
