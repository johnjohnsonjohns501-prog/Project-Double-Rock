#include <algorithm>
#include <atomic>
#include <3ds.h>
#include <malloc.h>
#include <3ds/services/irrst.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <sys/stat.h>
#include <stdint.h>
#include <vector>

// MM9-LAUNCH-01: connect the verified MM9 runtime to the application loop.

#include "bottom_screen.hpp"
#include "weapon_icons.hpp"
#include "pages.hpp"
#include "aot_image_api.hpp"
#include "gx_pass_c3d.hpp"
#include "game_code_loader.hpp"
#include "double_rock/native_runtime.hpp"
#include "double_rock/cnt_content_store.hpp"
#include "double_rock/u8_archive.hpp"
#include "double_rock/ndsp_pcm_output.hpp"
#include "double_rock/gx_efb.hpp"
#include "double_rock/gx_display.hpp"
#include "double_rock/new3ds_executable_arena.hpp"
#include "double_rock/new3ds_input.hpp"
#if DR_COOP
#include "coop_mode.hpp"
#endif

// The product has exactly two configurations. Each selection always means
// the base game together with its matching DLC package.

// DR-152: libctru's default main-thread stack is 32 KB, with nothing mapped
// below it. The C library, file and font code need part of that as well.
extern "C" { u32 __stacksize__ = 256u * 1024u; }
// Version 3.0: libctru gives 32 MB to the linear heap (memory the hardware can
// read) unless told otherwise. MM10 then ran out of ordinary memory seconds
// after it started. Only screens, sound and drawing buffers need linear memory.
extern "C" { u32 __ctru_linear_heap_size = 11u * 1024u * 1024u; }

// DR-152: each game is its own application with only its own translated code
// and files (the Makefile sets DR_GAME): both together do not leave enough
// memory. The runtime below is shared.
//
// Community release (DR_EXTERNAL_GAME): the application contains nothing taken
// from a game. The user's own files, prepared on a PC by tools/prepare_game.py,
// are read from the SD card.
#ifndef DR_EXTERNAL_GAME
#define DR_EXTERNAL_GAME 0
#endif
#if DR_EXTERNAL_GAME
#define DR_FILES "sdmc:/3ds/double-rock"
#else
#define DR_FILES "romfs:"
#endif
// make COOP=1: the same application with the two-player modes. DR_COOP is 0 elsewhere.
#ifndef DR_COOP
#define DR_COOP 0
#endif
#if DR_COOP
#define DR_VERSION "V1"
#else
#define DR_VERSION "V9.1"
#endif
#if DR_GAME == 9
#define DR_NAME "MM9"
#define DR_FOLDER "mm9"
static const char kGameTitle[] = "MEGA MAN 9";
static const char kDolPath[] = DR_FILES "/games/mm9/game.dol";
static const char kBaseDir[] = DR_FILES "/games/mm9";
static const char kBaseTmd[] = DR_FILES "/games/mm9/0001000157523945.tmd";
static const char kSaveFile[] = "sdmc:/3ds/double-rock/mm9.sav";
static const char kDlcDir[] = DR_FILES "/dlc/mm9";
static const char kDlcTmd[] = DR_FILES "/dlc/mm9/0001000577523945.tmd";
static constexpr uint64_t kBaseTitle = 0x0001000157523945ull;
static constexpr uint64_t kDlcTitle = 0x0001000577523945ull;
static constexpr auto kTitleProfile = double_rock::runtime::NativeTitleProfile::Mm9Wr9e;
#if DR_EXTERNAL_GAME
static const char kGameCode[] = DR_FILES "/games/mm9/game.drcode";
#else
static const double_rock::generated::AotImage& GameAotImage()
{
    return double_rock::generated::Mm9AotImage();
}
#endif
#elif DR_GAME == 10
#define DR_NAME "MM10"
#define DR_FOLDER "mm10"
static const char kGameTitle[] = "MEGA MAN 10";
static const char kDolPath[] = DR_FILES "/games/mm10/game.dol";
static const char kBaseDir[] = DR_FILES "/games/mm10";
static const char kBaseTmd[] = DR_FILES "/games/mm10/0001000157525845.tmd";
static const char kSaveFile[] = "sdmc:/3ds/double-rock/mm10.sav";
static const char kDlcDir[] = DR_FILES "/dlc/mm10";
static const char kDlcTmd[] = DR_FILES "/dlc/mm10/0001000577525845.tmd";
static constexpr uint64_t kBaseTitle = 0x0001000157525845ull;
static constexpr uint64_t kDlcTitle = 0x0001000577525845ull;
static constexpr auto kTitleProfile = double_rock::runtime::NativeTitleProfile::Mm10Wrxe;
#if DR_EXTERNAL_GAME
static const char kGameCode[] = DR_FILES "/games/mm10/game.drcode";
#else
static const double_rock::generated::AotImage& GameAotImage()
{
    return double_rock::generated::Mm10AotImage();
}
#endif
#else
#error "DR_GAME must be 9 or 10"
#endif

#if DR_COOP
// The translated code with the entries that co-op needs. Without it: one player.
static const char kCoopCode[] = DR_FILES "/games/" DR_FOLDER "/coop.drcode";
// The two-player modes have a save of their own, made from the regular one.
static const char kCoopSave[] = "sdmc:/3ds/double-rock/" DR_FOLDER "-coop.sav";
static double_rock::app::CoopMode coopMode;
static bool coopReady = !DR_EXTERNAL_GAME; // built in, or found on the SD card
#endif
static bool notice = false;
static bool filesReady = false; // the place DR_FILES names is there

static double_rock::runtime::NativeRuntimeSession mm9BaseSession;
static double_rock::cnt::ContentStore mm9ContentStore;
static double_rock::cnt::ContentStore dlcContentStore; // optional
static std::string dlcMessage = "NOT CHECKED";
static bool mm9ContentMounted = false;
static uint64_t mm9GuestBlocksExecuted = 0;
static constexpr uint64_t kArm11SystemTickHz = SYSCLOCK_ARM11;
static uint64_t mm9GuestHooksExecuted = 0;
static std::string mm9GuestRunMessage = "Guest execution has not started.";
static double_rock::audio::NdspPcmOutput ndspAudioOutput;
static bool audioOutputReady = false;
static bool cstickInputReady = false;


// Sample libctru's New 3DS devices and publish one GameCube PAD snapshot on
// Wii SI channel 0. The pure mapping logic lives in new3ds_input.hpp so it can
// be host-tested independently of the 3DS services.
static void updateMm9ControllerInput(uint32_t held)
{
    using double_rock::runtime::MapNew3dsInputToWiiPad;
    using double_rock::runtime::New3dsInputSample;

    New3dsInputSample sample{};
    sample.a = (held & KEY_A) != 0u;
    sample.b = (held & KEY_B) != 0u;
    sample.x = (held & KEY_X) != 0u;
    sample.y = (held & KEY_Y) != 0u;
    sample.start = (held & KEY_START) != 0u;
    sample.dpad_left = (held & KEY_DLEFT) != 0u;
    sample.dpad_right = (held & KEY_DRIGHT) != 0u;
    sample.dpad_down = (held & KEY_DDOWN) != 0u;
    sample.dpad_up = (held & KEY_DUP) != 0u;
    sample.zl = (held & KEY_ZL) != 0u;
    sample.zr = (held & KEY_ZR) != 0u;
    sample.l = (held & KEY_L) != 0u;
    sample.r = (held & KEY_R) != 0u;

    circlePosition circle{};
    hidCircleRead(&circle);
    sample.circle_x = circle.dx;
    sample.circle_y = circle.dy;

    // The New 3DS C-stick is supplied by IRRST rather than hidCircleRead.
    // Read its full analog position when available; otherwise pass the
    // digital direction bits through the mapper as a safe fallback.
    if (cstickInputReady) {
        // hidScanInput() has already advanced IRRST and merged its held keys.
        circlePosition cstick{};
        irrstCstickRead(&cstick);
        sample.cstick_analog = true;
        sample.cstick_x = cstick.dx;
        sample.cstick_y = cstick.dy;
    } else {
        sample.cstick_left = (held & KEY_CSTICK_LEFT) != 0u;
        sample.cstick_right = (held & KEY_CSTICK_RIGHT) != 0u;
        sample.cstick_down = (held & KEY_CSTICK_DOWN) != 0u;
        sample.cstick_up = (held & KEY_CSTICK_UP) != 0u;
    }

#if DR_COOP
    if (coopMode.choice == double_rock::app::CoopChoice::Shared) {
        // Two on one console: the left half is player 1, the right half player 2.
        New3dsInputSample left{}, right{};
        left.start = sample.start;
        left.dpad_left = sample.dpad_left || sample.circle_x < -50;
        left.dpad_right = sample.dpad_right || sample.circle_x > 50;
        left.dpad_down = sample.dpad_down || sample.circle_y < -50;
        left.dpad_up = sample.dpad_up || sample.circle_y > 50;
        left.a = sample.l;
        left.b = sample.zl;
        right.dpad_left = sample.y;
        right.dpad_right = sample.a;
        right.dpad_up = sample.x;
        right.dpad_down = sample.b;
        right.a = sample.r;
        right.b = sample.zr;
        mm9BaseSession.SetWiiPadState(0u, MapNew3dsInputToWiiPad(left));
        mm9BaseSession.SetWiiPadState(1u, MapNew3dsInputToWiiPad(right));
        return;
    }
#endif
    mm9BaseSession.SetWiiPadState(0u, MapNew3dsInputToWiiPad(sample));
}

static constexpr size_t kMm9EfbPixels =
    static_cast<size_t>(double_rock::gx::GxEfbSurface::kDefaultWidth) *
    double_rock::gx::GxEfbSurface::kDefaultHeight;
static uint8_t mm9EfbColor[kMm9EfbPixels * 4u];
static float mm9EfbDepth[kMm9EfbPixels];
static double_rock::gx::GxEfbSurface mm9Efb;
// DR-151: a display pass is drawn here, only at the pixels the screen shows.
static uint32_t mm9HalfColor[double_rock::gx::GxEfbSurface::kHalfWidth *
                             double_rock::gx::GxEfbSurface::kHalfHeight];
static float mm9HalfDepth[double_rock::gx::GxEfbSurface::kHalfWidth *
                          double_rock::gx::GxEfbSurface::kHalfHeight];
// DR-150: host time spent drawing and presenting, for the diagnostics.
// Version 3.0: written by whichever core draws.
static std::atomic<uint64_t> mm9DrawTicks{0};
static std::atomic<uint64_t> mm9PresentTicks{0};
static std::atomic<uint32_t> mm9FramesPresented{0};
static std::atomic<int> mm9DisplayStatus{
    static_cast<int>(double_rock::gx::GxDisplayStatus::PlatformUnavailable)};

static void addTicks(std::atomic<uint64_t>& total, uint64_t ticks) noexcept
{
    total.store(total.load(std::memory_order_relaxed) + ticks, std::memory_order_relaxed);
}

// DR-151: sound and input run on the game's own core, so they are served from
// every place that can take long: between blocks, between parts of a draw, and
// around presenting and printing.
struct HostServiceStats {
    uint64_t polls{};
    uint64_t mixTicks{};
    uint64_t mixCalls{};
    uint64_t waitTicks{};
    uint64_t textTicks{};
    uint64_t pictureLatency{};      // press to first picture made after it was read
    uint64_t pictureLatencyWorst{};
    uint64_t underrunsAtStart{};
    size_t queueLowest{~size_t{0}};
    // Version 5.0: how full the queue is found, and what one refill costs.
    uint64_t queueTotal{};
    uint64_t queueLooks{};
    uint64_t refills{};
    uint64_t refillWorst{};
    uint64_t heldOff{};         // looks at which the game had its interrupts off
};
static HostServiceStats mm9Service;
static uint64_t mm9LastInputTicks = 0;
static uint64_t mm9LastAudioTicks = 0;
static bool mm9StopChord = false;
static bool mm9NumbersHeld = false;
// Buttons are read more often than the screen is drawn: a short tap is kept until then.
static struct { bool down, seen, used; int x, y; } mm9Touch{};
static double_rock::app::BottomScreen bottomScreen;
static double_rock::app::WeaponIcons weaponIcons;
static double_rock::app::Pages pages(bottomScreen);
static bool bottomScreenOn = false; // it has the lower screen, not the text
static bool mm9ShowTiming = false;

static std::atomic<bool> gameAway{false}; // HOME Menu, sleep, closing

static void pollMm9Input() noexcept
{
    mm9LastInputTicks = svcGetSystemTick();
    ++mm9Service.polls;
    hidScanInput();
    const u32 held = hidKeysHeld();
    // B is a guest-game button. L+R+Start+Select is the host side stop chord.
    constexpr u32 kStopChord = KEY_L | KEY_R | KEY_START | KEY_SELECT;
    if ((held & kStopChord) == kStopChord) mm9StopChord = true;
    // The page with numbers, for finding faults.
    constexpr u32 kNumbersChord = KEY_L | KEY_R | KEY_SELECT;
    const bool numbers = (held & (kNumbersChord | KEY_START)) == kNumbersChord;
    if (numbers && !mm9NumbersHeld) mm9ShowTiming = !mm9ShowTiming;
    mm9NumbersHeld = numbers;
    mm9Touch.down = (held & KEY_TOUCH) != 0u;
    if (mm9Touch.down) {
        touchPosition at{};
        hidTouchRead(&at);
        mm9Touch.x = at.px;
        mm9Touch.y = at.py;
        mm9Touch.seen = mm9Touch.seen || !mm9Touch.used;
    }
    updateMm9ControllerInput(held);
}

// Version 5.0: how long each game step took, newest over oldest.
static constexpr size_t kStepTimes = 512u;
static uint32_t mm9StepTimes[kStepTimes];
static size_t mm9StepCount = 0u;

// True when sound is owed that could not be made now.
static bool serviceMm9Audio(uint64_t now) noexcept
{
    using Output = double_rock::audio::NdspPcmOutput;
    mm9LastAudioTicks = now;
    if (!audioOutputReady) return false;
    bool owed = false;
    const bool started = mm9BaseSession.dsp_ax_stats().command_lists_accepted != 0u;
    if (started) {
        if (mm9Service.mixCalls == 0u)
            mm9Service.underrunsAtStart = ndspAudioOutput.stats().underruns;
        const size_t queued = ndspAudioOutput.buffered_frames();
        if (mm9Service.mixCalls != 0u && queued < mm9Service.queueLowest)
            mm9Service.queueLowest = queued;
        mm9Service.queueTotal += queued;
        ++mm9Service.queueLooks;
        bool mixed = false;
        while (ndspAudioOutput.buffered_frames() < Output::kTargetFrames + 96u &&
               mm9BaseSession.ContinueAudio()) {
            ++mm9Service.mixCalls;
            mixed = true;
        }
        if (mixed) {
            const uint64_t took = svcGetSystemTick() - now;
            mm9Service.mixTicks += took;
            mm9Service.refillWorst = std::max(mm9Service.refillWorst, took);
            ++mm9Service.refills;
        }
        owed = ndspAudioOutput.buffered_frames() < Output::kTargetFrames;
        if (owed) ++mm9Service.heldOff;
    }
    (void)ndspAudioOutput.Pump();
    if (ndspAudioOutput.Stalled()) ndspAudioOutput.Restart();
    return owed;
}

// Version 5.0: sound used to be refilled only between two pieces of game work,
// so any piece longer than the queue left a gap. This thread shares the game's
// core and goes first whenever it wakes: it runs in the middle of anything, but
// for the short stretches in which the game itself holds the voices.
static Thread mm9SoundThread = nullptr;
static std::atomic<bool> mm9SoundStop{false};
static RecursiveLock mm9SoundLock;

static void soundWorker(void*)
{
    while (!mm9SoundStop.load(std::memory_order_acquire)) {
        RecursiveLock_Lock(&mm9SoundLock);
        const bool owed = serviceMm9Audio(svcGetSystemTick());
        RecursiveLock_Unlock(&mm9SoundLock);
        svcSleepThread(owed ? 500000ll : 3000000ll);
    }
}

static void startSoundWorker()
{
    RecursiveLock_Init(&mm9SoundLock);
    mm9SoundStop = false;
    s32 priority = 0x30;
    svcGetThreadPriority(&priority, CUR_THREAD_HANDLE);
    mm9BaseSession.SetSoundLock(
        &mm9SoundLock,
        [](void* lock) { RecursiveLock_Lock(static_cast<RecursiveLock*>(lock)); },
        [](void* lock) { RecursiveLock_Unlock(static_cast<RecursiveLock*>(lock)); });
    mm9SoundThread = threadCreate(&soundWorker, nullptr, 32u * 1024u, priority - 4, 0, false);
    if (mm9SoundThread == nullptr) mm9BaseSession.SetSoundLock(nullptr, nullptr, nullptr);
}

static void stopSoundWorker()
{
    if (mm9SoundThread == nullptr) return;
    mm9SoundStop.store(true, std::memory_order_release);
    threadJoin(mm9SoundThread, U64_MAX);
    threadFree(mm9SoundThread);
    mm9SoundThread = nullptr;
    mm9BaseSession.SetSoundLock(nullptr, nullptr, nullptr);
}

static void serviceMm9Host(void*) noexcept
{
    constexpr uint64_t kTicksPerSecond = 268111856ull;
    const uint64_t now = svcGetSystemTick();
    if (now - mm9LastInputTicks >= kTicksPerSecond / 240u) pollMm9Input();
    // Without its own thread, sound is looked after from here.
    if (mm9SoundThread == nullptr && now - mm9LastAudioTicks >= kTicksPerSecond / 500u)
        (void)serviceMm9Audio(now);
#if DR_COOP
    coopMode.KeepAlive();
#endif
}

static void pollMm9InputNow(void*) noexcept { pollMm9Input(); }

static void presentPicture() noexcept
{
    const uint64_t start = svcGetSystemTick();
    const auto status = double_rock::gx::PresentTopScreen(mm9Efb.display_view());
    mm9DisplayStatus.store(static_cast<int>(status), std::memory_order_relaxed);
    addTicks(mm9PresentTicks, svcGetSystemTick() - start);
    if (status == double_rock::gx::GxDisplayStatus::Ok)
        mm9FramesPresented.fetch_add(1u, std::memory_order_release);
}

// Version 5.0: the graphics chip draws. Version 11: always. What the recorder does not
// cover is left out by itself. It used to hand the scene to the software renderer, which
// makes a few pictures a second, and that was most of what looked like a freeze. The
// software renderer is for a console whose chip cannot be set up at all.
static GxPassC3d gxChip;
static double_rock::gx::GxPassRecorder gxPasses;
static bool gxOnChip = false;       // used by whoever draws
static std::atomic<bool> gxChipShown{false};

static bool drawQuad(void*, const double_rock::gx::GxVertex (&vertices)[4]) noexcept
{
    gxPasses.SubmitQuad(vertices);
    return gxOnChip || mm9Efb.SubmitQuad(vertices);
}

static std::size_t drawTiles(void*, const std::uint8_t* rectangles, std::size_t count,
                             const double_rock::gx::GxTileView& view) noexcept
{
    return gxOnChip ? gxPasses.SubmitTiles(rectangles, count, view) : 0u;
}

static void drawTriangle(void*, const double_rock::gx::GxTriangle& triangle) noexcept
{
    // The software renderer may ask for a rectangle in two halves; the recorder
    // has seen that one whole.
    if (gxOnChip || (triangle.source_primitive & 0xF8u) != 0x80u)
        gxPasses.SubmitTriangle(triangle);
    if (!gxOnChip) mm9Efb.SubmitTriangle(triangle);
}

// Called on the core that draws, in the order the game issued its commands.
static void drawEvent(void* context, const double_rock::gx::GxEvent& event) noexcept
{
    if (event.type != double_rock::gx::GxEventType::BpRegister) {
        // Version 9.1: the software renderer keeps what it read of the state and the
        // textures until it hears that a draw is over. It never did, and its pictures
        // were black.
        if (!gxOnChip && event.type == double_rock::gx::GxEventType::Draw)
            double_rock::gx::GxEfbSurface::EventCallbackThunk(context, event);
        return;
    }
    const uint8_t reg = event.register_index;
    // Copies, finishes and texture changes make the software renderer work;
    // everything else it only notes, and has to, for when it takes over.
    const bool acts = reg == 0x45u || reg == 0x52u || reg == 0x66u;
    const uint64_t start = acts ? svcGetSystemTick() : 0u;
    if (reg == 0x52u) { // a copy: the last moment for the mark above player 2
        const auto second = mm9BaseSession.coop().second_place();
        const auto bars = mm9BaseSession.coop().second_bars();
        gxPasses.SetBars(bars.shown ? bars.health : -1, bars.energy);
        gxPasses.SetMark(second.seen, second.x * 5 / 2, (second.y + 8 - 28) * 2);
    }
    const bool complete = gxPasses.OnBpRegister(reg, event.value);
    if (!gxOnChip || !acts)
        double_rock::gx::GxEfbSurface::EventCallbackThunk(context, event);
    if (acts && !mm9BaseSession.gx_queued()) addTicks(mm9DrawTicks, svcGetSystemTick() - start);
    if (reg != 0x45u || (event.value & 0xFFu) != 0x02u) return;
    // Textures were read when they were drawn: the game may go on.
    if (mm9BaseSession.gx_queued()) mm9BaseSession.ReportGxProgress();
    if (!gxOnChip) {
        // DR-144: show each picture the guest copied to the display. Games also
        // signal draw-done after an off-screen pass, when there is none.
        if (mm9Efb.display_ready()) presentPicture();
    } else if (complete) {
        const uint64_t shown = svcGetSystemTick();
        if (gxChip.Present()) mm9FramesPresented.fetch_add(1u, std::memory_order_release);
        addTicks(mm9PresentTicks, svcGetSystemTick() - shown);
    }
    if (complete) gxPasses.BeginPicture();
}

// Version 3.0: the New 3DS gives applications a third core. Everything that
// draws runs there; the game's core only passes its commands on. If the system
// refuses the thread, drawing stays on the game's core as before.
static Thread mm9GxThread = nullptr;
static std::atomic<bool> mm9GxStop{false};
// Version 7: odd while drawing has to rest. The worker repeats the number once it
// does, so an answer to an earlier request is not taken for one to this.
static std::atomic<uint32_t> mm9GxWish{0}, mm9GxRests{0};
static aptHookCookie mm9GxAptHook;

static void gxWorker(void*)
{
    while (!mm9GxStop.load(std::memory_order_acquire)) {
        const uint32_t wish = mm9GxWish.load(std::memory_order_acquire);
        if ((wish & 1u) != 0u) {
            if (mm9GxRests.load(std::memory_order_relaxed) != wish) {
                gxChip.Rest();
                mm9GxRests.store(wish, std::memory_order_release);
            }
            svcSleepThread(1000000ll);
            continue;
        }
        const uint64_t start = svcGetSystemTick();
        const uint64_t shown = mm9PresentTicks.load(std::memory_order_relaxed);
        if (mm9BaseSession.ProcessGxQueue(16384u) == 0u) {
            svcSleepThread(50000ll);
            continue;
        }
        addTicks(mm9DrawTicks, svcGetSystemTick() - start -
                               (mm9PresentTicks.load(std::memory_order_relaxed) - shown));
    }
}

static void waitForGxRoom(void*) noexcept
{
    svcSleepThread(100000ll);
    serviceMm9Host(nullptr);
}

// Both from the game's thread only. False: the worker did not answer in time.
static bool restGx(unsigned milliseconds) noexcept
{
    if (mm9GxThread == nullptr) {
        gxChip.Rest();
        return true;
    }
    uint32_t wish = mm9GxWish.load(std::memory_order_relaxed);
    if ((wish & 1u) == 0u) mm9GxWish.store(++wish, std::memory_order_release);
    for (unsigned i = 0u; i < milliseconds; ++i) {
        if (mm9GxRests.load(std::memory_order_acquire) == wish) return true;
        svcSleepThread(1000000ll);
    }
    return mm9GxRests.load(std::memory_order_acquire) == wish;
}

static void continueGx() noexcept
{
    const uint32_t wish = mm9GxWish.load(std::memory_order_relaxed);
    if ((wish & 1u) != 0u) mm9GxWish.store(wish + 1u, std::memory_order_release);
}

// HOME, sleep and closing: leave the screen alone. Version 7: drawing goes on in
// returnToGame, not here. This runs before the graphics library's own hook, which
// has yet to mark everything to be sent to the chip again: drawing at the same
// time could lose some of those marks, and the picture stayed black. And after a
// cancelled visit this is not called at all.
static void gxAptHook(APT_HookType type, void*)
{
    if (type != APTHOOK_ONSUSPEND && type != APTHOOK_ONSLEEP && type != APTHOOK_ONEXIT) return;
    gameAway.store(true, std::memory_order_release);
    (void)restGx(4000u);
}

// Sets the chip and everything made for it up anew, while drawing rests. The
// game's own memory and state are not touched, except that pictures only the chip
// had are written to where the game believes them to be.
static bool rebuildGraphics() noexcept
{
    if (gxOnChip && gxChip.ready()) (void)gxPasses.StoreTargets();
    gxPasses.Forget();
    gxChip.Shutdown();
    const bool chip = gxChip.Initialize();
    // Hooks are called newest first, and ours has to be the first of the two.
    aptUnhook(&mm9GxAptHook);
    aptHook(&mm9GxAptHook, &gxAptHook, nullptr);
    gxPasses.SetDrawing(chip);
    if (!chip)
        mm9Efb.Clear(0u, 0u, 0u, 0u, double_rock::gx::GxEfbSurface::kFarDepth);
    gxOnChip = chip;
    gxChipShown.store(chip, std::memory_order_relaxed);
    return chip;
}

static void showScreensAgain() noexcept
{
    (void)GSPGPU_SetLcdForceBlack(0u);
    gfxScreenSwapBuffers(GFX_TOP, false);
    gfxScreenSwapBuffers(GFX_BOTTOM, false); // nothing else ever shows this one again
}

static void restartSound() noexcept
{
    if (!audioOutputReady) return;
    if (mm9SoundThread != nullptr) RecursiveLock_Lock(&mm9SoundLock);
    ndspAudioOutput.Restart();
    if (mm9SoundThread != nullptr) RecursiveLock_Unlock(&mm9SoundLock);
}

static void returnToGame() noexcept
{
    osSetSpeedupEnable(true);
    (void)restGx(4000u);
    (void)rebuildGraphics();
    showScreensAgain();
    restartSound();
    gameAway.store(false, std::memory_order_release);
    continueGx();
}

static uint32_t chipRepairs = 0u;

// The chip has not answered twice in a row. It is set up anew; the game, which is never
// more than two pictures ahead of what is drawn, goes on where it was. No pause, no
// message: there is nothing for the player to do.
static void repairChip() noexcept
{
    ++chipRepairs;
    if (restGx(1000u)) (void)rebuildGraphics();
    continueGx();
}

// A line on the SD card about what the chip could not do, for the next version. Once,
// when the game is left: writing while it runs would make it stutter.
static void noteGraphics() noexcept
{
    const auto& drawn = gxPasses.stats();
    if (chipRepairs == 0u && drawn.refused == 0u && drawn.left_out == 0u && gxChip.timeouts() == 0u)
        return;
    FILE* const file = fopen("sdmc:/3ds/double-rock/" DR_FOLDER "-graphics.txt", "ab");
    if (file == nullptr) return;
    fseek(file, 0, SEEK_END);
    if (ftell(file) < 64 * 1024)
        fprintf(file, DR_VERSION ": pictures %lu, chip late %lu, set up anew %lu, skipped %llu "
                "(last reason %lu), beyond the limit %llu (most %lu)\r\n",
                static_cast<unsigned long>(mm9FramesPresented.load()),
                static_cast<unsigned long>(gxChip.timeouts()),
                static_cast<unsigned long>(chipRepairs),
                static_cast<unsigned long long>(drawn.refused),
                static_cast<unsigned long>(drawn.refused_why),
                static_cast<unsigned long long>(drawn.left_out),
                static_cast<unsigned long>(drawn.most_quads));
    fclose(file);
}

// The games' own numbers of their characters.
static double_rock::app::BottomScreen::Who whoPlays(unsigned character) noexcept
{
    using Screen = double_rock::app::BottomScreen;
    return character == 2u ? Screen::ProtoMan : character == 3u ? Screen::Bass : Screen::MegaMan;
}

#if DR_COOP
static const char* characterName(unsigned character) noexcept
{
    return character == 2u ? "PROTO MAN" : character == 3u ? "BASS" : "MEGA MAN";
}
// The low byte of what MegaCoop says a stage is: the game's own number, 1 to 8 for the
// stages one can pick.
static const char* stageName(uint32_t stage) noexcept
{
    static constexpr const char* kNames[] = {
#include "stage_names.inc"
    };
    const uint32_t number = stage & 0xFFu;
    return number < std::size(kNames) && kNames[number][0] != 0 ? kNames[number] : "A STAGE";
}
#endif

// The touch screen: weapons, energy, who is playing.
static void serviceBottomScreen() noexcept
{
    using Screen = double_rock::app::BottomScreen;
    const auto& coop = mm9BaseSession.coop();
    Screen::State state{};
    uint32_t own = 0u;
    bool waitingPage = false;
#if DR_COOP
    using double_rock::app::CoopChoice;
    static uint8_t shownPlayer = 0u;
    if (coopMode.choice == CoopChoice::Shared) {
        state.link = Screen::Link::Shared;
        if (bottomScreen.OtherPlayer()) shownPlayer ^= 1u;
        if (!coop.arms(shownPlayer).there) shownPlayer = 0u;
        own = state.own_player = shownPlayer;
    }
    else if (coopMode.two_consoles()) {
        own = state.own_player = static_cast<uint8_t>(coopMode.own_player());
        state.link = !coopMode.open() ||
                coopMode.session().link().end() != double_rock::net::LinkEnd::None ? Screen::Link::Lost
            : !coopMode.waiting() ? Screen::Link::Linked
            : coopMode.playing() ? Screen::Link::Waiting : Screen::Link::SameStage;
        using double_rock::net::LinkEnd;
        const LinkEnd end = coopMode.session().link().end();
        state.lost = end == LinkEnd::Silent || !coopMode.open() ? "CONNECTION LOST"
            : end == LinkEnd::Diverged ? "OUT OF STEP" : end == LinkEnd::OtherGame ? "OTHER STAGE"
            : end == LinkEnd::OtherVersion ? "OTHER VERSION" : end == LinkEnd::LeftHere ? "YOU LEFT" : "PARTNER LEFT";
        if (coopMode.is_online())
            state.delay_ms = static_cast<uint16_t>(std::min<uint32_t>(coopMode.online.line.round_trip(), 999u));
        const uint32_t other = coopMode.other_stage();
        const unsigned them = 2u - own;
        const auto who = [](uint32_t stage) { return characterName(static_cast<unsigned>(stage >> 24u & 0x7Fu)); };
        if (state.link == Screen::Link::SameStage) {
            const uint32_t mine = coopMode.own_stage();
            waitingPage = true;
            snprintf(state.small[0], sizeof state.small[0], "YOU PICKED");
            snprintf(state.big, sizeof state.big, "%s", stageName(mine));
            snprintf(state.small[1], sizeof state.small[1], own == 0u ? "Player 2 is on the way..." : "Joining player 1...");
        } else if (coopMode.playing()) {
        } else if (state.link == Screen::Link::Lost && other != 0u && other != coopMode.own_stage()) {
            snprintf(state.small[0], sizeof state.small[0], "PLAYER %u PICKED SOMETHING ELSE", them);
            snprintf(state.big, sizeof state.big, "%s  \1  %s", stageName(other), who(other));
            snprintf(state.small[1], sizeof state.small[1], "Leave this stage and pick the same one.");
        } else if (other != 0u) {
            snprintf(state.small[0], sizeof state.small[0], "PLAYER %u PICKED", them);
            snprintf(state.big, sizeof state.big, "%s  \1  %s", stageName(other), who(other));
            snprintf(state.small[1], sizeof state.small[1], "%s", own == 1u ? "Going there now..." : "");
        } else if (state.link != Screen::Link::Lost) {
            snprintf(state.small[0], sizeof state.small[0], "CONNECTED");
            snprintf(state.big, sizeof state.big, "%s", own == 0u ? "You pick the stage" : "Player 1 picks the stage");
            snprintf(state.small[1], sizeof state.small[1], "%s", own == 0u ? "Player 2 follows you."
                : coop.at_select() ? "Ready. You join automatically."
                : coop.asks_name() ? "First time? Enter your name." : "Getting ready, no buttons needed.");
        }
    }
    // Who the other one is, when that one appears.
    if (coopMode.choice != CoopChoice::One) {
        static uint32_t newsUntil = 0u;
        static bool wasThere = false;
        const bool isThere = coop.arms(0u).there && coop.arms(1u).there;
        const uint32_t now = static_cast<uint32_t>(osGetTime());
        if (isThere && !wasThere) newsUntil = now + 6000u;
        wasThere = isThere;
        if (isThere && static_cast<int32_t>(newsUntil - now) > 0)
            snprintf(state.big, sizeof state.big, "PLAYER %u IS %s", 2u - own, characterName(coop.arms(own ^ 1u).character));
    }
#endif
#if DR_COOP
    if (coopMode.choice != double_rock::app::CoopChoice::One) {
        using Carry = double_rock::runtime::MegaCoop::Carry;
        const Carry carry = coop.carry(own);
        state.carry = carry == Carry::TooFar ? 1u : carry == Carry::Ready ? 2u : carry == Carry::Holds ? 3u : 0u;
    }
#endif
    const auto& arms = coop.arms(own);
    state.playing = arms.there && !waitingPage;
    if (state.playing) {
        state.selected = arms.selected;
        state.count = arms.count;
        state.lives = arms.lives;
        state.health = arms.health;
        state.character = whoPlays(arms.character);
        weaponIcons.Look(mm9BaseSession.memory(), bottomScreen, state.character);
        state.owned = arms.owned;
        std::copy(std::begin(arms.energy), std::end(arms.energy), state.energy);
        state.health2 = coop.arms(own ^ 1u).health;
    }
    if (!bottomScreenOn) {
        bottomScreenOn = true;
        bottomScreen.ShowAll();
    }
    const Screen::Touch touch{mm9Touch.down || mm9Touch.seen, mm9Touch.x, mm9Touch.y};
    mm9Touch.used = touch.down;
    mm9Touch.seen = false;
    const int weapon = bottomScreen.Update(state, touch, static_cast<uint32_t>(osGetTime()) | 1u);
    if (bottomScreen.CarryTapped()) mm9BaseSession.PressCarry(own);
    if (bottomScreen.Leave()) mm9StopChord = true; // as the four buttons do
    if (weapon >= 0) mm9BaseSession.SelectCoopWeapon(own, static_cast<uint32_t>(weapon));
    u16 width = 0u, height = 0u;
    u8* const pixels = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, &width, &height);
    if (bottomScreen.Present(reinterpret_cast<uint16_t*>(pixels)))
        GSPGPU_FlushDataCache(pixels, static_cast<u32>(width) * height * 2u);
}

// Ten seconds of play each, kept in memory and written when the game is left.
struct SpeedWindow {
    uint16_t steps10{};   // game steps per second, times ten
    uint8_t speed{}, draw{}, show{}, sound{}, wait{}, code{};
    uint8_t idle{}, stage{}, partner{};
    char what{};          // - no stage, 1 alone, 2 one console, N two consoles
    uint16_t blocks{};    // thousands a second
};
static SpeedWindow speedWindows[90];
static uint32_t speedCount = 0u;
static struct { uint64_t clock, steps, guest, draw, show, sound, wait, blocks, code, all, idle, partner; } speedLast;

static void lookAtSpeed(uint64_t now, uint64_t blocksRun) noexcept
{
    const uint64_t took = now - speedLast.clock;
    if (speedLast.clock != 0u && took < 10u * kArm11SystemTickHz) return;
    const decltype(speedLast) seen{now, mm9BaseSession.mm9_remote_reads(),
        mm9BaseSession.state().timebase, mm9DrawTicks, mm9PresentTicks, mm9Service.mixTicks,
        mm9Service.waitTicks, blocksRun, double_rock::runtime::g_dispatch_sample_ticks,
        double_rock::runtime::g_step_sample_ticks, mm9BaseSession.idle_guest_ticks(),
#if DR_COOP
        coopMode.waited_ticks()
#else
        0u
#endif
        };
    // A window with a pause in it (HOME, sleep) says nothing.
    if (speedLast.clock != 0u && took < 11u * kArm11SystemTickHz) {
        const auto share = [took](uint64_t part) {
            return static_cast<uint8_t>(std::min<uint64_t>(part * 100u / took, 255u));
        };
        SpeedWindow& to = speedWindows[speedCount++ % 90u];
#if DR_COOP
        to.what = !mm9BaseSession.coop().arms(0u).there && !mm9BaseSession.coop().arms(1u).there ? '-' :
                  coopMode.two_consoles() && coopMode.open() ? 'N' : mm9BaseSession.coop().enabled() ? '2' : '1';
#else
        to.what = ' ';
#endif
        to.steps10 = static_cast<uint16_t>((seen.steps - speedLast.steps) * 10u * kArm11SystemTickHz / took);
        to.speed = share((seen.guest - speedLast.guest) * (kArm11SystemTickHz / 1000u) / 60750u);
        to.idle = seen.guest == speedLast.guest ? 0u : static_cast<uint8_t>(
            (seen.idle - speedLast.idle) * 100u / (seen.guest - speedLast.guest));
        uint32_t stageWord = 0u;
        (void)mm9BaseSession.memory().Load32(DR_GAME == 9 ? 0x80316214u : 0x8053671Cu, stageWord);
        to.stage = static_cast<uint8_t>((DR_GAME == 9 ? stageWord : stageWord >> 16u) & 0x7Fu);
        to.draw = share(seen.draw - speedLast.draw);
        to.show = share(seen.show - speedLast.show);
        to.sound = share(seen.sound - speedLast.sound);
        to.wait = share(seen.wait - speedLast.wait);
        to.partner = share(seen.partner - speedLast.partner);
        to.code = seen.all == speedLast.all ? 0u : static_cast<uint8_t>(
            (seen.code - speedLast.code) * 100u / (seen.all - speedLast.all));
        to.blocks = static_cast<uint16_t>((seen.blocks - speedLast.blocks) * kArm11SystemTickHz / took / 1000u);
    }
    speedLast = seen;
}

static void noteSpeed() noexcept
{
    if (speedCount == 0u) return;
    // The sessions one after the other; from the start again when it gets long.
    constexpr char kName[] = "sdmc:/3ds/double-rock/" DR_FOLDER "-speed.txt";
    struct stat info{};
    FILE* const file = fopen(kName, stat(kName, &info) == 0 && info.st_size < 65536 ? "ab" : "wb");
    if (file == nullptr) return;
    fprintf(file, DR_VERSION ": one line for ten seconds of play. fps, then percent: game clock, "
            "drawing, showing, sound, waiting, translated code (of game), thousand blocks/s, where (- no stage, 1 alone, 2 one console, N two consoles), "
            "stage number, idle percent of the game clock, waiting for the partner\r\n");
    for (uint32_t i = speedCount > 90u ? speedCount - 90u : 0u; i < speedCount; ++i) {
        const SpeedWindow& w = speedWindows[i % 90u];
        fprintf(file, "%4lu %2u.%u  %3u %3u %3u %3u %3u %3u %5u %c %3u %3u %3u\r\n", static_cast<unsigned long>(i),
                w.steps10 / 10u, w.steps10 % 10u, w.speed, w.draw, w.show, w.sound, w.wait,
                w.code, w.blocks, w.what, w.stage, w.idle, w.partner);
    }
#if DR_COOP
    if (coopMode.two_consoles()) {
        const auto& link = coopMode.session().link();
        fprintf(file, "connection: %s, step %lu, compared %lu times, delay %lu, %lu ms, the partner %s\r\n",
                double_rock::net::LinkEndText(link.end()), static_cast<unsigned long>(link.step()),
                static_cast<unsigned long>(link.checked()), static_cast<unsigned long>(link.delay()),
                static_cast<unsigned long>(coopMode.online.line.round_trip()),
                link.other_waited() ? "waited for this console" : "did not wait");
    }
#endif
    const auto& sheets = mm9BaseSession.sheet_stats();
    fprintf(file, "background sheets: drawn %llu, kept %llu\r\n",
            static_cast<unsigned long long>(sheets.drawn), static_cast<unsigned long long>(sheets.kept));
    const auto queue = mm9BaseSession.gx_queue_stats();
    fprintf(file, "stalls %llu  sound ran dry %llu\r\n",
            static_cast<unsigned long long>(queue.guard_waits + queue.full_waits),
            static_cast<unsigned long long>(ndspAudioOutput.stats().underruns));
    fclose(file);
}

// How many finished-drawing signals the game may be ahead of the pictures. Two
// cover one picture: games signal once more after an off-screen pass.
static constexpr uint32_t kGxLead = 2u;

static void startGxWorker()
{
    if (!mm9BaseSession.StartGxQueue(nullptr, &waitForGxRoom, kGxLead)) return;
    mm9GxStop = false;
    mm9GxWish = mm9GxRests = 0u;
    s32 priority = 0x30;
    svcGetThreadPriority(&priority, CUR_THREAD_HANDLE);
    mm9GxThread = threadCreate(&gxWorker, nullptr, 64u * 1024u, priority, 2, false);
    if (mm9GxThread == nullptr) {
        mm9BaseSession.StopGxQueue();
    }
}

static void stopGxWorker()
{
    if (mm9GxThread != nullptr) {
        mm9GxStop.store(true, std::memory_order_release);
        threadJoin(mm9GxThread, U64_MAX);
        threadFree(mm9GxThread);
        mm9GxThread = nullptr;
    }
    mm9BaseSession.StopGxQueue();
}
static std::string runtimeMessage = "Not prepared.";

static void printWrapped(const std::string& text, size_t width);

static const char* gxDisplayStatusName(double_rock::gx::GxDisplayStatus status)
{
    using double_rock::gx::GxDisplayStatus;
    switch (status) {
    case GxDisplayStatus::Ok: return "OK";
    case GxDisplayStatus::InvalidArgument: return "INVALID ARGUMENT";
    case GxDisplayStatus::SizeOverflow: return "SIZE OVERFLOW";
    case GxDisplayStatus::DestinationTooSmall: return "FRAMEBUFFER TOO SMALL";
    case GxDisplayStatus::UnsupportedFramebufferFormat: return "UNSUPPORTED FORMAT";
    case GxDisplayStatus::PlatformUnavailable: return "PLATFORM UNAVAILABLE";
    default: return "UNKNOWN";
    }
}

static bool fileExists(const char* path)
{
    FILE* file = fopen(path, "rb");
    if (!file)
        return false;

    fclose(file);
    return true;
}

static bool startupCntArchiveReady(double_rock::cnt::ContentStore& store,
                                  std::string& reason)
{
    using namespace double_rock::cnt;
    const ContentRecord* record = store.find_by_index(2u);
    if (record == nullptr || record->type != 0x0001u) {
        reason = "base TMD has no normal content record at index 2";
        return false;
    }

    ContentStore::Handle handle = 0u;
    double_rock::cnt::Result result = store.open(2u, false, &handle);
    if (result != double_rock::cnt::Result::Ok) {
        reason = std::string("cannot open base CNT index 2: ") + result_name(result);
        return false;
    }

    std::uint64_t size = 0u;
    result = store.content_size(handle, &size);
    if (result != double_rock::cnt::Result::Ok || size < 0x20u || size > 64u * 1024u * 1024u) {
        store.close(handle);
        reason = "base CNT index-2 APP has an invalid U8 archive size";
        return false;
    }

    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    std::size_t got = 0u;
    result = store.read(handle, 0u, bytes.data(), bytes.size(), &got);
    const double_rock::cnt::Result closeResult = store.close(handle);
    if (result != double_rock::cnt::Result::Ok || got != bytes.size() ||
        closeResult != double_rock::cnt::Result::Ok) {
        reason = "base CNT index-2 APP could not be read completely";
        return false;
    }

    U8Archive archive;
    if (!archive.parse(bytes, reason)) {
        reason = "base CNT index-2 APP is not a valid U8 archive: " + reason;
        return false;
    }
    if (!archive.contains("font_jp.bin")) {
        reason = "base CNT index-2 U8 archive does not contain font_jp.bin";
        return false;
    }
    return true;
}

// DLC is optional: without it, or with files that do not fit, the base game
// runs as it is and no pack is offered.
static bool mountDlc()
{
    if (dlcContentStore.mounted()) return true;
    if (!fileExists(kDlcTmd)) {
        dlcMessage = "NONE";
        return false;
    }
    const double_rock::cnt::Result result = dlcContentStore.mount(kDlcTmd, kDlcDir, kDlcTitle);
    if (result != double_rock::cnt::Result::Ok) {
        dlcMessage = std::string("NOT USED: ") + result_name(result);
        return false;
    }
    int packs = 0;
    for (size_t i = 0; i < dlcContentStore.content_count(); ++i)
        packs += dlcContentStore.record_at(i)->type == 0x4001u;
    dlcMessage = std::to_string(packs) + " PACKS FOUND";
    return true;
}

#if DR_EXTERNAL_GAME
static void showLoading(unsigned percent)
{
    static unsigned shown = 101u;
    if (percent == shown) return;
    shown = percent;
    double_rock::app::BottomScreen::Page page;
    page.title = kGameTitle;
    page.text = "\n\n\n\4Loading the game...";
    page.percent = static_cast<int>(percent);
    pages.Show(page);
}
#endif

#if DR_EXTERNAL_GAME
static const char* codeFile()
{
#if DR_COOP
    coopReady = fileExists(kCoopCode);
    if (coopReady) return kCoopCode;
#endif
    return kGameCode;
}
#endif
#if DR_COOP
// Co-op never writes the regular save. It starts as a copy of it.
static void copySaveForCoop()
{
    if (fileExists(kCoopSave)) return;
    FILE* const from = fopen(kSaveFile, "rb");
    if (from == nullptr) return;
    const std::string part = std::string(kCoopSave) + ".part";
    FILE* const to = fopen(part.c_str(), "wb");
    bool good = to != nullptr;
    static uint8_t block[4096];
    size_t size = 0u;
    while (good && (size = fread(block, 1, sizeof(block), from)) != 0u)
        good = fwrite(block, 1, size, to) == size;
    good = good && ferror(from) == 0;
    fclose(from);
    if (to != nullptr) good = fclose(to) == 0 && good;
    if (good) rename(part.c_str(), kCoopSave);
    else remove(part.c_str());
}
#endif

static bool prepareMm9Base()
{
    using namespace double_rock;

    if (mm9BaseSession.prepared()) {
        if (!mm9BaseSession.active()) {
            std::string activationError;
            if (!mm9BaseSession.Activate(activationError)) {
                runtimeMessage = DR_NAME " activation failed: " + activationError;
                return false;
            }
        }
        runtimeMessage = DR_NAME " runtime is prepared and active.";
        return true;
    }

    if (!filesReady) {
        runtimeMessage = "The game files cannot be read.";
        return false;
    }

    if (!fileExists(kDolPath)) {
        runtimeMessage = "Could not open " DR_NAME " game.dol.";
        return false;
    }
    if (!fileExists(kBaseTmd)) {
        runtimeMessage = DR_NAME " base-title TMD is missing .";
        return false;
    }

    const cnt::Result mountResult = mm9ContentStore.mount(
        kBaseTmd, kBaseDir, kBaseTitle);
    if (mountResult != cnt::Result::Ok) {
        runtimeMessage = std::string(DR_NAME " base CNT mount failed: ") +
                         cnt::result_name(mountResult);
        return false;
    }
    mm9ContentMounted = true;
    std::string startupContentError;
    if (!startupCntArchiveReady(mm9ContentStore, startupContentError)) {
        runtimeMessage = DR_NAME " base CNT startup archive is not ready: " +
                         startupContentError;
        mm9ContentStore.unmount();
        mm9ContentMounted = false;
        return false;
    }

    FILE* file = fopen(kDolPath, "rb");
    if (!file) {
        runtimeMessage = "Could not open " DR_NAME " game.dol.";
        mm9ContentStore.unmount();
        mm9ContentMounted = false;
        return false;
    }

    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        runtimeMessage = "Could not seek in " DR_NAME " DOL.";
        mm9ContentStore.unmount();
        mm9ContentMounted = false;
        return false;
    }

    long fileSize = ftell(file);
    if (fileSize <= 0) {
        fclose(file);
        runtimeMessage = DR_NAME " DOL has an invalid size.";
        mm9ContentStore.unmount();
        mm9ContentMounted = false;
        return false;
    }

    rewind(file);
    uint8_t* dolBytes = static_cast<uint8_t*>(malloc(
        static_cast<size_t>(fileSize)));
    if (!dolBytes) {
        fclose(file);
        runtimeMessage = "Could not allocate DOL read buffer.";
        mm9ContentStore.unmount();
        mm9ContentMounted = false;
        return false;
    }

    size_t bytesRead = fread(dolBytes, 1,
                             static_cast<size_t>(fileSize), file);
    fclose(file);
    if (bytesRead != static_cast<size_t>(fileSize)) {
        free(dolBytes);
        runtimeMessage = "Could not read the complete " DR_NAME " DOL.";
        mm9ContentStore.unmount();
        mm9ContentMounted = false;
        return false;
    }

#if DR_EXTERNAL_GAME
    static generated::AotImage image;
    std::string codeError;
    if (!app::LoadGameCode(codeFile(), &showLoading, image, codeError)) {
        free(dolBytes);
        runtimeMessage = codeError;
        mm9ContentStore.unmount();
        mm9ContentMounted = false;
        return false;
    }
#else
    const generated::AotImage& image = GameAotImage();
#endif
    if (!image.code_begin || !image.code_end || !image.blocks ||
        image.block_count == 0 || image.code_size == 0) {
        free(dolBytes);
        runtimeMessage = DR_NAME " AOT image metadata is incomplete.";
        mm9ContentStore.unmount();
        mm9ContentMounted = false;
        return false;
    }

    runtime::New3dsExecutableArenaView arena{};
    std::string error;
    if (!runtime::OpenNew3dsLinkedExecutableArena(
            image.code_begin, image.code_end, arena, error)) {
        free(dolBytes);
        runtimeMessage = DR_NAME " executable image validation failed: " + error;
        mm9ContentStore.unmount();
        mm9ContentMounted = false;
        return false;
    }

    if (arena.capacity != image.code_size) {
        free(dolBytes);
        runtimeMessage = DR_NAME " AOT image size does not match linked section.";
        mm9ContentStore.unmount();
        mm9ContentMounted = false;
        return false;
    }

    runtime::NativeRuntimeConfig config{};
    config.precompiled_executable_storage = arena.storage;
    config.precompiled_blocks = image.blocks;
    config.precompiled_block_count = image.block_count;
    config.precompiled_code_used_bytes = image.code_size;
    config.precompiled_dol_fingerprint = image.dol_fingerprint;
    config.precompiled_linked = image.linked;
    config.precompiled_no_link = image.no_link;
    config.precompiled_no_link_count = image.no_link_count;
    config.executable_base = arena.target_address;
    config.executable_capacity = arena.capacity;
    config.title_profile = kTitleProfile;
    config.enable_cnt_hooks = true;
    config.content_store = &mm9ContentStore;
    // Folders that exist already are left as they are.
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/double-rock", 0777);
    config.save_file = kSaveFile;
#if DR_COOP
    config.coop = coopReady;
    if (coopReady && coopMode.choice != app::CoopChoice::One) {
        copySaveForCoop();
        config.save_file = kCoopSave;
    }
#endif
    config.dlc_store = mountDlc() ? &dlcContentStore : nullptr;

    const bool prepared = mm9BaseSession.Prepare(
        dolBytes, static_cast<size_t>(fileSize), config, error);
    free(dolBytes);
#if DR_EXTERNAL_GAME
    app::ReleaseGameCodeTables(); // the runtime has its own copy now
#endif
    if (!prepared) {
        runtimeMessage = DR_NAME " Prepare failed: " + error;
        mm9BaseSession.Shutdown();
        mm9ContentStore.unmount();
        mm9ContentMounted = false;
        return false;
    }

    if (!mm9BaseSession.Activate(error)) {
        runtimeMessage = DR_NAME " activation failed: " + error;
        mm9BaseSession.Shutdown();
        mm9ContentStore.unmount();
        mm9ContentMounted = false;
        return false;
    }

    char message[192];
    snprintf(message, sizeof(message),
             DR_NAME " READY. Blocks: %lu. Entry: %08lX. Base CNT mounted.",
             static_cast<unsigned long>(image.block_count),
             static_cast<unsigned long>(image.entry_point));
    runtimeMessage = message;

    if (audioOutputReady) {
        mm9BaseSession.SetAudioPcmSink(
            &ndspAudioOutput,
            &double_rock::audio::NdspPcmOutput::PcmSinkThunk);
    }
    return true;
}

#if DR_COOP
static void printCoopStatus()
{
    using double_rock::app::CoopChoice;
    if (coopMode.choice == CoopChoice::One) return;
    const auto& stats = mm9BaseSession.coop().stats();
    printf(" %s  LIFE P1 %u  P2 %u\n",
           !coopMode.two_consoles() ? "TWO PLAYERS" :
           coopMode.host() ? "YOU ARE PLAYER 1" : "YOU ARE PLAYER 2",
           static_cast<unsigned>(stats.health[0]), static_cast<unsigned>(stats.health[1]));
    if (!coopMode.two_consoles()) return;
    const auto& session = coopMode.session();
    if (!coopMode.open())
        printf(" ALONE: NO CONNECTION ANY MORE\n");
    else if (coopMode.waiting() && !session.playing())
        printf(" WAITING: PICK THE SAME STAGE ON BOTH\n");
    else if (coopMode.waiting())
        printf(" WAITING FOR THE OTHER CONSOLE\n");
    else if (session.playing())
        printf(" CONNECTED  %lu MS  DELAY %lu  WAITS %lu\n",
               static_cast<unsigned long>(coopMode.is_online() ? coopMode.online.line.round_trip() : 0u),
               static_cast<unsigned long>(session.link().delay()),
               static_cast<unsigned long>(session.link().waits()));
    else if (session.link().end() != double_rock::net::LinkEnd::None)
        printf(" ALONE: %s\n", double_rock::net::LinkEndText(session.link().end()));
    else
        printf(" THE STAGES ARE PLAYED TOGETHER\n");
}
#endif

static void runMm9Guest()
{
    using namespace double_rock::runtime;
    using double_rock::ppc::DispatchStatus;

    if (!mm9BaseSession.prepared() || !mm9BaseSession.active()) {
        mm9GuestRunMessage = DR_NAME " runtime is not prepared and active.";
        return;
    }

    if (!mm9Efb.Initialize(mm9EfbColor, sizeof(mm9EfbColor),
                           mm9EfbDepth, kMm9EfbPixels)) {
        mm9GuestRunMessage = "Could not initialize the GX EFB buffers.";
        return;
    }
    mm9Efb.Clear(0u, 0u, 0u, 255u, double_rock::gx::GxEfbSurface::kFarDepth);
    mm9FramesPresented = 0;
    mm9Efb.SetFragmentState(&mm9BaseSession.gx_bp_state(), &mm9BaseSession,
        &NativeRuntimeSession::ReadGuestMemoryForGx);
    mm9Efb.SetHalfDisplayBuffers(reinterpret_cast<uint8_t*>(mm9HalfColor), mm9HalfDepth);
    mm9Efb.SetCopyWriter(&mm9BaseSession, &NativeRuntimeSession::WriteGuestMemoryForGx);
    mm9BaseSession.SetGxEventCallback(
        &mm9Efb, &drawEvent);
    mm9BaseSession.SetGxBpEvents(double_rock::gx::GxEfbSurface::kBpEvents);
    mm9BaseSession.SetGxQuadCallback(&mm9Efb, &drawQuad);
    mm9BaseSession.SetGxTileCallback(nullptr, &drawTiles);
    mm9BaseSession.SetGxTriangleCallback(
        &mm9Efb, &drawTriangle);
    presentPicture();
    gxOnChip = gxChip.Initialize() &&
        gxPasses.Initialize(&gxChip, &mm9BaseSession.gx_bp_state(), &mm9BaseSession,
                            &NativeRuntimeSession::ReadGuestMemoryForGx,
                            &NativeRuntimeSession::WriteGuestMemoryForGx);
    gxPasses.SetKeepGoing(true);
    gxChipShown = gxOnChip;

    // Follow the NSMBWii recomp's frame-paced execution model: spend a bounded
    // slice executing guest code, then present when there is something new.
    constexpr uint64_t kGuestBudgetTicks = kArm11SystemTickHz / 20u;
    // DR-151: blocks between two looks at devices and interrupts, and calls
    // between two looks at the host clock.
    // Version 5.0: 128 blocks are about 17 us of guest time, well inside one
    // video line (63 us). Start-up measures the sound clock and needs finer steps:
    // with 192 blocks it never ends.
    constexpr unsigned kBlocksPerCall = 128u;
    constexpr unsigned kBlocksPerCallBooting = 64u;
    constexpr unsigned kDeadlineCheckMask = 0x0u;

    bool userStopped = false;
    bool dispatchFailed = false;
    std::string dispatchError;
    DispatchStatus dispatchStatus = DispatchStatus::NotFinalized;
    NativeRuntimeStepStatus stepStatus = NativeRuntimeStepStatus::NotPrepared;

    const uint64_t runStartTicks = svcGetSystemTick();
    const uint64_t runStartBlocks = mm9GuestBlocksExecuted;
    const uint64_t runStartTimebase = mm9BaseSession.state().timebase;
    const uint64_t runStartDrawTicks = mm9DrawTicks;
    const uint64_t runStartPresentTicks = mm9PresentTicks;
    uint32_t shownPictures = mm9FramesPresented.load();
    uint64_t lastConsoleTicks = 0u, lastTouchScreenTicks = 0u;
    bottomScreen.Begin(DR_GAME == 9);
    weaponIcons.Begin(DR_GAME == 9);
    bottomScreenOn = false;
    mm9Touch = {};
    uint64_t shownPresses = mm9BaseSession.input_latency().presses;
    uint64_t lastSteps = mm9BaseSession.mm9_remote_reads(), lastStepTicks = 0u;
    uint64_t firstStep = lastSteps, firstStepTicks = 0u, worstStepTicks = 0u;
    uint64_t windowSteps = lastSteps, windowTicks = runStartTicks, windowPolls = 0u;
    mm9Service = HostServiceStats{};
    speedCount = 0u;
    speedLast = {};
    mm9StopChord = false;
    mm9BaseSession.SetInputPoll(nullptr, &pollMm9InputNow);
    mm9StepCount = 0u;
    startSoundWorker();
    startGxWorker();
    aptHook(&mm9GxAptHook, &gxAptHook, nullptr);
    gameAway = false;
    const bool gxOwnCore = mm9GxThread != nullptr;
    if (!gxOwnCore)
        mm9Efb.SetYield(nullptr, &serviceMm9Host);

    while (aptMainLoop() && !userStopped && !dispatchFailed) {
        if (gameAway.load(std::memory_order_acquire)) {
            returnToGame();
            lastConsoleTicks = 0u;
            lastStepTicks = 0u;
            bottomScreen.ShowAll();
        }
        if (gxChip.failed()) repairChip();
        // DR-141: until the guest first draws there is nothing to show, so
        // give it 250 ms slices. DR-143: afterwards run until the guest
        // finishes a frame, or 50 ms. A fixed 8 ms slice spent most of the
        // time presenting unchanged images instead of running the game.
        const bool booting = mm9BaseSession.gx_finishes_signalled() == 0u;
        const uint64_t budgetTicks = booting ? kArm11SystemTickHz / 4u
                                             : kGuestBudgetTicks;
        const unsigned maxBlocks = 1u << 22;
        const uint64_t batchStartTicks = svcGetSystemTick();
        unsigned batchBlocks = 0;
        for (; batchBlocks < maxBlocks; ++batchBlocks) {
            // Check the wall-clock budget and service host devices every few
            // calls rather than calling svcGetSystemTick for every translated
            // block. Unsigned subtraction is safe across tick-counter wrap.
            if ((batchBlocks & kDeadlineCheckMask) == 0u) {
                const uint64_t nowTicks = svcGetSystemTick();
                if (nowTicks - batchStartTicks >= budgetTicks ||
                    mm9FramesPresented.load(std::memory_order_acquire) != shownPictures)
                    break;
                // Paced in host time, so a faster guest does not cause more of it.
                serviceMm9Host(nullptr);
#if DR_COOP
                // Whoever leaves the game, or goes back to its menus, ends it for both.
                if (coopMode.two_consoles() && (mm9BaseSession.coop().left_mode() || coopMode.GameOver())) {
                    userStopped = true;
                    break;
                }
#endif
                if (mm9StopChord) {
                    userStopped = true;
                    break;
                }
                if (gxChip.failed()) break;
            }

            stepStatus = mm9BaseSession.RunBlocks(
                booting ? kBlocksPerCallBooting : kBlocksPerCall, dispatchStatus, dispatchError);
            if (stepStatus != NativeRuntimeStepStatus::Executed &&
                stepStatus != NativeRuntimeStepStatus::GuestHookExecuted) {
                dispatchFailed = true;
                break;
            }
        }
        mm9GuestBlocksExecuted = mm9BaseSession.blocks_executed();
        mm9GuestHooksExecuted = mm9BaseSession.hooks_executed();

        serviceMm9Host(nullptr);

        // Pictures are presented by timedEvent.
        if (const uint32_t pictures = mm9FramesPresented.load(std::memory_order_acquire);
            pictures != shownPictures) {
            shownPictures = pictures;
            const auto& latency = mm9BaseSession.input_latency();
            if (latency.presses != shownPresses) {
                shownPresses = latency.presses;
                mm9Service.pictureLatency = svcGetSystemTick() - latency.press_clock;
                mm9Service.pictureLatencyWorst = std::max(mm9Service.pictureLatencyWorst,
                                                          mm9Service.pictureLatency);
            }
        }
        // One game step is one read of the controller.
        const uint64_t steps = mm9BaseSession.mm9_remote_reads();
        const uint64_t stepNow = svcGetSystemTick();
        if (steps != lastSteps) {
            if (lastStepTicks != 0u && steps - lastSteps < 100u)
                mm9StepTimes[mm9StepCount++ % kStepTimes] = static_cast<uint32_t>(
                    (stepNow - lastStepTicks) / (steps - lastSteps));
            if (lastStepTicks != 0u && steps - lastSteps < 100u)
                worstStepTicks = std::max(worstStepTicks,
                                          (stepNow - lastStepTicks) / (steps - lastSteps));
            else firstStep = steps, firstStepTicks = stepNow;
            lastSteps = steps;
            lastStepTicks = stepNow;
        }

        // DR-143: refresh diagnostics once per second, and on stop.
        const uint64_t consoleNow = svcGetSystemTick();
        if (!mm9ShowTiming && !dispatchFailed && !userStopped) {
            if (lastTouchScreenTicks == 0u || !bottomScreenOn ||
                consoleNow - lastTouchScreenTicks >= kArm11SystemTickHz / 60u) {
                lastTouchScreenTicks = consoleNow;
                serviceBottomScreen();
                mm9Service.textTicks += svcGetSystemTick() - consoleNow;
            }
            lastConsoleTicks = 0u;
        } else if (bottomScreenOn || lastConsoleTicks == 0u || dispatchFailed || userStopped ||
            consoleNow - lastConsoleTicks >= kArm11SystemTickHz) {
            lastConsoleTicks = consoleNow;
            bottomScreenOn = false;
            consoleClear();
            printf("PROJECT DOUBLE ROCK - " DR_NAME " " DR_VERSION "\n");
#if DR_COOP
            printCoopStatus();
#endif
            const uint64_t ranMsNow = (consoleNow - runStartTicks) / (kArm11SystemTickHz / 1000u);
            if (!dispatchFailed && !userStopped) {
                const uint64_t ran = consoleNow - runStartTicks;
                const auto ms10 = [](uint64_t ticks) {
                    return static_cast<unsigned long>(ticks * 10u / (kArm11SystemTickHz / 1000u));
                };
                const auto of = [ran](uint64_t part) {
                    return ran == 0u ? 0ul : static_cast<unsigned long>(part * 100u / ran);
                };
                const uint64_t window = std::max<uint64_t>(1u, consoleNow - windowTicks);
                const unsigned long now10 = static_cast<unsigned long>(
                    (steps - windowSteps) * 10u * kArm11SystemTickHz / window);
                const uint64_t averageTicks = lastSteps == firstStep ? 0u
                    : (lastStepTicks - firstStepTicks) / (lastSteps - firstStep);
                printf("L+R+SELECT: BACK TO THE WEAPONS\n");
                printf("TIME %llus  PC %08lX\n",
                       static_cast<unsigned long long>(ranMsNow / 1000u),
                       static_cast<unsigned long>(mm9BaseSession.state().pc));
                printf("GAME NOW %lu.%lu FPS  STEPS %llu\n", now10 / 10u, now10 % 10u,
                       static_cast<unsigned long long>(steps));
                printf("STEP AVG %lu MS  WORST %lu MS\n", ms10(averageTicks) / 10u,
                       ms10(worstStepTicks) / 10u);
                {
                    // The last few hundred steps, without start-up and loading.
                    static uint32_t sorted[kStepTimes];
                    const size_t count = std::min(mm9StepCount, kStepTimes);
                    std::copy_n(mm9StepTimes, count, sorted);
                    std::sort(sorted, sorted + count);
                    uint64_t total = 0u;
                    for (size_t i = 0u; i < count; ++i) total += sorted[i];
                    const auto at = [&](size_t i) {
                        return count == 0u ? 0ul : ms10(sorted[i]) / 10u;
                    };
                    printf(" LAST %u: %lu  95%% %lu  MAX %lu MS\n", static_cast<unsigned>(count),
                           count == 0u ? 0ul : ms10(total / count) / 10u,
                           at(count * 95u / 100u), at(count - 1u));
                }
                printf("SPEED %lu%%  VIDEO INT %llu\n", of((mm9BaseSession.state().timebase -
                           runStartTimebase) * (kArm11SystemTickHz / 1000u) / 60750u),
                       static_cast<unsigned long long>(mm9BaseSession.interrupt_stats().video));
                printf("%llu BLK/S  PICTURES %llu\n", ranMsNow == 0u ? 0ull :
                       static_cast<unsigned long long>((mm9GuestBlocksExecuted - runStartBlocks) *
                                                       1000u / ranMsNow),
                       static_cast<unsigned long long>(mm9FramesPresented.load()));
                const unsigned long gx = of(mm9DrawTicks - runStartDrawTicks);
                const unsigned long show = of(mm9PresentTicks - runStartPresentTicks);
                const unsigned long mix = of(mm9Service.mixTicks);
                const unsigned long wait = of(mm9Service.waitTicks);
                const unsigned long text = of(mm9Service.textTicks);
                const unsigned long other = (gxOwnCore ? 0ul : gx + show) + wait + text;
                printf(" GX %lu  SHOW %lu (%s CORE)\n", gx, show, gxOwnCore ? "OWN" : "GAME'S");
                printf(" TEXT %lu  WAIT %lu  DRAWN BY %s\n", text, wait,
                       gxChipShown.load(std::memory_order_relaxed) ? "CHIP" : "CPU");
                printf(" SKIPPED %lu (%lu)\n",
                       static_cast<unsigned long>(gxPasses.stats().refused),
                       static_cast<unsigned long>(gxPasses.stats().refused_why));
                if (gxOwnCore) {
                    const auto queue = mm9BaseSession.gx_queue_stats();
                    printf(" AHEAD %llu  KEPT %llu  STALLS %llu\n",
                           static_cast<unsigned long long>(queue.early),
                           static_cast<unsigned long long>(queue.guard_kept),
                           static_cast<unsigned long long>(queue.guard_waits + queue.full_waits));
                }
                printf(" SOUND %lu  GAME+REST %lu\n", mix, other < 100u ? 100u - other : 0u);
                const auto part = [](uint64_t ticks) {
                    using double_rock::runtime::g_step_sample_ticks;
                    return g_step_sample_ticks == 0u ? 0ul
                        : static_cast<unsigned long>(ticks * 100u / g_step_sample_ticks);
                };
                printf(" CODE %lu IRQ %lu CLK %lu DEV %lu (OF GAME)\n",
                       part(double_rock::runtime::g_dispatch_sample_ticks),
                       part(double_rock::runtime::g_irq_sample_ticks),
                       part(double_rock::runtime::g_clock_sample_ticks),
                       part(double_rock::runtime::g_device_sample_ticks));
                const auto sound = ndspAudioOutput.stats();
                printf("SOUND RAN DRY %llu  DROPPED %llu\n",
                       static_cast<unsigned long long>(
                           sound.underruns - mm9Service.underrunsAtStart),
                       static_cast<unsigned long long>(sound.queue_dropped_frames));
                printf(" QUEUE %u AVG %lu LOWEST %d MS\n", // 32 frames a millisecond
                       static_cast<unsigned>(ndspAudioOutput.buffered_frames() / 32u),
                       mm9Service.queueLooks == 0u ? 0ul : static_cast<unsigned long>(
                           mm9Service.queueTotal / mm9Service.queueLooks / 32u),
                       mm9Service.queueLowest == ~size_t{0} ? -1
                           : static_cast<int>(mm9Service.queueLowest / 32u));
                const unsigned long refill = ms10(mm9Service.refills == 0u ? 0u
                    : mm9Service.mixTicks / mm9Service.refills);
                printf(" REFILL %lu.%lu WORST %lu.%lu OFF %llu %s\n", refill / 10u, refill % 10u,
                       ms10(mm9Service.refillWorst) / 10u, ms10(mm9Service.refillWorst) % 10u,
                       static_cast<unsigned long long>(mm9Service.heldOff),
                       mm9SoundThread != nullptr ? "THREAD" : "");
                const auto& press = mm9BaseSession.input_latency();
                printf("INPUT POLLS/S %llu  PRESSES %llu\n",
                       static_cast<unsigned long long>((mm9Service.polls - windowPolls) *
                                                       kArm11SystemTickHz / window),
                       static_cast<unsigned long long>(press.presses));
                printf(" TO GAME AVG %lu WORST %lu MS\n",
                       press.presses == 0u ? 0ul : ms10(press.total / press.presses) / 10u,
                       ms10(press.worst) / 10u);
                printf(" TO PICTURE LAST %lu WORST %lu MS\n",
                       ms10(mm9Service.pictureLatency) / 10u,
                       ms10(mm9Service.pictureLatencyWorst) / 10u);
                printf("EXIT: L+R+START+SELECT");
                fflush(stdout);
                windowSteps = steps;
                windowTicks = consoleNow;
                windowPolls = mm9Service.polls;
            } else {
            const uint64_t ranMs = (svcGetSystemTick() - runStartTicks) /
                                   (kArm11SystemTickHz / 1000u);
            const uint64_t blocksPerSec = ranMs == 0u ? 0u :
                (mm9GuestBlocksExecuted - runStartBlocks) * 1000u / ranMs;
            const uint64_t codePct = g_step_sample_ticks == 0u ? 0u :
                g_dispatch_sample_ticks * 100u / g_step_sample_ticks;
            printf("TIME %llus  %llu BLK/S  CODE %llu%%\n",
                   static_cast<unsigned long long>(ranMs / 1000u),
                   static_cast<unsigned long long>(blocksPerSec),
                   static_cast<unsigned long long>(codePct));
            const auto pct = [](uint64_t part) -> unsigned long long {
                using double_rock::runtime::g_step_sample_ticks;
                return g_step_sample_ticks == 0u ? 0u
                    : part * 100u / g_step_sample_ticks;
            };
            // GX and SHOW are shares of all time: drawing, and the top screen.
            const uint64_t ranTicks = svcGetSystemTick() - runStartTicks;
            const auto share = [ranTicks](uint64_t part) -> unsigned long long {
                return ranTicks == 0u ? 0u : part * 100u / ranTicks;
            };
            printf("GX %llu%% SHOW %llu%% IRQ %llu%% CLK %llu%% DEV %llu%%\n",
                   share(mm9DrawTicks - runStartDrawTicks),
                   share(mm9PresentTicks - runStartPresentTicks),
                   pct(double_rock::runtime::g_irq_sample_ticks),
                   pct(double_rock::runtime::g_clock_sample_ticks),
                   pct(double_rock::runtime::g_device_sample_ticks));
            // SPEED: guest clock relative to real time (100% = full speed).
            printf("PC: %08lX  SPEED: %llu%%\n",
                   static_cast<unsigned long>(mm9BaseSession.state().pc),
                   ranMs == 0u ? 0ull : static_cast<unsigned long long>(
                       (mm9BaseSession.state().timebase - runStartTimebase) *
                       100u / (ranMs * 60750u)));
            printf("BLOCKS: %llu  HOOKS: %llu\n",
                   static_cast<unsigned long long>(mm9GuestBlocksExecuted),
                   static_cast<unsigned long long>(mm9GuestHooksExecuted));
            const auto& siStats = mm9BaseSession.wii_si_stats();
            // NOREP = empty controller port (expected for ports 1-3).
            printf("SI XFER %llu  NOREP %llu  UNSUP %llu\n",
                   static_cast<unsigned long long>(siStats.transfers),
                   static_cast<unsigned long long>(siStats.no_response_errors),
                   static_cast<unsigned long long>(siStats.unsupported_commands));
            // IRQ load: deliveries, by source, and share of blocks in handlers.
            const auto& irqStats = mm9BaseSession.interrupt_stats();
            printf("INT %llu A%llu V%llu LOAD %llu%%\n",
                   static_cast<unsigned long long>(irqStats.delivered),
                   static_cast<unsigned long long>(irqStats.dsp),
                   static_cast<unsigned long long>(irqStats.video),
                   mm9GuestBlocksExecuted == 0u ? 0ull :
                   static_cast<unsigned long long>(
                       irqStats.handler_blocks * 100u / mm9GuestBlocksExecuted));
            // DR-142: DSP state. The console is 40x30, so the detailed lines
            // and the DR-139 list trace are shown only until GX starts.
            const auto& dspControl = mm9BaseSession.memory().wii_dsp_control_trace();
            const auto& axStats = mm9BaseSession.dsp_ax_stats();
            printf("DSP %s RST %llu UNH %llu ACK %llu\n",
                   mm9BaseSession.dsp_ax_active() ? "AX" : "BOOT",
                   static_cast<unsigned long long>(dspControl.resets),
                   static_cast<unsigned long long>(dspControl.unhalts),
                   static_cast<unsigned long long>(dspControl.aid_acks));
            printf("MAIL IN %llu OUT %llu READ %llu PEND %llu\n",
                   static_cast<unsigned long long>(axStats.cpu_mails_received),
                   static_cast<unsigned long long>(axStats.dsp_mails_posted),
                   static_cast<unsigned long long>(axStats.dsp_mails_consumed),
                   static_cast<unsigned long long>(
                       axStats.dsp_mails_posted - axStats.dsp_mails_consumed +
                       (mm9BaseSession.memory().dsp_boot_mail_pending() ? 1u : 0u)));
            printf("AX LISTS %llu/%llu  TASKS %llu/%llu\n",
                   static_cast<unsigned long long>(axStats.command_lists_accepted),
                   static_cast<unsigned long long>(axStats.command_lists_rejected),
                   static_cast<unsigned long long>(axStats.task_uploads_completed),
                   static_cast<unsigned long long>(axStats.task_uploads_rejected));
            if (booting) {
                printf("REQ %08lX ERR %08lX CSR %04X\n",
                       static_cast<unsigned long>(axStats.last_cpu_mail),
                       static_cast<unsigned long>(mm9BaseSession.dsp_ax_last_error()),
                       static_cast<unsigned>(dspControl.last_value));
                constexpr uint64_t kShownStates = 7u;
                uint64_t state = dspControl.state_changes > kShownStates
                    ? dspControl.state_changes - kShownStates : 0u;
                printf("CFG");
                for (; state < dspControl.state_changes; ++state)
                    printf(" %04X", static_cast<unsigned>(
                        dspControl.states[state % dspControl.kStateCapacity]));
                printf("\n");
            }
            const std::size_t listTraceCount =
                mm9BaseSession.mm9_startup_list_trace_count();
            if (!booting) {
                const auto& dmaStats = mm9BaseSession.audio_dma_stats();
                const auto ndspStats = ndspAudioOutput.stats();
                printf("AX VOICE %llu DMA %llu PCM %llu\n",
                       static_cast<unsigned long long>(axStats.voices_mixed),
                       static_cast<unsigned long long>(dmaStats.pcm_blocks_emitted),
                       static_cast<unsigned long long>(ndspAudioOutput.queue().frames_pushed()));
                printf("NDSP QUEUED: %llu  DROPPED: %llu\n",
                       static_cast<unsigned long long>(ndspStats.buffers_queued),
                       static_cast<unsigned long long>(ndspStats.queue_dropped_frames));
            } else {
                const std::size_t visibleSamples = listTraceCount < 2u ? listTraceCount : 2u;
                for (std::size_t age = 0u; age < visibleSamples; ++age) {
                    const auto& trace = mm9BaseSession.mm9_startup_list_trace_latest(age);
                    printf("L%08lX>%08lX N=%08lX X=%08lX\n",
                           static_cast<unsigned long>(trace.pc_before),
                           static_cast<unsigned long>(trace.pc_after),
                           static_cast<unsigned long>(trace.r5),
                           static_cast<unsigned long>(trace.node_next));
                    printf("H=%08lX T=%08lX P=%08lX\n",
                           static_cast<unsigned long>(trace.root_head),
                           static_cast<unsigned long>(trace.root_tail),
                           static_cast<unsigned long>(trace.node_prev));
                    printf("C=%08lX K=%08lX/%08lX\n",
                           static_cast<unsigned long>(trace.r3),
                           static_cast<unsigned long>(trace.node_key),
                           static_cast<unsigned long>(trace.candidate_key));
                    printf("R=%08lX/%08lX CR=%08lX V=%02lX\n",
                           static_cast<unsigned long>(trace.r4_after),
                           static_cast<unsigned long>(trace.r0_after),
                           static_cast<unsigned long>(trace.cr_after),
                           static_cast<unsigned long>(trace.read_mask));
                }
            }
            if (booting) {
                // Setup traffic without draws means GXInit ran.
                const uint64_t gxBytes =
                    mm9BaseSession.gx_fifo_stats().bytes_received;
                printf("GX: %s %llu B  NO DRAWS  ST %u\n",
                       gxBytes == 0u ? "IDLE" : "SETUP",
                       static_cast<unsigned long long>(gxBytes),
                       static_cast<unsigned>(mm9BaseSession.gx_fifo_status()));
            } else {
                const auto& displayLists = mm9BaseSession.gx_display_list_stats();
                printf("GX DISPLAY LISTS: %llu\n",
                       static_cast<unsigned long long>(displayLists.calls));
                printf("GX DL BYTES: %llu  FAILURES: %llu\n",
                       static_cast<unsigned long long>(displayLists.bytes_read),
                       static_cast<unsigned long long>(displayLists.failures));
                printf("GX DL MAX DEPTH: %lu  FIFO STATUS: %u\n",
                       static_cast<unsigned long>(displayLists.max_depth),
                       static_cast<unsigned>(mm9BaseSession.gx_fifo_status()));
                const auto& bpState = mm9BaseSession.gx_bp_state();
                const auto& bpStats = bpState.stats();
                printf("GX DRAWS: %llu  GAME FRAMES: %llu\n",
                       static_cast<unsigned long long>(
                           mm9BaseSession.gx_fifo_stats().draw_commands),
                       static_cast<unsigned long long>(mm9BaseSession.gx_finishes_signalled()));
                const auto& efbStats = mm9Efb.stats();
                printf("GX EFB TRI: %llu/%llu\n",
                       static_cast<unsigned long long>(efbStats.triangles_rasterized),
                       static_cast<unsigned long long>(efbStats.triangles_submitted));
                printf("GX EFB PIXELS: %llu  SKIP VIEW: %llu\n",
                       static_cast<unsigned long long>(efbStats.shaded_pixels),
                       static_cast<unsigned long long>(efbStats.triangles_without_viewport));
                printf("GX EFB CHANGED: %llu RGB:%llu A:%llu\n",
                       static_cast<unsigned long long>(efbStats.pixels_changed),
                       static_cast<unsigned long long>(efbStats.color_pixels_changed),
                       static_cast<unsigned long long>(efbStats.alpha_pixels_changed));
                printf("GX EFB SHADE: BLACK:%llu COLOR:%llu REJECT:%llu\n",
                       static_cast<unsigned long long>(efbStats.zero_rgb_fragments),
                       static_cast<unsigned long long>(efbStats.nonzero_rgb_fragments),
                       static_cast<unsigned long long>(efbStats.shader_rejected_pixels));
                printf("GX EFB SUPPRESS: RGB:%llu A:%llu\n",
                       static_cast<unsigned long long>(efbStats.color_write_suppressed_pixels),
                       static_cast<unsigned long long>(efbStats.alpha_write_suppressed_pixels));
                const auto& bpRegisters = bpState.registers();
                printf("GX BP GEN/Z/CM0: %06lX/%06lX/%06lX\n",
                       static_cast<unsigned long>(bpRegisters[0x00u]),
                       static_cast<unsigned long>(bpRegisters[0x40u]),
                       static_cast<unsigned long>(bpRegisters[0x41u]));
                printf("GX TEV0 C/A/ORD: %06lX/%06lX/%06lX\n",
                       static_cast<unsigned long>(bpRegisters[0xC0u]),
                       static_cast<unsigned long>(bpRegisters[0xC1u]),
                       static_cast<unsigned long>(bpRegisters[0x28u]));
                printf("GX TEX SAMPLES: %llu  TEX FAIL: %llu\n",
                       static_cast<unsigned long long>(efbStats.texture_samples),
                       static_cast<unsigned long long>(efbStats.texture_failures));
                printf("GX MIP FALLBACK: %llu  LOD IGN: %llu\n",
                       static_cast<unsigned long long>(efbStats.base_level_mipmap_fallbacks),
                       static_cast<unsigned long long>(efbStats.ignored_lod_controls));
                printf("GX TEX/TEV: %lu/%lu CMP:%lu UNSUP:%llu\n",
                       static_cast<unsigned long>(bpStats.described_texture_units),
                       static_cast<unsigned long>(bpStats.active_texture_stages),
                       static_cast<unsigned long>(bpStats.compare_mode_stages),
                       static_cast<unsigned long long>(efbStats.unsupported_tev_states));
            }
            printf("COPY D%llu T%llu BAD %llu HALF %llu PAD %llu\n",
                   static_cast<unsigned long long>(mm9Efb.stats().display_copies),
                   static_cast<unsigned long long>(mm9Efb.stats().texture_copies),
                   static_cast<unsigned long long>(mm9Efb.stats().unsupported_copies +
                                                   mm9Efb.stats().copy_write_failures),
                   static_cast<unsigned long long>(mm9FramesPresented.load()),
                   static_cast<unsigned long long>(mm9BaseSession.mm9_remote_presses()));
            printf("TOP PRESENT: %s  COUNT: %llu\n",
                   gxDisplayStatusName(static_cast<double_rock::gx::GxDisplayStatus>(
                       mm9DisplayStatus.load())),
                   static_cast<unsigned long long>(mm9FramesPresented.load()));
            // No trailing newline: it would scroll a full 30-row screen.
            printf("EXIT: L+R+START+SELECT");
            fflush(stdout);

            if (dispatchFailed) {
                printf("\nRUNTIME STOPPED\n");
                printf("STEP: %s\n", NativeRuntimeSession::StepStatusName(stepStatus));
                printf("DISPATCH: %s\n", double_rock::ppc::DispatchStatusName(dispatchStatus));
                printWrapped(dispatchError, 34);
            } else if (userStopped) {
                printf("\nSTOPPED BY USER.\n");
            }
            }
            // Only the top screen is written back when a picture is shown.
            u16 consoleWidth = 0u, consoleHeight = 0u;
            u8* consolePixels = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, &consoleWidth,
                                                  &consoleHeight);
            GSPGPU_FlushDataCache(consolePixels, static_cast<u32>(consoleWidth) *
                consoleHeight * gspGetBytesPerPixel(gfxGetScreenFormat(GFX_BOTTOM)));
            mm9Service.textTicks += svcGetSystemTick() - consoleNow;
            serviceMm9Host(nullptr);
        }

        lookAtSpeed(svcGetSystemTick(), mm9GuestBlocksExecuted);

        // DR-151: rest only when the guest's clock has caught up with real
        // time. A short batch alone says nothing: every game picture has one,
        // and each used to wait up to a whole display refresh.
        if (mm9BaseSession.guest_caught_up())
        {
            const uint64_t waitStart = svcGetSystemTick();
            svcSleepThread(1000000ll);
            mm9Service.waitTicks += svcGetSystemTick() - waitStart;
        }
    }

    noteGraphics();
    noteSpeed();
    aptUnhook(&mm9GxAptHook);
    gameAway = false;
    stopSoundWorker();
    stopGxWorker();
    gxChip.Rest();
    consoleSetWindow(nullptr, 1, 1, 40, 30);
    mm9BaseSession.SetInputPoll(nullptr, nullptr);
    mm9Efb.SetYield(nullptr, nullptr);
    mm9BaseSession.SetGxQuadCallback(nullptr, nullptr);
    mm9BaseSession.SetGxTileCallback(nullptr, nullptr);
    mm9BaseSession.SetGxTriangleCallback(nullptr, nullptr);

    if (dispatchFailed) {
        char message[160];
        snprintf(message, sizeof(message), "A fault stopped the game at %08lX: %s",
                 static_cast<unsigned long>(mm9BaseSession.state().pc),
                 double_rock::ppc::DispatchStatusName(dispatchStatus));
        mm9GuestRunMessage = message;
        if (!dispatchError.empty())
            mm9GuestRunMessage += " - " + dispatchError;
    } else if (userStopped) {
        mm9GuestRunMessage = "The game is paused.";
    } else {
        mm9GuestRunMessage = "Application loop ended.";
    }
}

#if DR_COOP
static bool coopThere()
{
    return !DR_EXTERNAL_GAME || fileExists(kCoopCode);
}
#endif

static void drawMenu()
{
    double_rock::app::BottomScreen::Page page;
    page.title = kGameTitle;
    page.side = DR_VERSION;
    page.back = {"START", "Exit", KEY_START};
#if DR_EXTERNAL_GAME
    page.foot = "Double Rock Team";
    if (!filesReady || !fileExists(kDolPath) || !fileExists(kBaseTmd) || !fileExists(codeFile())) {
        page.text = "\n\5The game files are not on the SD card.\n\n"
                    "Prepare your own copy of the game on a PC with prepare_game, and copy the result to\n"
                    "\4/3ds/double-rock/games/" DR_FOLDER "/\n\nThe README explains how.";
        pages.Show(page);
        return;
    }
#else
    page.foot = "Project Double Rock";
    if (!filesReady) page.text = "\5The game files cannot be read.";
#endif
#if DR_COOP
    if (coopThere()) {
        page.rows[0] = {"A", "One player", KEY_A};
        page.rows[1] = {"Y", "Two players: parties", KEY_Y};
        page.rows[2] = {"L", "Two players nearby: host", KEY_L};
        page.rows[3] = {"R", "Two players nearby: join", KEY_R};
        page.rows[4] = {"X", "Two players, one console", KEY_X};
    } else {
        page.text = "Two players need the file games/" DR_FOLDER "/coop.drcode.";
        page.rows[0] = {"A", "Start the game", KEY_A};
    }
#else
    page.rows[0] = {"A", "Start the game", KEY_A};
#endif
    pages.Show(page);
}

#if DR_COOP
// Finds the other console. False: given up.
static bool meetPartner()
{
    using double_rock::app::CoopChoice;
    if (coopMode.is_online()) {
        bool first = coopMode.host();
        if (!coopMode.online.FindParty(first, pages)) return false;
        coopMode.choice = first ? CoopChoice::OnlineHost : CoopChoice::OnlineJoin;
        return true;
    }
    const bool host = coopMode.choice == CoopChoice::Host;
    const char* shown = "";
    for (unsigned turn = 0u; aptMainLoop(); ++turn) {
        if (pages.Keys() & KEY_B) break;
        const bool open = host ? coopMode.wireless.Host()
                               : turn % 60u != 0u ? coopMode.wireless.open()
                                                  : coopMode.wireless.Join();
        if (open && coopMode.wireless.Together()) return true;
        const char* now = coopMode.wireless.problem() != nullptr ? coopMode.wireless.problem()
                          : host ? "Waiting for the other console..."
                                 : "Looking for the other console...";
        if (now != shown) {
            shown = now;
            char text[256];
            if (coopMode.wireless.problem() != nullptr)
                snprintf(text, sizeof text, "\n\n\5%s\n(%08lX)", now, static_cast<unsigned long>(coopMode.wireless.result()));
            else
                snprintf(text, sizeof text, "\n\n\4%s\n\nThen player 1 picks the stage for both.", now);
            double_rock::app::BottomScreen::Page page;
            page.title = "TWO PLAYERS NEARBY";
            page.side = host ? "PLAYER 1" : "PLAYER 2";
            page.text = text;
            page.back = {"B", "Back", KEY_B};
            pages.Show(page);
        }
        if (host && !open) break; // told above
        gspWaitForVBlank();
    }
    if (coopMode.wireless.problem() != nullptr)
        for (unsigned i = 0u; i < 240u && aptMainLoop(); ++i) gspWaitForVBlank();
    coopMode.wireless.Close();
    return false;
}
#endif

#if DR_COOP
// Who is player 2? False: back. On two consoles player 2 says so, and the other hears it.
static bool chooseCharacter()
{
    double_rock::app::BottomScreen::Page page;
    page.title = "PLAYER 2";
    page.text = coopMode.two_consoles() ? "\n\4Who are you?\nPlayer 1 picks in the game's own menu."
                                        : "\n\4Who is player 2?\nPlayer 1 picks in the game's own menu.";
    page.rows[0] = {"A", "Mega Man", KEY_A};
    page.rows[1] = {"X", "Proto Man", KEY_X};
    if (DR_GAME == 10) page.rows[2] = {"Y", "Bass", KEY_Y};
    page.back = {"B", "Back", KEY_B};
    pages.Show(page);
    while (aptMainLoop()) {
        if (coopMode.two_consoles()) coopMode.Lobby(); // the party is not kept waiting
        const u32 pressed = pages.Keys();
        if (pressed & KEY_B) return false;
        if (pressed & (KEY_A | KEY_X | (DR_GAME == 10 ? KEY_Y : 0u))) {
            coopMode.character = (pressed & KEY_A) != 0u ? 0u : (pressed & KEY_X) != 0u ? 2u : 3u;
            return true;
        }
        gspWaitForVBlank();
    }
    return false;
}

// The extra contents this console can play, a bit for each index.
static uint32_t ownPacks()
{
    if (!mountDlc()) return 0u;
    uint32_t bits = 0u;
    for (size_t i = 0; i < dlcContentStore.content_count(); ++i) {
        const auto* const record = dlcContentStore.record_at(i);
        double_rock::cnt::ContentStore::Handle handle = 0u;
        if (record->type != 0x4001u || record->index >= 32u ||
            dlcContentStore.open(record->index, true, &handle) != double_rock::cnt::Result::Ok)
            continue;
        (void)dlcContentStore.close(handle);
        bits |= 1u << record->index;
    }
    return bits;
}

// Both players between two games. True: a game begins, on both consoles.
static const char* partyNews = "";
static bool showParty()
{
    using Party = double_rock::net::Party;
    Party& party = coopMode.party;
    const bool host = coopMode.host();
    const uint32_t packs = ownPacks();
    bool ready = true;
    char shown[720] = "?";
    while (aptMainLoop()) {
        const uint32_t now = static_cast<uint32_t>(osGetTime());
        party.SetOwn(coopMode.character, ready, packs, host ? "Player 1" : "Player 2");
        coopMode.Lobby();
        if (coopMode.PartyGone()) {
            partyNews = party.removed() ? "\5Player 1 has removed you from the party."
                        : host ? "\5Player 2 has left the party." : "\5The party has been closed.";
            return false;
        }
        const bool known = party.heard();
        const Party::Member& other = party.other();
        const uint32_t both = packs & other.content;
        if (known && party.Called()) {
            mm9BaseSession.LimitDlc(both);
            party.Follow(now);
            return true;
        }
        const u32 pressed = pages.Keys();
        if ((pressed & KEY_B) != 0u) {
            partyNews = "";
            return false;
        }
        if (host) {
            if ((pressed & KEY_A) != 0u && party.StartGame(now)) {
                mm9BaseSession.LimitDlc(both);
                return true;
            }
            if ((pressed & KEY_Y) != 0u && known) {
                party.Remove(now);
                partyNews = "\5You have removed player 2.";
                return false;
            }
        } else {
            if ((pressed & KEY_A) != 0u) ready = !ready;
            if ((pressed & KEY_X) != 0u) {
                (void)chooseCharacter();
                shown[0] = '\0';
                continue;
            }
        }
        const auto count = [](uint32_t bits) { return static_cast<unsigned>(__builtin_popcount(bits)); };
        const auto who = [](uint8_t character) { return character < 4u ? characterName(character) : ""; };
        char text[420], extra[160] = "", line[2][64];
        if (known && packs != other.content)
            snprintf(extra, sizeof extra, "\5Extra content: you have %u, the other player %u, both %u. "
                     "What only one has stays off.", count(packs), count(other.content), count(both));
        const Party::Member& second = host ? other : party.own();
        snprintf(line[0], sizeof line[0], "\4Player 1%s", host ? " (you), host" : ", host");
        if (host && !known) snprintf(line[1], sizeof line[1], "Player 2: connecting...");
        else snprintf(line[1], sizeof line[1], "\4Player 2%s: %s, %s", host ? "" : " (you)", who(second.character),
                      second.phase == Party::Phase::Game ? "still leaving the game" : second.ready ? "ready" : "not ready");
        snprintf(text, sizeof text, "%s%s%s\n%s\n%s", partyNews, *partyNews != '\0' ? "\n" : "", line[0], line[1],
                 *extra != '\0' ? extra : host ? "You pick mode and stage in the game. Player 2 starts there with you."
                                              : "You start together, where player 1 starts.");
        double_rock::app::BottomScreen::Page page;
        page.title = "PARTY";
        page.side = "2 / 2";
        page.text = text;
        page.back = {"B", host ? "Close party" : "Leave party", KEY_B};
        if (host) {
            if (party.CanStart()) page.rows[0] = {"A", "START", KEY_A};
            page.rows[party.CanStart() ? 1 : 0] = {"Y", "Remove player 2", KEY_Y};
        } else {
            page.rows[0] = {"A", ready ? "Not ready" : "Ready", KEY_A};
            page.rows[1] = {"X", "Change character", KEY_X};
        }
        char seen[720];
        snprintf(seen, sizeof seen, "%s|%d|%d", text, party.CanStart(), ready);
        if (strcmp(seen, shown) != 0) {
            strcpy(shown, seen);
            pages.Show(page);
        }
        gspWaitForVBlank();
    }
    return false;
}

static void startGame();
static void endGame();

// Everything two consoles do together, until this player goes back to the menu.
static void playInParty()
{
    using double_rock::app::CoopChoice;
    const bool online = coopMode.is_online();
    bool chosen = false;
    partyNews = "";
    while (aptMainLoop()) {
        if (!meetPartner()) break;
        coopMode.character = coopMode.host() ? double_rock::runtime::MegaCoop::kLikeFirst
                             : chosen ? coopMode.character : 0u;
        coopMode.Together();
        coopMode.party.SetOwn(coopMode.character, false, ownPacks(), coopMode.host() ? "Player 1" : "Player 2");
        if (!coopMode.host() && !chosen) chosen = chooseCharacter();
        const bool host = coopMode.host();
        while (showParty()) {
            double_rock::app::BottomScreen::Page page;
            page.title = kGameTitle;
            page.text = "\n\n\n\4Starting the game together...";
            pages.Show(page);
            startGame();
            partyNews = coopMode.PartyGone() ? "" : "\4The game has ended.";
        }
        const bool again = host && online && *partyNews != '\0'; // the party stays open for the next one
        coopMode.Close();
        if (*partyNews != '\0' && !again) {
            double_rock::app::BottomScreen::Page page;
            page.title = "PARTY";
            page.text = partyNews;
            pages.Show(page);
            for (unsigned i = 0u; i < 150u && aptMainLoop(); ++i) gspWaitForVBlank();
        }
        if (!online) break;
        coopMode.choice = again ? CoopChoice::OnlineHost : CoopChoice::OnlineJoin;
        if (!again && host) coopMode.choice = CoopChoice::OnlineJoin;
        partyNews = "";
    }
    coopMode.Close();
    coopMode.choice = CoopChoice::One;
    endGame(); // player 2 may have played without a save: never go on like that alone
}
#endif

// The next start begins at the beginning, not where the last game was left.
static void endGame()
{
    mm9BaseSession.Shutdown();
    if (mm9ContentMounted) mm9ContentStore.unmount();
    mm9ContentMounted = false;
}

static void startGame()
{
#if DR_COOP
    // Alone and together have a save each, which is read at the start.
    static bool wasCoop = false;
    const bool coop = coopMode.choice != double_rock::app::CoopChoice::One;
    if (mm9BaseSession.prepared() && coop != wasCoop) endGame();
    wasCoop = coop;
#endif
    if (!prepareMm9Base()) {
#if DR_COOP
        coopMode.Close(); // the other console is not kept waiting
#endif
        return;
    }
#if DR_COOP
    if (!coopReady) coopMode.choice = double_rock::app::CoopChoice::One;
    if (FILE* const poses = fopen("romfs:/carry-poses", "rb")) {
        mm9BaseSession.HaveCarryPoses(true); // see tools/make_carry_poses.py
        fclose(poses);
    }
    mm9BaseSession.ForgetCoopLeaving();
    coopMode.Begin(mm9BaseSession);
    runMm9Guest();
    // Back in its menus, or player 2 at the stage select: the next game can go on from
    // there. From anywhere else nobody comes back into a stage that has ended.
    const bool atRest = mm9BaseSession.coop().left_mode() || mm9BaseSession.coop().at_select();
    const bool together = coopMode.two_consoles();
    coopMode.End(mm9BaseSession);
    if (together && !atRest) endGame();
#else
    runMm9Guest();
#endif
}

static void printWrapped(const std::string& text, size_t width)
{
    size_t offset = 0;

    while (offset < text.size())
    {
        size_t end = offset + width;
        if (end > text.size())
            end = text.size();

        if (end < text.size())
        {
            size_t split = text.find_last_of(' ', end);
            if (split != std::string::npos && split > offset)
                end = split;
        }

        printf("%.*s\n", static_cast<int>(end - offset),
               text.c_str() + offset);
        offset = end;
        while (offset < text.size() && text[offset] == ' ')
            ++offset;
    }
}

// After the game: how to go on, or what went wrong.
static void drawNotice()
{
    const bool resumable = mm9BaseSession.active();
    const auto saves = mm9BaseSession.save_status();
    std::string text = "\n\4" + (mm9BaseSession.prepared() ? mm9GuestRunMessage : runtimeMessage) + "\n";
    if (saves.damaged) text += "\5The save was damaged: its backup was used.\n";
    if (saves.failed != 0u) text += "\5The save could not be written. Is the SD card full?\n";
    double_rock::app::BottomScreen::Page page;
    page.title = kGameTitle;
    page.side = DR_VERSION;
    page.text = text.c_str();
    page.rows[0] = {"A", resumable ? "Continue the game" : "Try again", KEY_A};
    page.rows[1] = {"B", "Menu", KEY_B};
    page.back = {"START", "Exit", KEY_START};
    page.rows[2] = {"X", "Details", KEY_X};
    pages.Show(page);
}

// For a report about a fault.
static void drawDetails()
{
    pages.Show({}); // no buttons under the text
    consoleClear();
    printf("BUILD: DOUBLE ROCK " DR_VERSION "\n");


    printf("PROJECT DOUBLE ROCK\n");
    printf("============================\n\n");
    printf("%s\n\n", kGameTitle);

    printf("BASE DOL: %s\n",
        filesReady && fileExists(kDolPath) ? "FOUND" : "MISSING");

    printf("DLC: %s", dlcMessage.c_str());
    if (mm9BaseSession.prepared())
        printf(", %lu OPENED BY GAME",
               static_cast<unsigned long>(mm9BaseSession.dlc_packs_opened()));
    printf("\n");
    const auto saves = mm9BaseSession.save_status();
    printf("SAVE: %lu FILES READ, %lu WRITES, %lu FAILED\n",
           static_cast<unsigned long>(saves.loaded),
           static_cast<unsigned long>(saves.stored),
           static_cast<unsigned long>(saves.failed));
    if (saves.damaged) printf("SAVE WAS DAMAGED: BACKUP USED\n");
    {
        printf("\n" DR_NAME " BASE RUNTIME:\n");
        printWrapped(runtimeMessage, 32);
        printf(DR_NAME " CNT: %s\n", mm9ContentMounted ? "MOUNTED" : "NOT MOUNTED");
        printf("C-STICK: %s  AUDIO: %s\n",
               cstickInputReady ? "ANALOG" : "DIGITAL FALLBACK",
               audioOutputReady ? "NDSP READY" : "UNAVAILABLE");
        printf("CNT HOOK BRIDGE: %s\n",
               mm9BaseSession.has_cnt_bridge() ? "REGISTERED" : "NOT REGISTERED");
        printf("RUNTIME: %s\n", mm9BaseSession.active() ? "ACTIVE" :
               (mm9BaseSession.prepared() ? "PREPARED" : "NOT PREPARED"));
        if (mm9BaseSession.prepared()) {
            printf("GUEST PC: %08lX\n",
                   static_cast<unsigned long>(mm9BaseSession.state().pc));
            printf("BLOCKS EXECUTED: %llu\n",
                   static_cast<unsigned long long>(mm9GuestBlocksExecuted));
            printf("CNT HOOK CALLS: %llu\n",
                   static_cast<unsigned long long>(mm9GuestHooksExecuted));
        }
        printf("\n");
        printWrapped(mm9GuestRunMessage, 34);
    }
    printf("\nB: RETURN\n");
}

int main()
{
    gfxInitDefault();
    osSetSpeedupEnable(true); // New 3DS: 804 MHz and L2 cache
    cstickInputReady = R_SUCCEEDED(irrstInit());
    audioOutputReady = ndspAudioOutput.Initialize();
    // Keep launcher/runtime diagnostics on the lower screen. The upper
    // screen is reserved for the guest EFB presentation path.
    PrintConsole* screen = consoleInit(GFX_BOTTOM, NULL);
    consoleSelect(screen);
    // DR-142: runtime traces go to stderr, which libctru draws on this same
    // console. Drop them so they neither cost time nor overwrite diagnostics.
    consoleDebugInit(debugDevice_NULL);

#if DR_EXTERNAL_GAME
    filesReady = true; // libctru mounts the SD card before main
#else
    filesReady = R_SUCCEEDED(romfsInit());
#endif

    bottomScreen.Begin(DR_GAME == 9);
    drawMenu();
    bool details = false;

    while (aptMainLoop())
    {
        const u32 pressedKeys = pages.Keys();

        if (details)
        {
            if (pressedKeys & (KEY_A | KEY_B | KEY_X))
            {
                details = false;
                drawNotice();
            }
        }
        else if (notice)
        {
            if (pressedKeys & KEY_X)
            {
                details = true;
                drawDetails();
            }
            else if (pressedKeys & KEY_B)
            {
                notice = false;
                drawMenu();
            }
            else if (pressedKeys & KEY_A)
            {
                startGame();
                drawNotice();
            }
        }
        else
        {
            bool start = (pressedKeys & KEY_A) != 0u;
#if DR_COOP
            using double_rock::app::CoopChoice;
            coopMode.choice = CoopChoice::One;
            if (!start && (pressedKeys & (KEY_X | KEY_Y | KEY_L | KEY_R)) != 0u && coopThere()) {
                coopMode.choice = (pressedKeys & KEY_X) != 0u ? CoopChoice::Shared
                                  : (pressedKeys & KEY_Y) != 0u ? CoopChoice::OnlineJoin
                                  : (pressedKeys & KEY_L) != 0u ? CoopChoice::Host
                                                                : CoopChoice::Join;
                if (coopMode.two_consoles()) playInParty();
                else start = chooseCharacter();
                if (!start) drawMenu();
            }
#endif
            if (start)
            {
                // Version 3.0: one press starts the game. This page is for what
                // went wrong, or for resuming after the exit buttons.
                notice = true;
                double_rock::app::BottomScreen::Page page;
                page.title = kGameTitle;
                page.text = "\n\n\n\4Starting the game...";
                pages.Show(page);
                startGame();
                drawNotice();
            }
        }

        if (pressedKeys & KEY_START)
            break;

        if (audioOutputReady)
            (void)ndspAudioOutput.Pump();

        gspWaitForVBlank();
    }

#if DR_COOP
    coopMode.Close(); // closed already, unless the menu was left in between
#endif
    gxChip.Shutdown();
    mm9BaseSession.SetAudioPcmSink(nullptr, nullptr);
    mm9BaseSession.Shutdown();
    dlcContentStore.unmount();
    if (mm9ContentMounted) {
        mm9ContentStore.unmount();
        mm9ContentMounted = false;
    }
    ndspAudioOutput.Shutdown();
    audioOutputReady = false;
    if (cstickInputReady) {
        irrstExit();
        cstickInputReady = false;
    }

#if !DR_EXTERNAL_GAME
    if (filesReady)
        romfsExit();
#endif

    gfxExit();
    return 0;
}
