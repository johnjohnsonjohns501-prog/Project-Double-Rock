#pragma once

#include "double_rock/mega_coop.hpp"
#include "double_rock/ios_devices.hpp"
#include "double_rock/ios_server.hpp"
#include "double_rock/gx_byte_ring.hpp"
#include "double_rock/gx_fifo.hpp"
#include "double_rock/gx_stream_scanner.hpp"
#include "double_rock/gx_bp_state.hpp"
#include "double_rock/gx_vertex.hpp"
#include "double_rock/wii_audio_dma.hpp"
#include "double_rock/wii_dsp_ax_hle.hpp"

#include "double_rock/cnt_content_store.hpp"
#include "double_rock/cnt_ppc_hook_bridge.hpp"
#include "double_rock/guest_memory.hpp"
#include "double_rock/recompiler.hpp"
#include "double_rock/translated_blocks.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace double_rock {
namespace runtime {

enum class NativeTitleProfile : std::uint8_t {
    Generic = 0,
    Mm9Wr9e = 1,
    Mm10Wrxe = 2 // same engine; the runtime knows both by their addresses
};

struct GxDisplayListStats {
    std::uint64_t calls{};
    std::uint64_t bytes_read{};
    std::uint64_t failures{};
    std::uint32_t max_depth{};
};

// Bounded snapshot of the MM9 sorted startup/shutdown callback list walk.
// This is diagnostic-only and never changes guest state or scheduling.
struct Mm9StartupListTraceSample {
    std::uint32_t pc_before{};
    std::uint32_t pc_after{};
    std::uint32_t lr{};
    std::uint32_t cr_before{};
    std::uint32_t cr_after{};
    std::uint32_t r0_after{};
    std::uint32_t r3{};
    std::uint32_t r4_after{};
    std::uint32_t r5{};
    std::uint32_t root_address{};
    std::uint32_t root_head{0xFFFFFFFFu};
    std::uint32_t root_tail{0xFFFFFFFFu};
    std::uint32_t node_key{0xFFFFFFFFu};
    std::uint32_t node_next{0xFFFFFFFFu};
    std::uint32_t node_prev{0xFFFFFFFFu};
    std::uint32_t candidate_key{0xFFFFFFFFu};
    std::uint32_t read_mask{};
    std::uint32_t dispatch_status{};
};

// DR-141: sampled host ticks (every 64th block), 3DS only.
extern std::uint64_t g_step_sample_ticks;
extern std::uint64_t g_dispatch_sample_ticks;
// DR-142: parts of the step outside dispatch.
extern std::uint64_t g_irq_sample_ticks;
extern std::uint64_t g_clock_sample_ticks;
extern std::uint64_t g_device_sample_ticks;

// DR-143: delivered external interrupts and the guest blocks run before the
// guest re-enables interrupts. One delivery can have several pending sources.
struct NativeInterruptStats {
    std::uint64_t delivered{};
    std::uint64_t handler_blocks{};
    std::uint64_t dsp{};
    std::uint64_t video{};
    std::uint64_t pixel_engine{};
    std::uint64_t ipc{};
};

// Multiplies by a 0.32 fixed-point ratio, carrying the fraction in `fraction`.
inline std::uint64_t ScaleHostClock(std::uint64_t elapsed, std::uint32_t ratio,
                                    std::uint32_t& fraction) noexcept {
    const std::uint64_t low =
        (elapsed & 0xFFFFFFFFu) * ratio + fraction;
    fraction = static_cast<std::uint32_t>(low);
    return (elapsed >> 32u) * ratio + (low >> 32u);
}

enum class NativeRuntimeStepStatus : std::uint8_t {
    NotPrepared = 0,
    NotActive,
    Executed,
    GuestHookExecuted,
    DispatchFailed
};

struct NativeRuntimeConfig {
    ppc::RecompileOptions recompile_options{};
    // Writable runtime-generated code arena. Use only on a platform that
    // explicitly provides a writable+executable mapping.
    std::uint8_t* executable_storage{};
    // Read-only, already executable code linked into the application .text.
    // When set, Prepare uses the AOT descriptor list below and never writes it.
    const std::uint8_t* precompiled_executable_storage{};
    const ppc::PrecompiledBlockDescriptor* precompiled_blocks{};
    std::size_t precompiled_block_count{};
    std::size_t precompiled_code_used_bytes{};
    std::uint64_t precompiled_dol_fingerprint{};
    // Version 2.0: set for an image of linked blocks, with the entries that it
    // only reaches through the dispatcher.
    bool precompiled_linked{};
    // The game for two; needs an image made with the hooks of mega_coop.hpp.
    bool coop{};
    const std::uint32_t* precompiled_no_link{};
    std::size_t precompiled_no_link_count{};
    std::uint32_t executable_base{};
    std::size_t executable_capacity{};
    ppc::InstructionCacheSync instruction_cache_sync{};
    void* instruction_cache_context{};
    NativeTitleProfile title_profile{NativeTitleProfile::Generic};
    bool enable_cnt_hooks{};
    cnt::ContentStore* content_store{};
    cnt::ContentStore* dlc_store{nullptr}; // optional
    const char* save_file{nullptr};        // optional: keeps the game's saves
    std::uint32_t stack_base{};
    std::size_t stack_size{};
    std::uint32_t initial_stack_pointer{};
    // PowerPC EABI linker bases: _SDA_BASE_ -> r13; _SDA2_BASE_ -> r2.
    std::uint32_t small_data_area_base{};
    std::uint32_t small_data_area2_base{};
};

// Owns the mapped guest image, PPC architectural state, translated-block
// table, function hooks, and optional MM9 CNT HLE bridge. Executable storage is
// supplied by the platform because the New 3DS must provide a real executable
// mapping; ordinary host memory is suitable only for preparation/tests.
struct NativeInputLatency {
    std::uint64_t presses{};
    std::uint64_t total{};
    std::uint64_t worst{};
    std::uint64_t press_clock{}; // when the latest unread press arrived
};

class NativeRuntimeSession {
public:
    struct SoundAddresses;

    NativeRuntimeSession() noexcept;
    ~NativeRuntimeSession();

    NativeRuntimeSession(const NativeRuntimeSession&) = delete;
    NativeRuntimeSession& operator=(const NativeRuntimeSession&) = delete;

    // Parses/maps the DOL, recompiles reachable code, builds/finalizes the
    // translated-block table, and optionally registers the verified MM9 WR9E
    // CNT hooks. This does not execute guest code or bind target callbacks.
    bool Prepare(const std::uint8_t* dol_bytes, std::size_t dol_size,
                 const NativeRuntimeConfig& config, std::string& error);

    // Binds 32-bit target callbacks for guest memory, integer and floating-point
    // runtimes, and PPC exceptions. This is expected to fail safely on 64-bit hosts.
    bool Activate(std::string& error);
    // Every translated entry that must be reached through the dispatcher:
    // hooks, and addresses the runtime watches. Valid after Prepare.
    std::vector<std::uint32_t> DispatcherOnlyEntries() const;
    // False when the image has no links, or was built for other hooks.
    bool links_enabled() const noexcept { return links_enabled_; }

    NativeRuntimeStepStatus RunOneBlock(ppc::DispatchStatus& dispatch_status,
                                         std::string& error);
    // DR-151: runs up to max_blocks blocks, checking devices and interrupts once.
    NativeRuntimeStepStatus RunBlocks(std::uint32_t max_blocks,
                                      ppc::DispatchStatus& dispatch_status,
                                      std::string& error);
    void Shutdown() noexcept;

    bool prepared() const noexcept { return prepared_; }
    bool active() const noexcept { return active_; }
    bool has_cnt_bridge() const noexcept { return static_cast<bool>(cnt_bridge_); }
    const gx::GxFifoStats& gx_fifo_stats() const noexcept { return gx_fifo_.stats(); }
    const gx::GxVertexDecoderStats& gx_vertex_stats() const noexcept { return gx_vertex_decoder_.stats(); }
    gx::GxVertexStatus gx_vertex_status() const noexcept { return gx_vertex_decoder_.status(); }
    void SetGxQuadCallback(void* context, gx::GxQuadCallback callback) noexcept {
        gx_vertex_decoder_.SetQuadCallback(context, callback);
    }
    void SetGxTileCallback(void* context, gx::GxTileCallback callback) noexcept {
        gx_vertex_decoder_.SetTileCallback(context, callback);
    }
    void SetGxTriangleCallback(void* context, gx::GxTriangleCallback callback) noexcept {
        gx_vertex_decoder_.SetTriangleCallback(context, callback);
    }
    gx::GxFifoStatus gx_fifo_status() const noexcept { return gx_fifo_.status(); }
    const gx::GxBpState& gx_bp_state() const noexcept { return gx_bp_state_; }
    const GxDisplayListStats& gx_display_list_stats() const noexcept {
        return gx_display_list_stats_;
    }
    void SetGxEventCallback(void* context, gx::GxEventCallback callback) noexcept {
        gx_fifo_.SetEventCallback(context, callback);
    }
    void SetGxBpEvents(const gx::GxFifo::BpSet& wanted) noexcept {
        gx_fifo_.SetBpEvents(wanted);
    }
    // Version 3.0: with a queue, graphics commands are only stored when the
    // game issues them, and whoever calls ProcessGxQueue executes them: the
    // same thread, or one other. `room` is called while the game has to wait
    // for that, and must let the other thread work (or be null, if none).
    // As on the Wii the game learns that drawing has finished when it has,
    // except that it may run ahead by `lead` finishes: memory that is still
    // needed is then guarded (GuestMemory::GuardForGx), and pictures whose
    // memory is not known are waited for.
    using GxRoomWait = void (*)(void* context) noexcept;
    bool StartGxQueue(void* context, GxRoomWait room, std::uint32_t lead) noexcept;
    struct GxQueueStats {
        std::uint64_t early{};         // finishes signalled ahead
        std::uint64_t unknown{};       // pictures that could not be
        std::uint64_t full_waits{};
        std::uint64_t guard_waits{};
        std::uint64_t guard_kept{};    // stores that did not have to
        std::uint32_t guarded_bytes{}; // last picture
        std::uint64_t restarts{};      // version 7: after an error in the stream
    };
    GxQueueStats gx_queue_stats() const noexcept;
    // The game has issued a finish that it has not been, and may not yet be, told of.
    bool gx_finish_withheld() const noexcept;
    // Only when nobody else is in ProcessGxQueue. Executes what is left.
    void StopGxQueue() noexcept;
    bool gx_queued() const noexcept { return gx_queued_; }
    // Returns the number of bytes executed, at most about max_bytes.
    std::uint32_t ProcessGxQueue(std::uint32_t max_bytes) noexcept;
    // From an event callback: let the game know of finishes seen so far now,
    // not at the end of the commands at hand.
    void ReportGxProgress() noexcept;
    // Version 7: says once more that drawing has finished, for a game that may
    // have missed it. False, and nothing is done, unless it really has.
    bool RepeatGxFinish() noexcept;
    std::uint32_t gx_queue_bytes() const noexcept { return gx_ring_.waiting(); }
    // Drawing-finished signals the game has been given.
    std::uint64_t gx_finishes_signalled() const noexcept { return gx_finishes_signalled_; }
    // Wii Remote buttons, held sideways, for a pad state. DR-144.
    static std::uint32_t WiiRemoteButtons(const WiiPadState& pad) noexcept;
    void SetWiiPadState(std::size_t port, const WiiPadState& state) noexcept;
    // DR-151: called when the game is about to read its controller.
    using InputPoll = void (*)(void* context) noexcept;
    void SetInputPoll(void* context, InputPoll poll) noexcept {
        input_poll_context_ = context;
        input_poll_ = poll;
    }
    // Two players; the second one's pad is port 1.
    void EnableCoop(bool on) noexcept {
        coop_.Enable(on && title_profile_ != NativeTitleProfile::Generic);
    }
    void SetCoopPartner(CoopPartner* partner) noexcept { coop_.SetPartner(partner); }
    void ChooseCoopCharacter(std::uint8_t character) noexcept { coop_.ChooseCharacter(character); }
    void PressCarry(std::uint32_t player) noexcept { coop_.PressCarry(player); }
    void HaveCarryPoses(bool have) noexcept { coop_.HaveCarryPoses(have); }
    const MegaCoop& coop() const noexcept { return coop_; }
    void SelectCoopWeapon(std::uint32_t player, std::uint32_t weapon) noexcept
    {
        coop_.SelectWeapon(player, weapon);
    }
    // Time from a press reaching the host to the game reading it, in host
    // clock units of HostClockFrequency() per second.
    const NativeInputLatency& input_latency() const noexcept { return input_latency_; }
    static std::uint64_t HostClockFrequency() noexcept;
    // Mixes 3 ms more from the voices of the last command list. False when that
    // is not possible at this moment.
    bool ContinueAudio() noexcept;
    // Version 5.0: ContinueAudio may be called by a thread that interrupts the
    // one running the game (same core, higher priority). `lock` and `unlock`
    // keep it out while the sound hardware is being used; they must nest.
    using SoundLock = void (*)(void* context);
    void SetSoundLock(void* context, SoundLock lock, SoundLock unlock) noexcept {
        sound_lock_context_ = context;
        sound_lock_ = lock;
        sound_unlock_ = unlock;
    }
    // True when guest time equals real time, which a slow host never reaches.
    ios::NandSaveStatus save_status() const noexcept {
        return save_status_ == nullptr ? ios::NandSaveStatus{} : *save_status_;
    }
    // DLC packs the guest has opened since Prepare.
    // Packs the game is told of, a bit for each index of its contents; the others count as
    // not there. For two consoles that do not have the same ones.
    void ForgetCoopLeaving() noexcept { coop_.ForgetLeaving(); }
    void LimitDlc(std::uint32_t indices) noexcept { dlc_allowed_ = indices; }
    std::uint32_t dlc_packs_opened() const noexcept {
        return cnt_api_ == nullptr ? 0u : cnt_api_->dlc_handles_opened();
    }
    // Guest time spent in the game's idle loop: the rest is work.
    std::uint64_t idle_guest_ticks() const noexcept { return idle_guest_ticks_; }
    struct SheetStats { std::uint64_t drawn{}, kept{}; };
    const SheetStats& sheet_stats() const noexcept { return sheet_stats_; }
    // False: finished sheets are in the game's memory, not marked as kept by the chip.
    void SetSheetsMarked(bool marked) noexcept { sheets_marked_ = marked; }
    bool guest_caught_up() const noexcept { return host_ticks_unused_ < 8u; }
    std::uint64_t blocks_executed() const noexcept { return blocks_executed_; }
    std::uint64_t hooks_executed() const noexcept { return hooks_executed_; }
    const WiiSiStats& wii_si_stats() const noexcept { return memory_.wii_si_stats(); }
    const NativeInterruptStats& interrupt_stats() const noexcept {
        return interrupt_stats_;
    }
    const ios::IosServerStats& ios_stats() const noexcept { return ios_server_.stats(); }
    void SetAudioPcmSink(void* context, audio::PcmSink sink) noexcept {
        pcm_sink_context_ = context;
        pcm_sink_ = sink;
        audio_dma_.SetPcmSink(this, sink != nullptr ? &OnAudioDmaPcm : nullptr);
        dsp_ax_hle_.SetHostOutput(context, sink);
    }
    const audio::WiiAudioDmaStats& audio_dma_stats() const noexcept {
        return audio_dma_.stats();
    }
    const audio::WiiDspAxStats& dsp_ax_stats() const noexcept {
        return dsp_ax_hle_.stats();
    }
    std::uint32_t dsp_ax_microcode_hash() const noexcept {
        return dsp_ax_hle_.microcode_hash();
    }
    bool dsp_ax_active() const noexcept { return dsp_ax_hle_.ax_active(); }
    std::uint32_t dsp_ax_last_error() const noexcept {
        return dsp_ax_hle_.last_error();
    }
    void SetGxDrawDataCallback(void* context,
                               gx::GxDrawDataCallback callback) noexcept {
        gx_draw_callback_context_ = context;
        gx_draw_callback_ = callback;
    }
    std::size_t required_executable_bytes() const noexcept { return required_executable_bytes_; }

    const ppc::PPCState& state() const noexcept { return state_; }
    ppc::PPCState& state_for_testing() noexcept { return state_; }
    const GuestMemory& memory() const noexcept { return memory_; }
    std::size_t mm9_startup_list_trace_count() const noexcept {
        return mm9_startup_list_trace_count_;
    }
    const Mm9StartupListTraceSample& mm9_startup_list_trace_latest(
        std::size_t age = 0u) const noexcept {
        const std::size_t index =
            (mm9_startup_list_trace_next_ + kMm9StartupListTraceCapacity - 1u -
             (age % kMm9StartupListTraceCapacity)) % kMm9StartupListTraceCapacity;
        return mm9_startup_list_trace_[index];
    }

    // Host-side IOS bridge hooks for the PPC-facing Wii IPC registers. These
    // expose the register protocol to a platform IOS service; they do not
    // execute IOS commands or inject PPC external exceptions by themselves.
    bool TakeWiiIpcRequest(std::uint32_t& request_address) noexcept;
    bool AcknowledgeWiiIpcRequest() noexcept;
    bool PostWiiIpcReply(std::uint32_t reply_address) noexcept;
    bool WiiIpcInterruptPending() const noexcept;
    bool WiiSiInterruptPending() const noexcept;
    const ppc::RecompileResult& compilation() const noexcept { return compilation_; }
    const ppc::TranslatedBlockTable* translated_blocks() const noexcept {
        return translated_blocks_.get();
    }
    const ppc::GuestFunctionHookTable& hooks() const noexcept { return hooks_; }

    // Public adapter used by the GX fragment pipeline to read texture bytes
    // from this session's guest address space.
    static bool ReadGuestMemoryForGx(void* context, std::uint32_t address,
                                     void* destination, std::size_t length);
    // Counterpart used by EFB-to-texture copies, whose destination registers
    // hold physical addresses.
    static bool WriteGuestMemoryForGx(void* context, std::uint32_t address,
                                      const std::uint8_t* source,
                                      std::size_t length) noexcept;
    static std::uint64_t FingerprintFnv1a64(const std::uint8_t* bytes,
                                            std::size_t size) noexcept;
    static std::size_t RequiredExecutableBytes(
        const ppc::RecompileResult& compilation) noexcept;
    static const char* StepStatusName(NativeRuntimeStepStatus status) noexcept;
    // DR-144: most guest time the block that led to `pc` may take.
    static std::uint64_t MaxTicksPerBlock(NativeTitleProfile profile,
                                          std::uint32_t pc) noexcept;
    // PATCH50: timebase ticks credited when `pc` is a verified idle-wait poll.
    static std::uint32_t IdleWaitSkipTicks(NativeTitleProfile profile,
                                           std::uint32_t pc) noexcept;
    // Emulate the validated MM9 OSExceptionVector stub copied to the low
    // 0x500 external-interrupt vector. The routine validates the DOL template
    // and installed copy before applying the stub's guest-visible context save
    // and exception-table dispatch effects.
    static bool EmulateMm9ExternalInterruptVector(
        GuestMemory& memory, ppc::PPCState& state, std::string& error);
    std::uint64_t idle_skip_ticks_total() const noexcept { return idle_skip_ticks_total_; }
    std::uint64_t mm9_remote_reads() const noexcept { return mm9_remote_reads_; }
    // Reads that handed the game at least one newly pressed button.
    std::uint64_t mm9_remote_presses() const noexcept { return mm9_remote_presses_; }
    std::uint32_t mm9_home_button_bootstraps_bypassed() const noexcept {
        return mm9_home_button_bootstraps_bypassed_;
    }

private:
    static constexpr std::size_t kMm9StartupListTraceCapacity = 4u;
    friend struct NativeRuntimeSessionTestAccess;
    static bool ValidateMm9DvdNewContextEntry(
        const GuestMemory& memory, const ppc::PPCState& state,
        std::string& error);
    static bool ReadGuestMemory(void* context, std::uint32_t address,
                                void* destination, std::size_t length);
    static bool WriteGuestMemory(void* context, std::uint32_t address,
                                 const void* source, std::size_t length);
    static bool SeedMm9DvdContextPool(GuestMemory& memory,
                                      std::string& error);
    static bool DispatchMm9DvdNewContext(ppc::PPCState& state, void* context,
                                         std::string& error);
    static bool DispatchMm9HomeButtonBootstrap(ppc::PPCState& state,
                                                void* context,
                                                std::string& error);
    static bool DispatchMm9BtaInit(ppc::PPCState& state, void* context,
                                   std::string& error);
    static bool DispatchMm9AiSrcInit(ppc::PPCState& state, void* context,
                                     std::string& error);
    static bool DispatchMm9CacheLoop(ppc::PPCState& state, void* context,
                                     std::string& error);
    static bool DispatchCoopInput(ppc::PPCState& state, void* context,
                                  std::string& error);
    static bool DispatchCoopMark(ppc::PPCState& state, void* context,
                                 std::string& error);
    static bool DispatchCoopSuit(ppc::PPCState& state, void* context,
                                 std::string& error);
    static bool DispatchMm9KpadRead(ppc::PPCState& state, void* context,
                                    std::string& error);
    static bool DispatchMm9WpadProbe(ppc::PPCState& state, void* context,
                                     std::string& error);
    static bool DispatchMm9DrawOrderLoop(ppc::PPCState& state, void* context,
                              std::string& error);
    static bool DispatchSheet(ppc::PPCState& state, void* context,
                              std::string& error);
    static bool DispatchTileLoop(ppc::PPCState& state, void* context,
                                 std::string& error);
    bool DrawLines(ppc::PPCState& state) noexcept;
    bool SendLine(const std::uint8_t* bytes, std::size_t count) noexcept;
    bool LoadPaletteRows(const ppc::PPCState& state) noexcept;
    bool DrawLayerLine(std::uint32_t objects, std::uint32_t shifts, std::uint32_t control,
                       std::uint32_t registers, std::uint32_t line) noexcept;
    bool DrawSpriteLine(std::uint32_t sprite, std::uint32_t object, std::uint32_t line,
                        std::uint32_t limit, std::uint32_t routines) noexcept;
    static bool DispatchMm9LayerLoop(ppc::PPCState& state, void* context,
                              std::string& error);
    static bool DispatchMm9SpriteLoop(ppc::PPCState& state, void* context,
                              std::string& error);
    static bool DispatchMm9PaletteLoop(ppc::PPCState& state, void* context,
                              std::string& error);
    static bool DispatchMm9SaveGprs(ppc::PPCState& state, void* context,
                              std::string& error);
    static bool DispatchMm9RestoreGprs(ppc::PPCState& state, void* context,
                              std::string& error);
    static bool DispatchMm9ByteFillLoop(ppc::PPCState& state, void* context,
                              std::string& error);
    static bool DispatchMm9HuffmanLoop(ppc::PPCState& state, void* context,
                                       std::string& error);
    static bool DispatchMm9UncompressLz(ppc::PPCState& state, void* context,
                                        std::string& error);
    static bool DispatchMm9DcZeroRange(ppc::PPCState& state, void* context,
                                       std::string& error);
    static bool DispatchMoveLoop(ppc::PPCState& state, void* context,
                                     std::string& error);
    static bool DispatchByteCopyLoop(ppc::PPCState& state, void* context,
                                     std::string& error);
    static bool DispatchVoiceOutParam(ppc::PPCState& state, void* context,
                                      std::string& error);
    static bool DispatchTrackSlots(ppc::PPCState& state, void* context,
                                   std::string& error);
    static bool DispatchVoiceSweep(ppc::PPCState& state, void* context,
                                   std::string& error);
    static bool DispatchVoicePush(ppc::PPCState& state, void* context,
                                  std::string& error);
    static bool DispatchLockMutex(ppc::PPCState& state, void* context,
                                  std::string& error);
    static bool DispatchUnlockMutex(ppc::PPCState& state, void* context,
                                    std::string& error);
    static bool DispatchDlcInit(ppc::PPCState& state, void* context,
                                std::string& error);
    static bool DispatchDlcList(ppc::PPCState& state, void* context,
                                std::string& error);
    static bool DispatchDlcCheck(ppc::PPCState& state, void* context,
                                 std::string& error);
    static bool DispatchDlcExit(ppc::PPCState& state, void* context,
                                std::string& error);
    static bool DispatchMm9AveI2cWrite(ppc::PPCState& state, void* context,
                                       std::string& error);
    static bool IsMm9InterruptHandlerTableReady(
        const GuestMemory& memory, std::uint32_t& table_base) noexcept;
    struct DeferredGuestCallback {
        std::uint32_t entry{};
        std::uint32_t result{};
        std::uint32_t argument{};
        std::uint8_t delay_blocks{};
    };
    static void OnWiiGpFifoWrite(void* context, const std::uint8_t* bytes,
                                 std::size_t length) noexcept;
    static bool OnGxDisplayList(void* context,
                                const gx::GxEvent& display_list) noexcept;
    static void OnWiiDspAudioDmaWrite(void* context, std::uint32_t address,
                                      std::uint16_t value) noexcept;
    static bool OnWiiDspAudioDmaRead(void* context, std::uint32_t address,
                                     std::uint16_t& value) noexcept;
    static void OnWiiDspMailboxWrite(void* context, std::uint32_t address,
                                     std::uint16_t value) noexcept;
    static bool OnWiiDspMailboxRead(void* context, std::uint32_t address,
                                    std::uint16_t& value) noexcept;
    static void OnGxDrawData(void* context, const gx::GxEvent& draw,
                             const std::uint8_t* bytes, std::size_t length,
                             std::size_t offset, bool final_chunk) noexcept;

    GuestMemory memory_;
    ppc::PPCState state_{};
    ppc::RecompileResult compilation_{};
    std::unique_ptr<ppc::TranslatedBlockTable> translated_blocks_;
    ppc::GuestFunctionHookTable hooks_;
    cnt::ContentStore* content_store_{};
    cnt::ContentStore* dlc_store_{nullptr};
    std::uint32_t dlc_allowed_{~0u};
    std::shared_ptr<ios::NandSaveStatus> save_status_;
    std::unique_ptr<cnt::GuestCntApi> cnt_api_;
    std::unique_ptr<cnt::CntPpcHookBridge> cnt_bridge_;
    std::size_t required_executable_bytes_{};
    bool prepared_{};
    bool active_{};
    void AdvanceGuestClock(std::uint32_t blocks) noexcept;
    std::uint32_t RunFollowingBlocks(std::uint32_t max_blocks, std::string& error);
    static void OnAudioDmaPcm(void* context, const std::int16_t* samples,
                              std::size_t frames, std::uint32_t rate) noexcept;
    std::uint64_t host_ticks_unused_{};
    std::uint64_t idle_guest_ticks_{};
    struct Sheet { std::uint32_t at{}, sum[2]{}, reused{}, seen{}; };
    std::array<Sheet, 8> sheets_{};
    std::uint32_t sheet_calls_{};
    SheetStats sheet_stats_{};
    std::array<std::uint8_t, 1024u + 132u * 64u> line_bytes_{}; // DrawLines: the largest step behind 1024
    std::size_t lines_used_{};
    bool lines_together_{};
    bool sheets_marked_{true};
    std::uint64_t blocks_executed_{};
    std::uint64_t hooks_executed_{};
    bool following_block_failed_{};
    bool linked_image_{};
    const SoundAddresses* sound_{};
    struct VoiceSeen {
        std::uint32_t voice{}, signature{}, age{};
    };
    std::array<VoiceSeen, 128> voices_seen_{};
    bool links_enabled_{};
    std::vector<std::uint32_t> no_link_entries_{};
    std::vector<ppc::LinkCacheEntry> link_cache_{};
    bool IsWatchedPc(std::uint32_t pc) const noexcept;
    void* pcm_sink_context_{};
    audio::PcmSink pcm_sink_{};
    void* input_poll_context_{};
    MegaCoop coop_{};
    InputPoll input_poll_{};
    NativeInputLatency input_latency_{};
    std::uint64_t timebase_host_anchor_ns_{};
    std::uint32_t timebase_nanosecond_remainder_{};
    std::array<Mm9StartupListTraceSample, kMm9StartupListTraceCapacity>
        mm9_startup_list_trace_{};
    std::size_t mm9_startup_list_trace_next_{};
    std::size_t mm9_startup_list_trace_count_{};
    NativeTitleProfile title_profile_{NativeTitleProfile::Generic};
    ios::IosServer ios_server_{};
    gx::GxFifo gx_fifo_{};
    gx::GxByteRing gx_ring_{};
    gx::GxByteRing gx_palettes_{}; // contents of the palette loads in gx_ring_
    bool gx_queued_{};
    void* gx_room_context_{};
    GxRoomWait gx_room_wait_{};
    // Written by the thread that executes graphics, read by the game's.
    std::atomic<std::uint32_t> gx_finishes_{};
    std::atomic<std::uint32_t> gx_tokens_{};           // counts token writes
    std::atomic<std::uint32_t> gx_token_interrupts_{};
    std::atomic<std::uint32_t> gx_token_value_{};
    std::uint32_t gx_finishes_seen_{};
    std::uint32_t gx_tokens_seen_{};
    std::uint32_t gx_token_interrupts_seen_{};
    std::uint64_t gx_finishes_signalled_{};
    void TakeGxProgress() noexcept;
    // Version 7: going on after an error, see TryGxRestart.
    std::atomic<bool> gx_failed_{false};
    std::atomic<std::uint32_t> gx_restart_{0u}, gx_restart_done_{0u};
    std::uint32_t gx_restart_at_{}, gx_restart_palettes_{}, gx_restart_finishes_{};
    std::array<std::uint32_t, 256> gx_restart_cp_{}, gx_restart_bp_{};
    std::uint32_t gx_last_write_{}; // guest time
    bool GxExecutorIdle() const noexcept;
    void TryGxRestart() noexcept;
    void RestartGxExecutor() noexcept;
    void WaitForGxExecutor() noexcept;
    std::uint32_t GxFinishesAllowed(std::uint32_t done) const noexcept;
    static void OnGxUses(void* context, std::uint32_t address, std::uint32_t bytes) noexcept;
    static void OnGxPalette(void* context, std::uint32_t address, std::uint32_t bytes) noexcept;
    static bool TakeGxPalette(void* context, std::uint32_t address, void* destination,
                              std::size_t length);
    static void OnGxDrawDoneQueued(void* context, bool known) noexcept;
    static std::uint32_t OnGxGuardWait(void* context, std::uint32_t epoch) noexcept;
    gx::GxStreamScanner gx_scanner_{};
    struct GxRange {
        std::uint32_t address{};
        std::uint32_t bytes{};
    };
    std::vector<GxRange> gx_ranges_;      // used by the picture being issued
    std::uint32_t gx_lead_{};
    std::uint32_t gx_finishes_queued_{};
    std::uint32_t gx_finishes_unknown_{}; // the last that may not be early
    GxQueueStats gx_queue_stats_{};
    void* sound_lock_context_{};
    SoundLock sound_lock_{};
    SoundLock sound_unlock_{};
    struct SoundHeld;
    std::uint32_t mm9_remote_held_{};
    std::uint64_t mm9_remote_reads_{};
    std::uint32_t mm9_remote_published_{}; // buttons at the last host sample
    std::uint32_t mm9_remote_pressed_{};   // pressed since the last guest read
    std::uint64_t mm9_remote_presses_{};
    gx::GxBpState gx_bp_state_{};
    gx::GxVertexDecoder gx_vertex_decoder_{};
    std::uint64_t gx_xf_loads_seen_{}; // loads the decoder knows of, plus one
    GxDisplayListStats gx_display_list_stats_{};
    std::uint32_t gx_display_list_depth_{};
    std::size_t gx_display_list_bytes_this_write_{};
    audio::WiiAudioDma audio_dma_{};
    audio::WiiDspAxHle dsp_ax_hle_{};
    void* gx_draw_callback_context_{};
    gx::GxDrawDataCallback gx_draw_callback_{};
    std::uint64_t idle_skip_ticks_total_{};
    std::uint32_t mm9_home_button_bootstraps_bypassed_{};
    std::deque<DeferredGuestCallback> deferred_guest_callbacks_;
    ppc::PPCState deferred_guest_callback_resume_state_{};
    bool deferred_guest_callback_active_{};
    std::uint32_t deferred_guest_callback_argument_{}; // DR_DVDTRACE
    bool mm9_interrupt_table_deferred_logged_{};
    NativeInterruptStats interrupt_stats_{};
    bool in_interrupt_handler_{};
};

} // namespace runtime
} // namespace double_rock
