#pragma once

#include "double_rock/guest_memory.hpp"
#include "double_rock/armv6k_codegen.hpp"

#include <array>
#include <cstdint>
#include <string>

namespace double_rock::runtime {

enum class PPCMemoryFault : std::uint32_t {
    None = 0,
    CallbackUnavailable = 1,
    UnmappedOrInvalidAccess = 2,
    UnsupportedInstruction = 3 // paired-single form or quantization type the runtime does not model
};

// Bind the target's 32-bit callback ABI to a GuestMemory instance. This must
// run in the 32-bit New 3DS process; host-side 64-bit tools reject the binding
// rather than truncating pointers.
bool BindPPCGuestMemory(ppc::PPCState& state, GuestMemory& memory,
                        std::string& error);

// Stage 14: bind the scalar-FP, paired-single and psq_l/psq_st callbacks.
// Requires BindPPCGuestMemory to have run for the same state. Commits only
// after every address is validated; rejected on 64-bit hosts.
bool BindPPCFloatingRuntime(ppc::PPCState& state, GuestMemory& memory,
                            std::string& error);

// Host-testable bodies of the psq callbacks. Return 0 on success or the fault
// code that was also written to state.memory_fault.
std::uint32_t RunPPCPairedQuantizedLoad(ppc::PPCState& state, GuestMemory& memory,
                                        std::uint32_t address, std::uint32_t guest_word) noexcept;
std::uint32_t RunPPCPairedQuantizedStore(ppc::PPCState& state, GuestMemory& memory,
                                         std::uint32_t address, std::uint32_t guest_word) noexcept;

// Run Gekko dcbz against the mapped guest-memory cache block. Returns the
// PPCMemoryFault code also stored in state.memory_fault (zero on success).
std::uint32_t RunPPCDataCacheBlockZero(ppc::PPCState& state, GuestMemory& memory,
                                       std::uint32_t address) noexcept;

void ClearPPCMemoryFault(ppc::PPCState& state) noexcept;

// Diagnostic-only trace for guest writes to candidate Wii AX PB running words.
// The watched MEM1 band is intentionally narrow and can be removed after the
// guest-side voice activation path has been identified.
struct PpcAxPbWriteEvent {
    std::uint32_t pc{};
    std::uint32_t lr{};
    std::uint32_t address{};
    std::uint32_t old_value{};
    std::uint32_t new_value{};
    std::uint8_t width{};
};

struct PpcAxPbWriteTrace {
    std::uint64_t writes{};
    std::uint64_t changed{};
    std::uint64_t set_running{};
    std::uint64_t clear_running{};
    std::uint64_t other_values{};
    std::uint64_t field_read_failures{};
    std::uint32_t last_pc{};
    std::uint32_t last_lr{};
    std::uint32_t last_address{};
    std::uint32_t last_old_value{};
    std::uint32_t last_new_value{};
    std::uint32_t event_count{};
    std::array<PpcAxPbWriteEvent, 256> events{};
};

// Version 3.0: the store traces below keep every store to the lines they watch
// off the direct path. They are on until a runtime turns them off.
void EnablePpcStoreTraces(bool on) noexcept;
void ResetPpcAxPbWriteTrace() noexcept;
PpcAxPbWriteTrace GetPpcAxPbWriteTrace() noexcept;

// DR-125: observe every supported guest PPC store form that overlaps the
// AX PB pool identified by the PROCESS chains in DR-124. The pool is 96
// AXPBWii records, each 0x140 bytes, at 0x804478E0..0x8044F0E0.
enum class PpcAxPbStoreKind : std::uint8_t {
    Scalar8 = 0,
    Scalar16 = 1,
    Scalar32 = 2,
    Float32 = 3,
    Float64 = 4,
    PairedQuantized = 5,
    DataCacheBlockZero = 6
};

struct PpcAxPbObjectWriteEvent {
    std::uint32_t pc{};
    std::uint32_t lr{};
    std::uint32_t address{};
    std::uint32_t canonical_address{};
    std::uint32_t value{};
    std::uint8_t width{};
    PpcAxPbStoreKind kind{PpcAxPbStoreKind::Scalar8};
    // When the store comes from the verified MM9 memset loop at 0x80006560..
    // 0x80006580, recover the original caller LR saved by its 0x800065BC
    // wrapper and retain the wrapper's destination/length/fill arguments.
    std::uint32_t memset_caller_lr{};
    std::uint32_t memset_destination{};
    std::uint32_t memset_length{};
    std::uint32_t memset_fill{};
    std::uint32_t memset_call_instruction{};
    std::uint32_t memset_call_target{};
};

struct PpcAxPbObjectWriterSummary {
    std::uint32_t pc{};
    std::uint32_t lr{};
    std::uint64_t writes{};
    std::uint64_t nonzero_values{};
    std::uint32_t first_address{};
    std::uint32_t last_address{};
    std::uint32_t first_value{};
    std::uint32_t last_value{};
    std::uint32_t kind_mask{};
};

struct PpcAxPbObjectWriteTrace {
    static constexpr std::uint32_t kPoolBegin = 0x804478E0u;
    static constexpr std::uint32_t kPoolEnd = 0x8044F0E0u;
    static constexpr std::uint32_t kPbStride = 0x140u;
    static constexpr std::uint32_t kPbCount = 96u;
    static constexpr std::uint32_t kPbSize = 0x140u;

    std::uint64_t writes{};
    std::uint64_t bytes_overlapped{};
    std::uint64_t scalar8{};
    std::uint64_t scalar16{};
    std::uint64_t scalar32{};
    std::uint64_t float32{};
    std::uint64_t float64{};
    std::uint64_t paired_quantized{};
    std::uint64_t data_cache_block_zero{};
    std::uint64_t next_field_writes{};
    std::uint64_t source_type_field_writes{};
    std::uint64_t mix_control_field_writes{};
    std::uint64_t running_field_writes{};
    std::uint64_t mixer_field_writes{};
    std::uint64_t volume_region_writes{};
    std::uint32_t objects_touched{};
    std::uint32_t event_count{};
    std::uint64_t event_overflow{};
    std::uint64_t memset_store_events{};
    std::uint64_t memset_caller_read_failures{};
    std::uint32_t first_memset_caller_lr{};
    std::uint32_t first_memset_destination{};
    std::uint32_t first_memset_length{};
    std::uint32_t first_memset_fill{};
    std::uint32_t first_memset_call_instruction{};
    std::uint32_t first_memset_call_target{};
    std::array<std::uint32_t, kPbCount> object_writes{};
    // Byte-overlap counts indexed by byte offset within a 0x140-byte PB.
    std::array<std::uint32_t, kPbSize> offset_byte_writes{};
    std::array<PpcAxPbObjectWriteEvent, 4096> events{};
    // DR-128: retain writes that do not originate in the verified startup
    // memset loop. This separates PB-specific initialization/linking from
    // the broad BSS clear that happens to contain the AX PB pool.
    std::uint64_t non_memset_writes{};
    std::uint64_t non_memset_nonzero_values{};
    std::uint64_t non_memset_dcbz_writes{};
    std::uint32_t non_memset_event_count{};
    std::uint64_t non_memset_event_overflow{};
    std::uint32_t non_memset_writer_count{};
    std::uint64_t non_memset_writer_overflow{};
    std::array<PpcAxPbObjectWriteEvent, 512> non_memset_events{};
    std::array<PpcAxPbObjectWriterSummary, 256> non_memset_writers{};
};

void ResetPpcAxPbObjectWriteTrace() noexcept;
PpcAxPbObjectWriteTrace GetPpcAxPbObjectWriteTrace() noexcept;

// DR-132: trace guest stores that overlap the two SDA bytes tested by
// fn_8009DCB8 at r13-0x5DE0 and r13-0x5DDF. These are recorded independently
// of the AX PB pool so the frame-update early-return gates can be traced to
// their actual guest writers.
struct PpcMm9FrameGateWriteEvent {
    std::uint32_t pc{};
    std::uint32_t lr{};
    std::uint32_t r13{};
    std::uint32_t address{};
    std::uint32_t canonical_address{};
    std::uint32_t watched_address{};
    std::uint32_t value{};
    std::uint8_t observed_byte{};
    std::uint8_t width{};
    std::uint8_t gate_index{};
    PpcAxPbStoreKind kind{PpcAxPbStoreKind::Scalar8};
    bool readable{};
};

struct PpcMm9FrameGateWriteTrace {
    std::uint64_t writes{};
    std::array<std::uint64_t, 2> gate_writes{};
    std::uint64_t event_overflow{};
    std::uint32_t event_count{};
    std::array<PpcMm9FrameGateWriteEvent, 256> events{};
};

void ResetPpcMm9FrameGateWriteTrace() noexcept;
PpcMm9FrameGateWriteTrace GetPpcMm9FrameGateWriteTrace() noexcept;

// DR-134: record writes to MM9's sound-manager control block and the state
// byte consumed by fn_8000BFC4. The manager fields are initialized by the
// retail startup path; the enable byte is set by music-group activation.
// The dispatcher state watch is deliberately distinct from the older
// 0x802CCD60 candidate sampled by DR-133.
struct PpcMm9SoundStateWriteEvent {
    std::uint32_t pc{};
    std::uint32_t lr{};
    std::uint32_t address{};
    std::uint32_t canonical_address{};
    std::uint32_t watched_address{};
    std::uint32_t value{};
    std::uint8_t observed_byte{};
    std::uint8_t width{};
    std::uint8_t watch_index{};
    PpcAxPbStoreKind kind{PpcAxPbStoreKind::Scalar8};
    bool readable{};
};

struct PpcMm9SoundStateWriteTrace {
    std::uint64_t writes{};
    std::array<std::uint64_t, 12> watched_writes{};
    std::uint64_t event_overflow{};
    std::uint32_t event_count{};
    std::array<PpcMm9SoundStateWriteEvent, 512> events{};
};

void ResetPpcMm9SoundStateWriteTrace() noexcept;
PpcMm9SoundStateWriteTrace GetPpcMm9SoundStateWriteTrace() noexcept;

void RecordPpcAxPbObjectWrite(ppc::PPCState* state, std::uint32_t address,
                              std::uint32_t width, std::uint32_t value,
                              PpcAxPbStoreKind kind,
                              const GuestMemory* guest_memory = nullptr) noexcept;

// Shared semantic helpers, also directly testable by host tools.
bool ReadPPCGuestWord(const GuestMemory& memory, std::uint32_t address,
                      std::uint32_t& value) noexcept;
bool WritePPCGuestWord(GuestMemory& memory, std::uint32_t address,
                       std::uint32_t value) noexcept;
bool ReadPPCGuestByte(const GuestMemory& memory, std::uint32_t address,
                      std::uint32_t& value) noexcept;
bool ReadPPCGuestHalfword(const GuestMemory& memory, std::uint32_t address,
                          std::uint32_t& value) noexcept;
bool WritePPCGuestByte(GuestMemory& memory, std::uint32_t address,
                       std::uint32_t value) noexcept;
bool WritePPCGuestHalfword(GuestMemory& memory, std::uint32_t address,
                           std::uint32_t value) noexcept;
bool LoadPPCFloat32(const GuestMemory& memory, std::uint32_t address,
                    std::uint64_t& destination_bits) noexcept;
bool LoadPPCFloat64(const GuestMemory& memory, std::uint32_t address,
                    std::uint64_t& destination_bits) noexcept;
bool StorePPCFloat32(GuestMemory& memory, std::uint32_t address,
                     std::uint64_t source_bits) noexcept;
bool StorePPCFloat64(GuestMemory& memory, std::uint32_t address,
                     std::uint64_t source_bits) noexcept;

} // namespace double_rock::runtime

extern "C" std::uint32_t double_rock_ppc_load32(
    double_rock::ppc::PPCState* state, std::uint32_t address) noexcept;
extern "C" void double_rock_ppc_store32(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t value) noexcept;

extern "C" std::uint32_t double_rock_ppc_load8(
    double_rock::ppc::PPCState* state, std::uint32_t address) noexcept;
extern "C" std::uint32_t double_rock_ppc_load16(
    double_rock::ppc::PPCState* state, std::uint32_t address) noexcept;
extern "C" void double_rock_ppc_store8(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t value) noexcept;
extern "C" void double_rock_ppc_store16(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t value) noexcept;

extern "C" void double_rock_ppc_load_f32_to_fpr(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t fpr_index) noexcept;
extern "C" void double_rock_ppc_load_f64_to_fpr(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t fpr_index) noexcept;
extern "C" void double_rock_ppc_store_f32_from_fpr(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t fpr_index) noexcept;
extern "C" void double_rock_ppc_store_f64_from_fpr(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t fpr_index) noexcept;

extern "C" void double_rock_ppc_psq_load(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t guest_word) noexcept;
extern "C" void double_rock_ppc_psq_store(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t guest_word) noexcept;
extern "C" void double_rock_ppc_dcbz(
    double_rock::ppc::PPCState* state, std::uint32_t address) noexcept;
