#include "double_rock/ppc_memory_bridge.hpp"
#include "double_rock/paired_single_runtime.hpp"
#include "double_rock/scalar_fp_runtime.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <cstring>

namespace {
using LoadCallback = std::uint32_t (*)(double_rock::ppc::PPCState*, std::uint32_t) noexcept;
using StoreCallback = void (*)(double_rock::ppc::PPCState*, std::uint32_t, std::uint32_t) noexcept;
using Load8Callback = std::uint32_t (*)(double_rock::ppc::PPCState*, std::uint32_t) noexcept;
using Load16Callback = std::uint32_t (*)(double_rock::ppc::PPCState*, std::uint32_t) noexcept;
using Store8Callback = void (*)(double_rock::ppc::PPCState*, std::uint32_t, std::uint32_t) noexcept;
using Store16Callback = void (*)(double_rock::ppc::PPCState*, std::uint32_t, std::uint32_t) noexcept;
using FprMemoryCallback = void (*)(double_rock::ppc::PPCState*, std::uint32_t, std::uint32_t) noexcept;
using PsqCallback = void (*)(double_rock::ppc::PPCState*, std::uint32_t, std::uint32_t) noexcept;
using DcbzCallback = void (*)(double_rock::ppc::PPCState*, std::uint32_t) noexcept;

std::uint32_t EncodeTargetPointer(std::uintptr_t value) noexcept
{
    return static_cast<std::uint32_t>(value);
}

void RecordMemoryFault(double_rock::ppc::PPCState* state,
                       std::uint32_t address) noexcept
{
    if (!state) return;
    state->memory_fault = static_cast<std::uint32_t>(
        double_rock::runtime::PPCMemoryFault::UnmappedOrInvalidAccess);
    state->memory_fault_address = address;
}

double_rock::runtime::PpcAxPbWriteTrace g_ax_pb_write_trace{};
double_rock::runtime::PpcAxPbObjectWriteTrace g_ax_pb_object_write_trace{};
double_rock::runtime::PpcMm9FrameGateWriteTrace g_mm9_frame_gate_write_trace{};
double_rock::runtime::PpcMm9SoundStateWriteTrace g_mm9_sound_state_write_trace{};

bool g_store_traces = true;

bool GetCandidateAxPbRunningAddress(std::uint32_t address,
                                    std::uint32_t width,
                                    std::uint32_t& running_address) noexcept
{
    constexpr std::uint32_t kPbBandBegin = 0x80440000u;
    constexpr std::uint32_t kPbBandEnd = 0x80450000u;
    if (width == 0u || !g_store_traces)
        return false;

    // Match GuestMemory's Wii MEM1 alias canonicalization so PPC stores through
    // cached, uncached, or low-physical aliases all map to the same PB field.
    const std::uint32_t canonical_address =
        (address & 0x1FFFFFFFu) | 0x80000000u;
    if (canonical_address < kPbBandBegin || canonical_address >= kPbBandEnd)
        return false;

    // AXPBWii objects are 32-byte aligned and running occupies PB + 0x10..11.
    // Watch any scalar store that overlaps those two bytes, including a word
    // store beginning at PB+0x0E or a byte store to either running byte.
    const std::uint32_t pb_base = canonical_address & ~0x1Fu;
    const std::uint32_t field_begin = pb_base + 0x10u;
    const std::uint64_t store_end =
        static_cast<std::uint64_t>(canonical_address) + width;
    const std::uint64_t field_end = static_cast<std::uint64_t>(field_begin) + 2u;
    if (canonical_address >= field_end || store_end <= field_begin)
        return false;

    running_address = field_begin;
    return true;
}

void RecordAxPbRunningWrite(double_rock::ppc::PPCState* state,
                            std::uint32_t address,
                            std::uint32_t old_running,
                            std::uint32_t new_running,
                            std::uint8_t width) noexcept
{
    if (state == nullptr)
        return;

    auto& trace = g_ax_pb_write_trace;
    ++trace.writes;
    if (old_running != new_running) ++trace.changed;
    if (new_running == 1u && old_running != 1u) ++trace.set_running;
    else if (new_running == 0u && old_running != 0u) ++trace.clear_running;
    else if (new_running > 1u) ++trace.other_values;

    trace.last_pc = state->pc;
    trace.last_lr = state->lr;
    trace.last_address = address;
    trace.last_old_value = old_running;
    trace.last_new_value = new_running;
    if (old_running != new_running && trace.event_count < trace.events.size()) {
        trace.events[trace.event_count++] = {
            state->pc, state->lr, address, old_running, new_running, width};
    }
}
}

namespace double_rock::runtime {

bool ReadPPCGuestWord(const GuestMemory& memory, std::uint32_t address,
                      std::uint32_t& value) noexcept
{
    return memory.Read32(address, value);
}

bool WritePPCGuestWord(GuestMemory& memory, std::uint32_t address,
                       std::uint32_t value) noexcept
{
    return memory.Write32(address, value);
}

bool ReadPPCGuestByte(const GuestMemory& memory, std::uint32_t address,
                      std::uint32_t& value) noexcept
{
    std::uint8_t result = 0;
    if (!memory.Read8(address, result)) return false;
    value = result;
    return true;
}

bool ReadPPCGuestHalfword(const GuestMemory& memory, std::uint32_t address,
                          std::uint32_t& value) noexcept
{
    std::uint16_t result = 0;
    if (!memory.Read16(address, result)) return false;
    value = result;
    return true;
}

bool WritePPCGuestByte(GuestMemory& memory, std::uint32_t address,
                       std::uint32_t value) noexcept
{
    return memory.Write8(address, static_cast<std::uint8_t>(value));
}

bool WritePPCGuestHalfword(GuestMemory& memory, std::uint32_t address,
                           std::uint32_t value) noexcept
{
    return memory.Write16(address, static_cast<std::uint16_t>(value));
}

static std::uint64_t WidenFloat32(std::uint32_t raw) noexcept
{
    float value = 0.0f;
    std::memcpy(&value, &raw, sizeof(value));
    const double widened = static_cast<double>(value);
    std::uint64_t bits = 0;
    std::memcpy(&bits, &widened, sizeof(bits));
    return bits;
}

static std::uint32_t NarrowFloat32(std::uint64_t bits) noexcept
{
    double value = 0.0;
    std::memcpy(&value, &bits, sizeof(value));
    const float narrowed = static_cast<float>(value);
    std::uint32_t raw = 0;
    std::memcpy(&raw, &narrowed, sizeof(raw));
    return raw;
}

bool LoadPPCFloat32(const GuestMemory& memory, std::uint32_t address,
                    std::uint64_t& destination_bits) noexcept
{
    std::uint32_t raw = 0;
    if (!memory.Read32(address, raw)) return false;
    destination_bits = WidenFloat32(raw);
    return true;
}

bool LoadPPCFloat64(const GuestMemory& memory, std::uint32_t address,
                    std::uint64_t& destination_bits) noexcept
{
    std::uint64_t raw = 0;
    if (!memory.Read64(address, raw)) return false;
    destination_bits = raw;
    return true;
}

bool StorePPCFloat32(GuestMemory& memory, std::uint32_t address,
                     std::uint64_t source_bits) noexcept
{
    return memory.Write32(address, NarrowFloat32(source_bits));
}

bool StorePPCFloat64(GuestMemory& memory, std::uint32_t address,
                     std::uint64_t source_bits) noexcept
{
    return memory.Write64(address, source_bits);
}

// Version 6.0: stores that linked blocks have found to be for the graphics
// FIFO. Nonzero: a fault was recorded.
namespace {
template <std::uint32_t kLength>
std::uint32_t StoreFifo(ppc::PPCState* state, std::uint32_t value) noexcept
{
    auto* memory = reinterpret_cast<GuestMemory*>(
        static_cast<std::uintptr_t>(state->memory_context));
    if (kLength != 4u) value &= (1u << (kLength * 8u % 32u)) - 1u;
    if (memory->GatherGp(value, kLength)) return 0u;
    const std::uint32_t before = state->memory_fault;
    if (kLength == 1u) double_rock_ppc_store8(state, 0xCC008000u, value);
    else if (kLength == 2u) double_rock_ppc_store16(state, 0xCC008000u, value);
    else double_rock_ppc_store32(state, 0xCC008000u, value);
    return state->memory_fault != before ? 1u : 0u;
}
} // namespace

bool BindPPCGuestMemory(ppc::PPCState& state, GuestMemory& memory,
                        std::string& error)
{
    error.clear();
    if (sizeof(void*) != sizeof(std::uint32_t) ||
        sizeof(LoadCallback) != sizeof(std::uint32_t) ||
        sizeof(StoreCallback) != sizeof(std::uint32_t) ||
        sizeof(Load8Callback) != sizeof(std::uint32_t) ||
        sizeof(Load16Callback) != sizeof(std::uint32_t) ||
        sizeof(Store8Callback) != sizeof(std::uint32_t) ||
        sizeof(Store16Callback) != sizeof(std::uint32_t) ||
        sizeof(FprMemoryCallback) != sizeof(std::uint32_t) ||
        sizeof(DcbzCallback) != sizeof(std::uint32_t)) {
        error = "PPC generated-code callbacks require a 32-bit New 3DS process; refusing pointer truncation";
        return false;
    }

    const std::uintptr_t context_address = reinterpret_cast<std::uintptr_t>(&memory);
    const std::uintptr_t load_address = reinterpret_cast<std::uintptr_t>(&double_rock_ppc_load32);
    const std::uintptr_t store_address = reinterpret_cast<std::uintptr_t>(&double_rock_ppc_store32);
    const std::uintptr_t load8_address = reinterpret_cast<std::uintptr_t>(&double_rock_ppc_load8);
    const std::uintptr_t load16_address = reinterpret_cast<std::uintptr_t>(&double_rock_ppc_load16);
    const std::uintptr_t store8_address = reinterpret_cast<std::uintptr_t>(&double_rock_ppc_store8);
    const std::uintptr_t store16_address = reinterpret_cast<std::uintptr_t>(&double_rock_ppc_store16);
    const std::uintptr_t load_f32_address = reinterpret_cast<std::uintptr_t>(&double_rock_ppc_load_f32_to_fpr);
    const std::uintptr_t load_f64_address = reinterpret_cast<std::uintptr_t>(&double_rock_ppc_load_f64_to_fpr);
    const std::uintptr_t store_f32_address = reinterpret_cast<std::uintptr_t>(&double_rock_ppc_store_f32_from_fpr);
    const std::uintptr_t store_f64_address = reinterpret_cast<std::uintptr_t>(&double_rock_ppc_store_f64_from_fpr);
    const std::uintptr_t dcbz_address = reinterpret_cast<std::uintptr_t>(&double_rock_ppc_dcbz);
    constexpr std::uintptr_t kMax = std::numeric_limits<std::uint32_t>::max();
    if (context_address > kMax || load_address > kMax || store_address > kMax ||
        load8_address > kMax || load16_address > kMax ||
        store8_address > kMax || store16_address > kMax ||
        load_f32_address > kMax || load_f64_address > kMax ||
        store_f32_address > kMax || store_f64_address > kMax || dcbz_address > kMax) {
        error = "PPC memory callback address does not fit the 32-bit target ABI";
        return false;
    }

    // Commit only after every address has passed validation.
    state.memory_context = EncodeTargetPointer(context_address);
    // Null unless FlattenMem1 was called: such memory cannot run linked blocks.
    state.mem1 = EncodeTargetPointer(
        reinterpret_cast<std::uintptr_t>(memory.flat_mem1()));
    state.fifo8_callback = EncodeTargetPointer(reinterpret_cast<std::uintptr_t>(&StoreFifo<1u>));
    state.fifo16_callback = EncodeTargetPointer(reinterpret_cast<std::uintptr_t>(&StoreFifo<2u>));
    state.fifo32_callback = EncodeTargetPointer(reinterpret_cast<std::uintptr_t>(&StoreFifo<4u>));
    state.load32_callback = EncodeTargetPointer(load_address);
    state.store32_callback = EncodeTargetPointer(store_address);
    state.load8_callback = EncodeTargetPointer(load8_address);
    state.load16_callback = EncodeTargetPointer(load16_address);
    state.store8_callback = EncodeTargetPointer(store8_address);
    state.store16_callback = EncodeTargetPointer(store16_address);
    state.load_f32_to_fpr_callback = EncodeTargetPointer(load_f32_address);
    state.load_f64_to_fpr_callback = EncodeTargetPointer(load_f64_address);
    state.store_f32_from_fpr_callback = EncodeTargetPointer(store_f32_address);
    state.store_f64_from_fpr_callback = EncodeTargetPointer(store_f64_address);
    state.dcbz_callback = EncodeTargetPointer(dcbz_address);
    state.memory_fault = static_cast<std::uint32_t>(PPCMemoryFault::None);
    state.memory_fault_address = 0u;
    return true;
}

namespace {
struct PsqMemoryContext {
    GuestMemory* memory{};
    ppc::PPCState* state{};
};
bool PsqRead(void* context, std::uint32_t address, unsigned size, std::uint32_t& value) noexcept
{
    const auto* ctx = static_cast<const PsqMemoryContext*>(context);
    const auto* memory = ctx->memory;
    if (size == 1u) { std::uint8_t v = 0; if (!memory->Read8(address, v)) return false; value = v; return true; }
    if (size == 2u) { std::uint16_t v = 0; if (!memory->Read16(address, v)) return false; value = v; return true; }
    if (size == 4u) return memory->Read32(address, value);
    return false;
}
bool PsqWrite(void* context, std::uint32_t address, unsigned size, std::uint32_t value) noexcept
{
    auto* ctx = static_cast<PsqMemoryContext*>(context);
    auto* memory = ctx->memory;
    bool ok = false;
    if (size == 1u) ok = memory->Write8(address, static_cast<std::uint8_t>(value));
    else if (size == 2u) ok = memory->Write16(address, static_cast<std::uint16_t>(value));
    else if (size == 4u) ok = memory->Write32(address, value);
    if (ok) {
        RecordPpcAxPbObjectWrite(ctx->state, address, size, value,
            PpcAxPbStoreKind::PairedQuantized, memory);
    }
    return ok;
}
// The Wii write-gather pipe is a single port: both elements of a psq_st to
// 0xCC008000 enter the pipe in order, and element 1 is not at 0xCC008004.
bool PsqFixedPort(void*, std::uint32_t address) noexcept
{
    return address == 0xCC008000u;
}
ppc::PairedGuestMemory PsqView(PsqMemoryContext& context) noexcept
{
    return ppc::PairedGuestMemory{&context, &PsqRead, &PsqWrite, &PsqFixedPort};
}
}

std::uint32_t RunPPCPairedQuantizedLoad(ppc::PPCState& state, GuestMemory& memory,
                                        std::uint32_t address, std::uint32_t guest_word) noexcept
{
    // Version 5.0: nearly all of these save or restore plain floats.
    if ((guest_word >> 26u & ~1u) == 56u &&
        (state.gqr[guest_word >> 12u & 7u] >> 16u & 7u) == 0u) {
        const bool one = (guest_word & 0x8000u) != 0u;
        if (const std::uint8_t* p = memory.DirectLoad(address, one ? 4u : 8u)) {
            const auto word = [p](std::uint32_t at) {
                return static_cast<std::uint32_t>(p[at]) << 24u |
                       static_cast<std::uint32_t>(p[at + 1u]) << 16u |
                       static_cast<std::uint32_t>(p[at + 2u]) << 8u | p[at + 3u];
            };
            const std::uint32_t fr = guest_word >> 21u & 31u;
            state.fpr[fr] = WidenFloat32(word(0u));
            state.ps1[fr] = one ? 0x3FF0000000000000ull : WidenFloat32(word(4u));
            return 0u;
        }
        memory.RememberLoad(address);
    }
    PsqMemoryContext context{&memory, &state};
    const std::uint32_t fault = ppc::ExecutePairedQuantizedLoad(&state, address, guest_word, PsqView(context));
    if (fault != 0u) {
        state.memory_fault = fault;
        state.memory_fault_address = address;
    }
    return fault;
}

std::uint32_t RunPPCPairedQuantizedStore(ppc::PPCState& state, GuestMemory& memory,
                                         std::uint32_t address, std::uint32_t guest_word) noexcept
{
    if ((guest_word >> 26u & ~1u) == 60u && !g_store_traces &&
        (state.gqr[guest_word >> 12u & 7u] & 7u) == 0u) {
        const bool one = (guest_word & 0x8000u) != 0u;
        if (std::uint8_t* p = memory.DirectStore(address, one ? 4u : 8u)) {
            const auto put = [p](std::uint32_t at, std::uint32_t raw) {
                p[at] = static_cast<std::uint8_t>(raw >> 24u);
                p[at + 1u] = static_cast<std::uint8_t>(raw >> 16u);
                p[at + 2u] = static_cast<std::uint8_t>(raw >> 8u);
                p[at + 3u] = static_cast<std::uint8_t>(raw);
            };
            const std::uint32_t fr = guest_word >> 21u & 31u;
            put(0u, NarrowFloat32(state.fpr[fr]));
            if (!one) put(4u, NarrowFloat32(state.ps1[fr]));
            return 0u;
        }
        memory.RememberStore(address);
    }
    PsqMemoryContext context{&memory, &state};
    const std::uint32_t fault = ppc::ExecutePairedQuantizedStore(&state, address, guest_word, PsqView(context));
    if (fault != 0u) {
        state.memory_fault = fault;
        state.memory_fault_address = address;
    }
    return fault;
}

bool BindPPCFloatingRuntime(ppc::PPCState& state, GuestMemory& memory,
                            std::string& error)
{
    error.clear();
    (void)memory;
    if (sizeof(void*) != sizeof(std::uint32_t) || sizeof(PsqCallback) != sizeof(std::uint32_t)) {
        error = "PPC floating-point callbacks require a 32-bit New 3DS process; refusing pointer truncation";
        return false;
    }
    // Stage into a scratch state so a failure leaves `state` untouched.
    ppc::PPCState staged{};
    if (!ppc::BindScalarFloatArithmeticCallback(staged, error)) return false;
    if (!ppc::BindPairedSingleCallback(staged, error)) return false;
    const std::uintptr_t psq_load = reinterpret_cast<std::uintptr_t>(&double_rock_ppc_psq_load);
    const std::uintptr_t psq_store = reinterpret_cast<std::uintptr_t>(&double_rock_ppc_psq_store);
    constexpr std::uintptr_t kMax = std::numeric_limits<std::uint32_t>::max();
    if (psq_load > kMax || psq_store > kMax) {
        error = "psq callback address does not fit the 32-bit target ABI";
        return false;
    }
    state.scalar_fp_callback = staged.scalar_fp_callback;
    state.paired_single_callback = staged.paired_single_callback;
    state.psq_load_callback = EncodeTargetPointer(psq_load);
    state.psq_store_callback = EncodeTargetPointer(psq_store);
    return true;
}

std::uint32_t RunPPCDataCacheBlockZero(ppc::PPCState& state, GuestMemory& memory,
                                       std::uint32_t address) noexcept
{
    const std::uint32_t fault = memory.ZeroCacheBlock32(address)
        ? static_cast<std::uint32_t>(PPCMemoryFault::None)
        : static_cast<std::uint32_t>(PPCMemoryFault::UnmappedOrInvalidAccess);
    if (fault == 0u) {
        RecordPpcAxPbObjectWrite(&state, address & ~31u, 32u, 0u,
            PpcAxPbStoreKind::DataCacheBlockZero, &memory);
    }
    state.memory_fault = fault;
    state.memory_fault_address = fault == 0u ? 0u : address;
    return fault;
}

void ClearPPCMemoryFault(ppc::PPCState& state) noexcept
{
    state.memory_fault = static_cast<std::uint32_t>(PPCMemoryFault::None);
    state.memory_fault_address = 0u;
}

void ResetPpcAxPbWriteTrace() noexcept
{
    g_ax_pb_write_trace = PpcAxPbWriteTrace{};
}

PpcAxPbWriteTrace GetPpcAxPbWriteTrace() noexcept
{
    return g_ax_pb_write_trace;
}

void ResetPpcAxPbObjectWriteTrace() noexcept
{
    g_ax_pb_object_write_trace = PpcAxPbObjectWriteTrace{};
}

PpcAxPbObjectWriteTrace GetPpcAxPbObjectWriteTrace() noexcept
{
    return g_ax_pb_object_write_trace;
}

void ResetPpcMm9FrameGateWriteTrace() noexcept
{
    g_mm9_frame_gate_write_trace = PpcMm9FrameGateWriteTrace{};
}

PpcMm9FrameGateWriteTrace GetPpcMm9FrameGateWriteTrace() noexcept
{
    return g_mm9_frame_gate_write_trace;
}

void ResetPpcMm9SoundStateWriteTrace() noexcept
{
    g_mm9_sound_state_write_trace = PpcMm9SoundStateWriteTrace{};
}

PpcMm9SoundStateWriteTrace GetPpcMm9SoundStateWriteTrace() noexcept
{
    return g_mm9_sound_state_write_trace;
}

// DR-151: lines holding an address that the store traces watch always take the
// ordinary path, so those traces still see every store.
static bool IsWatchedLine(const ppc::PPCState& state, std::uint32_t address) noexcept
{
    if (!g_store_traces) return false;
    const std::uint32_t begin = address & ~(DirectLines::kBytes - 1u);
    const auto holds = [begin](std::uint32_t first, std::uint32_t end) {
        return begin < end && begin + DirectLines::kBytes > first;
    };
    return holds(0x802CCD60u, 0x802CCD61u) || holds(0x802DC120u, 0x802DC121u) ||
           holds(0x8038DF18u, 0x8038E035u) ||
           holds(0x80440000u, 0x80450000u) || // both AX parameter-block traces
           holds(state.gpr[13] - 0x5DE0u, state.gpr[13] - 0x5DDEu);
}

void EnablePpcStoreTraces(bool on) noexcept { g_store_traces = on; }

void RecordPpcAxPbObjectWrite(ppc::PPCState* state, std::uint32_t address,
                              std::uint32_t width, std::uint32_t value,
                              PpcAxPbStoreKind kind,
                              const GuestMemory* guest_memory) noexcept
{
    if (state == nullptr || width == 0u || !g_store_traces)
        return;

    const std::uint32_t canonical = (address & 0x1FFFFFFFu) | 0x80000000u;
    const std::uint64_t store_begin = canonical;
    const std::uint64_t store_end = store_begin + width;

    // DR-151: nearly every store misses all watched ranges; decide that with
    // a few comparisons. The bounds enclose every address tested below.
    {
        const auto near = [&](std::uint64_t begin, std::uint64_t end) {
            return store_begin < end && store_end > begin;
        };
        const std::uint32_t gates =
            ((state->gpr[13] - 0x5DE0u) & 0x1FFFFFFFu) | 0x80000000u;
        if (!near(0x802CCD60u, 0x802DC121u) &&
            !near(0x8038DF18u, 0x8038E035u) &&
            !near(PpcAxPbObjectWriteTrace::kPoolBegin,
                  PpcAxPbObjectWriteTrace::kPoolEnd) &&
            !near(gates, static_cast<std::uint64_t>(gates) + 2u))
            return;
    }

    // Observe the exact two bytes read by fn_8009DCB8's final frame gates.
    // Record after the store so the event includes the resulting guest byte.
    // Canonicalization matches Wii MEM1 cached/uncached aliases used elsewhere
    // in this bridge. The SDA base is taken from the live PPC r13 register.
    auto& frame_gate_trace = g_mm9_frame_gate_write_trace;
    constexpr std::uint32_t kFrameGateSdaOffsets[2] = {0x5DE0u, 0x5DDFu};
    for (std::uint32_t gate = 0u; gate < 2u; ++gate) {
        if (state->gpr[13] <= kFrameGateSdaOffsets[gate])
            continue;
        const std::uint32_t raw_target = state->gpr[13] - kFrameGateSdaOffsets[gate];
        const std::uint32_t target = (raw_target & 0x1FFFFFFFu) | 0x80000000u;
        if (static_cast<std::uint64_t>(target) < store_end &&
            static_cast<std::uint64_t>(target) + 1u > store_begin) {
            ++frame_gate_trace.writes;
            ++frame_gate_trace.gate_writes[gate];
            std::uint8_t observed = 0u;
            const bool readable = guest_memory != nullptr &&
                                  guest_memory->Read8(target, observed);
            if (frame_gate_trace.event_count < frame_gate_trace.events.size()) {
                frame_gate_trace.events[frame_gate_trace.event_count++] = {
                    state->pc, state->lr, state->gpr[13], address, canonical,
                    target, value, observed, static_cast<std::uint8_t>(width),
                    static_cast<std::uint8_t>(gate), kind, readable};
            } else {
                ++frame_gate_trace.event_overflow;
            }
        }
    }

    // Watch the MM9 sound-manager control bytes, sound-player metadata, and
    // the actual byte dispatched by fn_8000BFC4. Canonicalized addresses keep
    // MEM1 aliases equivalent. Events are captured after the guest store.
    constexpr std::uint32_t kSoundStateWatchAddresses[12] = {
        0x8038DF18u, // Sound-player count word.
        0x8038E01Cu, // Sound-player flags word.
        0x8038E028u, // Sound-manager loaded byte.
        0x8038E029u, // Sound-manager pending byte.
        0x8038E02Au, // Sound-manager request-enable byte.
        0x8038E02Cu, // Channel 0 ID.
        0x8038E02Eu, // Channel 1 ID.
        0x8038E030u, // Channel 2 ID.
        0x8038E032u, // Channel 3 ID.
        0x8038E034u, // Active music group ID.
        0x802DC120u, // State byte loaded by fn_8000BFC4.
        0x802CCD60u  // DR-133 candidate slot, retained for comparison.
    };
    auto& sound_state_trace = g_mm9_sound_state_write_trace;
    for (std::uint32_t watch = 0u; watch < 12u; ++watch) {
        const std::uint32_t target = kSoundStateWatchAddresses[watch];
        if (static_cast<std::uint64_t>(target) >= store_end ||
            static_cast<std::uint64_t>(target) + 1u <= store_begin)
            continue;
        ++sound_state_trace.writes;
        ++sound_state_trace.watched_writes[watch];
        std::uint8_t observed = 0u;
        const bool readable = guest_memory != nullptr &&
                              guest_memory->Read8(target, observed);
        if (sound_state_trace.event_count < sound_state_trace.events.size()) {
            sound_state_trace.events[sound_state_trace.event_count++] = {
                state->pc, state->lr, address, canonical, target, value, observed,
                static_cast<std::uint8_t>(width), static_cast<std::uint8_t>(watch),
                kind, readable};
        } else {
            ++sound_state_trace.event_overflow;
        }
    }

    auto& trace = g_ax_pb_object_write_trace;
    const std::uint64_t pool_begin = PpcAxPbObjectWriteTrace::kPoolBegin;
    const std::uint64_t pool_end = PpcAxPbObjectWriteTrace::kPoolEnd;
    if (store_begin >= pool_end || store_end <= pool_begin)
        return;

    // The retail MM9 DOL's memset byte-fill helper is at 0x80006508..
    // 0x800065B8. Its aligned word-fill loop stores at these exact PCs.
    // The wrapper at 0x800065BC saves its caller LR at 0x14(r1), keeps the
    // original destination in r31, and preserves the size/value in r5/r4.
    constexpr std::uint32_t kMm9MemsetStoreBegin = 0x80006560u;
    constexpr std::uint32_t kMm9MemsetStoreEnd = 0x80006584u;
    std::uint32_t memset_caller_lr = 0u;
    std::uint32_t memset_destination = 0u;
    std::uint32_t memset_length = 0u;
    std::uint32_t memset_fill = 0u;
    std::uint32_t memset_call_instruction = 0u;
    std::uint32_t memset_call_target = 0u;
    const bool from_mm9_memset = state->pc >= kMm9MemsetStoreBegin &&
                                 state->pc < kMm9MemsetStoreEnd;
    if (from_mm9_memset) {
        ++trace.memset_store_events;
        memset_destination = state->gpr[31];
        memset_length = state->gpr[5];
        memset_fill = state->gpr[4] & 0xFFu;
        const std::uint32_t sp = state->gpr[1];
        if (guest_memory != nullptr && sp <= 0xFFFFFFEBu &&
            guest_memory->Read32(sp + 0x14u, memset_caller_lr)) {
            if (memset_caller_lr >= 4u) {
                (void)guest_memory->Read32(memset_caller_lr - 4u,
                                           memset_call_instruction);
                const std::uint32_t instruction = memset_call_instruction;
                if ((instruction >> 26u) == 18u && (instruction & 1u) != 0u) {
                    std::int32_t displacement = static_cast<std::int32_t>(
                        instruction & 0x03FFFFFCu);
                    if ((displacement & 0x02000000) != 0)
                        displacement |= static_cast<std::int32_t>(0xFC000000u);
                    const std::uint32_t call_pc = memset_caller_lr - 4u;
                    memset_call_target = (instruction & 2u) != 0u
                        ? static_cast<std::uint32_t>(displacement)
                        : call_pc + static_cast<std::uint32_t>(displacement);
                }
            }
            if (trace.first_memset_caller_lr == 0u) {
                trace.first_memset_caller_lr = memset_caller_lr;
                trace.first_memset_destination = memset_destination;
                trace.first_memset_length = memset_length;
                trace.first_memset_fill = memset_fill;
                trace.first_memset_call_instruction = memset_call_instruction;
                trace.first_memset_call_target = memset_call_target;
            }
        } else if (guest_memory != nullptr) {
            ++trace.memset_caller_read_failures;
        }
    }

    ++trace.writes;
    switch (kind) {
    case PpcAxPbStoreKind::Scalar8: ++trace.scalar8; break;
    case PpcAxPbStoreKind::Scalar16: ++trace.scalar16; break;
    case PpcAxPbStoreKind::Scalar32: ++trace.scalar32; break;
    case PpcAxPbStoreKind::Float32: ++trace.float32; break;
    case PpcAxPbStoreKind::Float64: ++trace.float64; break;
    case PpcAxPbStoreKind::PairedQuantized: ++trace.paired_quantized; break;
    case PpcAxPbStoreKind::DataCacheBlockZero: ++trace.data_cache_block_zero; break;
    }

    const std::uint64_t overlap_begin = store_begin > pool_begin ? store_begin : pool_begin;
    const std::uint64_t overlap_end = store_end < pool_end ? store_end : pool_end;
    trace.bytes_overlapped += overlap_end - overlap_begin;

    const auto overlaps = [](std::uint64_t a0, std::uint64_t a1,
                             std::uint64_t b0, std::uint64_t b1) noexcept {
        return a0 < b1 && a1 > b0;
    };
    const std::uint32_t first_object = static_cast<std::uint32_t>(
        (overlap_begin - pool_begin) / PpcAxPbObjectWriteTrace::kPbStride);
    const std::uint32_t last_object = static_cast<std::uint32_t>(
        (overlap_end - 1u - pool_begin) / PpcAxPbObjectWriteTrace::kPbStride);
    for (std::uint32_t object = first_object;
         object <= last_object && object < trace.object_writes.size(); ++object) {
        const std::uint64_t object_begin = pool_begin +
            static_cast<std::uint64_t>(object) * PpcAxPbObjectWriteTrace::kPbStride;
        const std::uint64_t object_end = object_begin + PpcAxPbObjectWriteTrace::kPbSize;
        const std::uint64_t object_overlap_begin =
            overlap_begin > object_begin ? overlap_begin : object_begin;
        const std::uint64_t object_overlap_end =
            overlap_end < object_end ? overlap_end : object_end;
        if (object_overlap_begin >= object_overlap_end)
            continue;
        if (trace.object_writes[object]++ == 0u)
            ++trace.objects_touched;
        const std::uint32_t local_begin = static_cast<std::uint32_t>(object_overlap_begin - object_begin);
        const std::uint32_t local_end = static_cast<std::uint32_t>(object_overlap_end - object_begin);
        for (std::uint32_t byte = local_begin; byte < local_end; ++byte)
            ++trace.offset_byte_writes[byte];

        if (overlaps(object_overlap_begin, object_overlap_end, object_begin, object_begin + 0x04u))
            ++trace.next_field_writes;
        if (overlaps(object_overlap_begin, object_overlap_end, object_begin + 0x08u, object_begin + 0x0Au))
            ++trace.source_type_field_writes;
        if (overlaps(object_overlap_begin, object_overlap_end, object_begin + 0x0Cu, object_begin + 0x0Eu))
            ++trace.mix_control_field_writes;
        if (overlaps(object_overlap_begin, object_overlap_end, object_begin + 0x10u, object_begin + 0x12u))
            ++trace.running_field_writes;
        if (overlaps(object_overlap_begin, object_overlap_end, object_begin + 0x14u, object_begin + 0x16u))
            ++trace.mixer_field_writes;
        if (overlaps(object_overlap_begin, object_overlap_end, object_begin + 0x6Au, object_begin + 0x90u))
            ++trace.volume_region_writes;
    }

    const PpcAxPbObjectWriteEvent event{
        state->pc, state->lr, address, canonical, value,
        static_cast<std::uint8_t>(width), kind, memset_caller_lr,
        memset_destination, memset_length, memset_fill,
        memset_call_instruction, memset_call_target};
    if (trace.event_count < trace.events.size()) {
        trace.events[trace.event_count++] = event;
    } else {
        ++trace.event_overflow;
    }

    // Exclude only the exact retail memset word-fill loop identified by
    // DR-127. These records show later/other guest writes to PB objects,
    // including pool-link setup and any actual voice-field initialization.
    // DR-129: only the startup BSS clear (called from 800042B8) is excluded.
    // Any other use of the same memset loop on a PB is kept.
    const bool from_startup_clear =
        from_mm9_memset && memset_caller_lr == 0x800042BCu;
    if (!from_startup_clear) {
        ++trace.non_memset_writes;
        if (value != 0u)
            ++trace.non_memset_nonzero_values;
        if (kind == PpcAxPbStoreKind::DataCacheBlockZero)
            ++trace.non_memset_dcbz_writes;
        // The event list keeps memset stores from other callers, plus nonzero
        // values written outside voice-pool init (8010CA38..8010CCF0). Init
        // alone would otherwise fill the list; writer summaries keep it.
        const bool from_pool_init =
            state->pc >= 0x8010CA38u && state->pc < 0x8010CCF0u;
        if (from_mm9_memset || (value != 0u && !from_pool_init)) {
            if (trace.non_memset_event_count < trace.non_memset_events.size()) {
                trace.non_memset_events[trace.non_memset_event_count++] = event;
            } else {
                ++trace.non_memset_event_overflow;
            }
        }

        std::uint32_t writer_index = trace.non_memset_writer_count;
        for (std::uint32_t i = 0u; i < trace.non_memset_writer_count; ++i) {
            if (trace.non_memset_writers[i].pc == state->pc) {
                writer_index = i;
                break;
            }
        }
        if (writer_index == trace.non_memset_writer_count &&
            trace.non_memset_writer_count < trace.non_memset_writers.size()) {
            ++trace.non_memset_writer_count;
            auto& writer = trace.non_memset_writers[writer_index];
            writer.pc = state->pc;
            writer.lr = state->lr;
            writer.first_address = canonical;
            writer.first_value = value;
        } else if (writer_index == trace.non_memset_writer_count) {
            ++trace.non_memset_writer_overflow;
        }
        if (writer_index < trace.non_memset_writer_count) {
            auto& writer = trace.non_memset_writers[writer_index];
            ++writer.writes;
            if (value != 0u)
                ++writer.nonzero_values;
            writer.last_address = canonical;
            writer.last_value = value;
            writer.kind_mask |= 1u << static_cast<unsigned>(kind);
        }
    }
}

} // namespace double_rock::runtime

extern "C" std::uint32_t double_rock_ppc_load32(
    double_rock::ppc::PPCState* state, std::uint32_t address) noexcept
{
    if (!state || state->memory_context == 0) {
        if (state) RecordMemoryFault(state, address);
        return 0;
    }
    auto* memory = reinterpret_cast<double_rock::runtime::GuestMemory*>(
        static_cast<std::uintptr_t>(state->memory_context));
    if (const std::uint8_t* p = memory->DirectLoad(address, 4u)) {
        std::uint32_t raw;
        std::memcpy(&raw, p, 4u);
        return __builtin_bswap32(raw);
    }
    if (address >= 0xCC000000u) memory->FlushGp(); // a device register
    std::uint32_t value = 0;
    if (!double_rock::runtime::ReadPPCGuestWord(*memory, address, value)) {
        RecordMemoryFault(state, address);
        return 0;
    }
    memory->RecordExiAccess(state->pc, state->gpr, state->lr, false, address, value);
    memory->RememberLoad(address);
    return value;
}

extern "C" void double_rock_ppc_store32(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t value) noexcept
{
    if (!state || state->memory_context == 0) {
        if (state) RecordMemoryFault(state, address);
        return;
    }
    auto* memory = reinterpret_cast<double_rock::runtime::GuestMemory*>(
        static_cast<std::uintptr_t>(state->memory_context));
    if (address == 0xCC008000u) { // the graphics FIFO: no trace watches it
        if (!memory->GatherGp(value, 4u) &&
            !double_rock::runtime::WritePPCGuestWord(*memory, address, value))
            RecordMemoryFault(state, address);
        return;
    }
    if (std::uint8_t* p = memory->DirectStore(address, 4u)) {
        const std::uint32_t raw = __builtin_bswap32(value);
        std::memcpy(p, &raw, 4u);
        return;
    }
    if (address >= 0xCC000000u) memory->FlushGp(); // a device register
    std::uint32_t running_address = 0u;
    std::uint32_t old_running = 0u;
    const bool watch = GetCandidateAxPbRunningAddress(address, 4u, running_address);
    const bool old_readable = watch &&
        double_rock::runtime::ReadPPCGuestHalfword(*memory, running_address, old_running);
    if (!double_rock::runtime::WritePPCGuestWord(*memory, address, value)) {
        RecordMemoryFault(state, address);
    } else {
        if (!double_rock::runtime::IsWatchedLine(*state, address))
            memory->RememberStore(address);
        double_rock::runtime::RecordPpcAxPbObjectWrite(state, address, 4u, value,
            double_rock::runtime::PpcAxPbStoreKind::Scalar32, memory);
        if (watch) {
            std::uint32_t new_running = 0u;
            if (old_readable && double_rock::runtime::ReadPPCGuestHalfword(
                                    *memory, running_address, new_running)) {
                RecordAxPbRunningWrite(state, address, old_running, new_running, 4u);
            } else {
                ++g_ax_pb_write_trace.field_read_failures;
            }
        }
        memory->RecordExiAccess(state->pc, state->gpr, state->lr, true, address, value);
    }
}

extern "C" std::uint32_t double_rock_ppc_load8(
    double_rock::ppc::PPCState* state, std::uint32_t address) noexcept
{
    if (!state || state->memory_context == 0) {
        if (state) RecordMemoryFault(state, address);
        return 0;
    }
    auto* memory = reinterpret_cast<double_rock::runtime::GuestMemory*>(static_cast<std::uintptr_t>(state->memory_context));
    if (const std::uint8_t* p = memory->DirectLoad(address, 1u)) {
        return p[0];
    }
    if (address >= 0xCC000000u) memory->FlushGp(); // a device register
    std::uint32_t value = 0;
    if (!double_rock::runtime::ReadPPCGuestByte(*memory, address, value)) {
        RecordMemoryFault(state, address);
        return 0;
    }
    memory->RememberLoad(address);
    return value;
}

extern "C" std::uint32_t double_rock_ppc_load16(
    double_rock::ppc::PPCState* state, std::uint32_t address) noexcept
{
    if (!state || state->memory_context == 0) {
        if (state) RecordMemoryFault(state, address);
        return 0;
    }
    auto* memory = reinterpret_cast<double_rock::runtime::GuestMemory*>(static_cast<std::uintptr_t>(state->memory_context));
    if (const std::uint8_t* p = memory->DirectLoad(address, 2u)) {
        return (static_cast<std::uint32_t>(p[0]) << 8u) | p[1];
    }
    if (address >= 0xCC000000u) memory->FlushGp(); // a device register
    std::uint32_t value = 0;
    if (!double_rock::runtime::ReadPPCGuestHalfword(*memory, address, value)) {
        RecordMemoryFault(state, address);
        return 0;
    }
    memory->RememberLoad(address);
    return value;
}

extern "C" void double_rock_ppc_store8(
    double_rock::ppc::PPCState* state, std::uint32_t address, std::uint32_t value) noexcept
{
    if (!state || state->memory_context == 0) {
        if (state) RecordMemoryFault(state, address);
        return;
    }
    auto* memory = reinterpret_cast<double_rock::runtime::GuestMemory*>(static_cast<std::uintptr_t>(state->memory_context));
    if (address == 0xCC008000u) { // the graphics FIFO: no trace watches it
        if (!memory->GatherGp(value, 1u) &&
            !double_rock::runtime::WritePPCGuestByte(*memory, address, value))
            RecordMemoryFault(state, address);
        return;
    }
    if (std::uint8_t* p = memory->DirectStore(address, 1u)) {
        p[0] = static_cast<std::uint8_t>(value);
        return;
    }
    if (address >= 0xCC000000u) memory->FlushGp(); // a device register
    std::uint32_t running_address = 0u;
    std::uint32_t old_running = 0u;
    const bool watch = GetCandidateAxPbRunningAddress(address, 1u, running_address);
    const bool old_readable = watch && double_rock::runtime::ReadPPCGuestHalfword(
        *memory, running_address, old_running);
    if (!double_rock::runtime::WritePPCGuestByte(*memory, address, value)) {
        RecordMemoryFault(state, address);
    } else {
        if (!double_rock::runtime::IsWatchedLine(*state, address))
            memory->RememberStore(address);
        double_rock::runtime::RecordPpcAxPbObjectWrite(state, address, 1u, value,
            double_rock::runtime::PpcAxPbStoreKind::Scalar8, memory);
        if (watch) {
        std::uint32_t new_running = 0u;
        if (old_readable && double_rock::runtime::ReadPPCGuestHalfword(
                                *memory, running_address, new_running)) {
            RecordAxPbRunningWrite(state, address, old_running, new_running, 1u);
        } else {
            ++g_ax_pb_write_trace.field_read_failures;
        }
        }
    }
}

extern "C" void double_rock_ppc_store16(
    double_rock::ppc::PPCState* state, std::uint32_t address, std::uint32_t value) noexcept
{
    if (!state || state->memory_context == 0) {
        if (state) RecordMemoryFault(state, address);
        return;
    }
    auto* memory = reinterpret_cast<double_rock::runtime::GuestMemory*>(static_cast<std::uintptr_t>(state->memory_context));
    if (address == 0xCC008000u) { // the graphics FIFO: no trace watches it
        if (!memory->GatherGp(value, 2u) &&
            !double_rock::runtime::WritePPCGuestHalfword(*memory, address, value))
            RecordMemoryFault(state, address);
        return;
    }
    if (std::uint8_t* p = memory->DirectStore(address, 2u)) {
        p[0] = static_cast<std::uint8_t>(value >> 8u);
        p[1] = static_cast<std::uint8_t>(value);
        return;
    }
    if (address >= 0xCC000000u) memory->FlushGp(); // a device register
    std::uint32_t running_address = 0u;
    std::uint32_t old_running = 0u;
    const bool watch = GetCandidateAxPbRunningAddress(address, 2u, running_address);
    const bool old_readable = watch && double_rock::runtime::ReadPPCGuestHalfword(
        *memory, running_address, old_running);
    if (!double_rock::runtime::WritePPCGuestHalfword(*memory, address, value)) {
        RecordMemoryFault(state, address);
    } else {
        if (!double_rock::runtime::IsWatchedLine(*state, address))
            memory->RememberStore(address);
        double_rock::runtime::RecordPpcAxPbObjectWrite(state, address, 2u, value,
            double_rock::runtime::PpcAxPbStoreKind::Scalar16, memory);
        if (watch) {
        std::uint32_t new_running = 0u;
        if (old_readable && double_rock::runtime::ReadPPCGuestHalfword(
                                *memory, running_address, new_running)) {
            RecordAxPbRunningWrite(state, address, old_running, new_running, 2u);
        } else {
            ++g_ax_pb_write_trace.field_read_failures;
        }
        }
    }
}

extern "C" void double_rock_ppc_load_f32_to_fpr(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t fpr_index) noexcept
{
    if (!state || state->memory_context == 0 || fpr_index >= 32u) {
        if (state) RecordMemoryFault(state, address);
        return;
    }
    auto* memory = reinterpret_cast<double_rock::runtime::GuestMemory*>(static_cast<std::uintptr_t>(state->memory_context));
    // DR-152: floats use the same direct lines as whole words.
    if (const std::uint8_t* p = memory->DirectLoad(address, 4u)) {
        std::uint32_t raw;
        std::memcpy(&raw, p, 4u);
        raw = __builtin_bswap32(raw);
        const std::uint64_t direct = double_rock::runtime::WidenFloat32(raw);
        state->fpr[fpr_index] = direct;
        state->ps1[fpr_index] = direct;
        return;
    }
    if (address >= 0xCC000000u) memory->FlushGp(); // a device register
    std::uint64_t bits = 0;
    if (!double_rock::runtime::LoadPPCFloat32(*memory, address, bits)) {
        RecordMemoryFault(state, address);
        return;
    }
    state->fpr[fpr_index] = bits;
    memory->RememberLoad(address);
    state->ps1[fpr_index] = bits; // Gekko lfs* loads the single into both paired-single lanes
}

extern "C" void double_rock_ppc_load_f64_to_fpr(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t fpr_index) noexcept
{
    if (!state || state->memory_context == 0 || fpr_index >= 32u) {
        if (state) RecordMemoryFault(state, address);
        return;
    }
    auto* memory = reinterpret_cast<double_rock::runtime::GuestMemory*>(static_cast<std::uintptr_t>(state->memory_context));
    std::uint64_t bits = 0;
    if (!double_rock::runtime::LoadPPCFloat64(*memory, address, bits)) {
        RecordMemoryFault(state, address);
        return;
    }
    state->fpr[fpr_index] = bits;
    memory->RememberLoad(address);
}

extern "C" void double_rock_ppc_store_f32_from_fpr(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t fpr_index) noexcept
{
    if (!state || state->memory_context == 0 || fpr_index >= 32u) {
        if (state) RecordMemoryFault(state, address);
        return;
    }
    auto* memory = reinterpret_cast<double_rock::runtime::GuestMemory*>(static_cast<std::uintptr_t>(state->memory_context));
    if (address == 0xCC008000u) { // the graphics FIFO: no trace watches it
        if (!memory->GatherGp(double_rock::runtime::NarrowFloat32(state->fpr[fpr_index]), 4u) &&
            !double_rock::runtime::StorePPCFloat32(*memory, address, state->fpr[fpr_index]))
            RecordMemoryFault(state, address);
        return;
    }
    if (std::uint8_t* p = memory->DirectStore(address, 4u)) {
        const std::uint32_t raw = __builtin_bswap32(
            double_rock::runtime::NarrowFloat32(state->fpr[fpr_index]));
        std::memcpy(p, &raw, 4u);
        return;
    }
    if (address >= 0xCC000000u) memory->FlushGp(); // a device register
    if (!double_rock::runtime::StorePPCFloat32(*memory, address, state->fpr[fpr_index])) {
        RecordMemoryFault(state, address);
    } else {
        if (!double_rock::runtime::IsWatchedLine(*state, address))
            memory->RememberStore(address);
        double_rock::runtime::RecordPpcAxPbObjectWrite(state, address, 4u,
            static_cast<std::uint32_t>(state->fpr[fpr_index]),
            double_rock::runtime::PpcAxPbStoreKind::Float32, memory);
    }
}

extern "C" void double_rock_ppc_store_f64_from_fpr(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t fpr_index) noexcept
{
    if (!state || state->memory_context == 0 || fpr_index >= 32u) {
        if (state) RecordMemoryFault(state, address);
        return;
    }
    auto* memory = reinterpret_cast<double_rock::runtime::GuestMemory*>(static_cast<std::uintptr_t>(state->memory_context));
    if (!double_rock::runtime::StorePPCFloat64(*memory, address, state->fpr[fpr_index])) {
        RecordMemoryFault(state, address);
    } else {
        double_rock::runtime::RecordPpcAxPbObjectWrite(state, address, 8u,
            static_cast<std::uint32_t>(state->fpr[fpr_index]),
            double_rock::runtime::PpcAxPbStoreKind::Float64, memory);
        if (!double_rock::runtime::IsWatchedLine(*state, address))
            memory->RememberStore(address);
    }
}

extern "C" void double_rock_ppc_psq_load(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t guest_word) noexcept
{
    if (!state) return;
    if (state->memory_context == 0) {
        RecordMemoryFault(state, address);
        return;
    }
    auto* memory = reinterpret_cast<double_rock::runtime::GuestMemory*>(static_cast<std::uintptr_t>(state->memory_context));
    double_rock::runtime::RunPPCPairedQuantizedLoad(*state, *memory, address, guest_word);
}

extern "C" void double_rock_ppc_psq_store(
    double_rock::ppc::PPCState* state, std::uint32_t address,
    std::uint32_t guest_word) noexcept
{
    if (!state) return;
    if (state->memory_context == 0) {
        RecordMemoryFault(state, address);
        return;
    }
    auto* memory = reinterpret_cast<double_rock::runtime::GuestMemory*>(static_cast<std::uintptr_t>(state->memory_context));
    double_rock::runtime::RunPPCPairedQuantizedStore(*state, *memory, address, guest_word);
}

extern "C" void double_rock_ppc_dcbz(
    double_rock::ppc::PPCState* state, std::uint32_t address) noexcept
{
    if (!state || state->memory_context == 0u) {
        if (state) state->memory_fault = static_cast<std::uint32_t>(
            double_rock::runtime::PPCMemoryFault::CallbackUnavailable);
        return;
    }
    auto* memory = reinterpret_cast<double_rock::runtime::GuestMemory*>(
        static_cast<std::uintptr_t>(state->memory_context));
    double_rock::runtime::RunPPCDataCacheBlockZero(*state, *memory, address);
}
