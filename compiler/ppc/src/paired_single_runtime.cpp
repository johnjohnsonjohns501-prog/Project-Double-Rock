#include "double_rock/paired_single_runtime.hpp"

#include <cmath>
#include <cstring>
#include <limits>

namespace double_rock::ppc {
namespace {

double BitsToDouble(std::uint64_t bits) noexcept {
    double value{};
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}
std::uint64_t DoubleToBits(double value) noexcept {
    std::uint64_t bits{};
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}
float BitsToFloat(std::uint32_t bits) noexcept {
    float value{};
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}
std::uint32_t FloatToBits(float value) noexcept {
    std::uint32_t bits{};
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}
float Lane(std::uint64_t bits) noexcept { return static_cast<float>(BitsToDouble(bits)); }
std::uint64_t Widen(float value) noexcept { return DoubleToBits(static_cast<double>(value)); }

struct QuantRange { double lo; double hi; };
QuantRange RangeOf(QuantType type) noexcept {
    switch (type) {
    case QuantType::U8:  return {0.0, 255.0};
    case QuantType::U16: return {0.0, 65535.0};
    case QuantType::S8:  return {-128.0, 127.0};
    case QuantType::S16: return {-32768.0, 32767.0};
    default:             return {0.0, 0.0};
    }
}

struct PsqFields { bool ok; bool load; bool w; unsigned i; unsigned fr; bool indexed; };
PsqFields DecodePsq(std::uint32_t w) noexcept {
    PsqFields f{false, false, false, 0, (w >> 21) & 31u, false};
    const unsigned primary = w >> 26;
    if (primary == 56u || primary == 57u || primary == 60u || primary == 61u) {
        f.ok = true;
        f.load = primary == 56u || primary == 57u;
        f.w = (w & 0x8000u) != 0u;
        f.i = (w >> 12) & 7u;
    } else if (primary == 4u && (w & 1u) == 0u) {
        const unsigned xo6 = (w >> 1) & 63u;
        if (xo6 == 6u || xo6 == 7u || xo6 == 38u || xo6 == 39u) {
            f.ok = true;
            f.indexed = true;
            f.load = xo6 == 6u || xo6 == 38u;
            f.w = (w & 0x400u) != 0u;
            f.i = (w >> 7) & 7u;
        }
    }
    return f;
}

} // namespace

bool DecodeQuantType(std::uint32_t raw, QuantType& type) noexcept {
    switch (raw & 7u) {
    case 0: type = QuantType::Float; return true;
    case 4: type = QuantType::U8;    return true;
    case 5: type = QuantType::U16;   return true;
    case 6: type = QuantType::S8;    return true;
    case 7: type = QuantType::S16;   return true;
    default: return false; // 1-3 are reserved on Gekko
    }
}

int DecodeQuantScale(std::uint32_t raw6) noexcept {
    const int value = static_cast<int>(raw6 & 63u);
    return value >= 32 ? value - 64 : value;
}

unsigned QuantElementSize(QuantType type) noexcept {
    switch (type) {
    case QuantType::U8: case QuantType::S8: return 1u;
    case QuantType::U16: case QuantType::S16: return 2u;
    default: return 4u;
    }
}

double DequantizeElement(QuantType type, int scale, std::uint32_t raw) noexcept {
    if (type == QuantType::Float) return static_cast<double>(BitsToFloat(raw));
    double integer = 0.0;
    switch (type) {
    case QuantType::U8:  integer = static_cast<double>(raw & 0xffu); break;
    case QuantType::U16: integer = static_cast<double>(raw & 0xffffu); break;
    case QuantType::S8:  integer = static_cast<double>(static_cast<std::int8_t>(raw & 0xffu)); break;
    case QuantType::S16: integer = static_cast<double>(static_cast<std::int16_t>(raw & 0xffffu)); break;
    default: break;
    }
    return std::ldexp(integer, -scale); // value = integer * 2^-scale
}

std::uint32_t QuantizeElement(QuantType type, int scale, double value) noexcept {
    if (type == QuantType::Float)
        return FloatToBits(static_cast<float>(value));
    const QuantRange range = RangeOf(type);
    double scaled = std::ldexp(value, scale); // 2^scale * value
    if (std::isnan(scaled)) scaled = range.lo;
    if (scaled < range.lo) scaled = range.lo;
    if (scaled > range.hi) scaled = range.hi;
    const auto integer = static_cast<std::int32_t>(std::trunc(scaled));
    const std::uint32_t mask = QuantElementSize(type) == 1u ? 0xffu : 0xffffu;
    return static_cast<std::uint32_t>(integer) & mask;
}

std::uint32_t ExecutePairedQuantizedLoad(PPCState* state, std::uint32_t address,
                                         std::uint32_t guest_word,
                                         const PairedGuestMemory& memory) noexcept {
    const PsqFields f = DecodePsq(guest_word);
    if (state == nullptr || !f.ok || !f.load || memory.read == nullptr) return kPairedFaultUnsupported;
    const std::uint32_t gqr = state->gqr[f.i];
    QuantType type{};
    if (!DecodeQuantType((gqr >> 16) & 7u, type)) return kPairedFaultUnsupported;
    const int scale = DecodeQuantScale((gqr >> 24) & 63u);
    const unsigned size = QuantElementSize(type);
    std::uint32_t raw0 = 0, raw1 = 0;
    if (!memory.read(memory.context, address, size, raw0)) return kPairedFaultMemory;
    if (!f.w && !memory.read(memory.context, address + size, size, raw1)) return kPairedFaultMemory;
    // Commit only after every guest read succeeded.
    state->fpr[f.fr] = DoubleToBits(DequantizeElement(type, scale, raw0));
    state->ps1[f.fr] = f.w ? DoubleToBits(1.0) : DoubleToBits(DequantizeElement(type, scale, raw1));
    return 0u;
}

std::uint32_t ExecutePairedQuantizedStore(PPCState* state, std::uint32_t address,
                                          std::uint32_t guest_word,
                                          const PairedGuestMemory& memory) noexcept {
    const PsqFields f = DecodePsq(guest_word);
    if (state == nullptr || !f.ok || f.load || memory.write == nullptr) return kPairedFaultUnsupported;
    const std::uint32_t gqr = state->gqr[f.i];
    QuantType type{};
    if (!DecodeQuantType(gqr & 7u, type)) return kPairedFaultUnsupported;
    const int scale = DecodeQuantScale((gqr >> 8) & 63u);
    const unsigned size = QuantElementSize(type);
    const std::uint32_t raw0 = QuantizeElement(type, scale, BitsToDouble(state->fpr[f.fr]));
    if (!memory.write(memory.context, address, size, raw0)) return kPairedFaultMemory;
    if (!f.w) {
        const std::uint32_t raw1 = QuantizeElement(type, scale, BitsToDouble(state->ps1[f.fr]));
        const bool fixed_port = memory.fixed_port != nullptr &&
                                memory.fixed_port(memory.context, address);
        if (!memory.write(memory.context, fixed_port ? address : address + size, size, raw1)) return kPairedFaultMemory;
    }
    return 0u;
}

bool ExecutePairedSingleOperation(PPCState* state, std::uint32_t w) noexcept {
    if (state == nullptr || (w >> 26) != 4u || (w & 1u) != 0u) return false;
    const unsigned fd = (w >> 21) & 31u, fa = (w >> 16) & 31u;
    const unsigned fb = (w >> 11) & 31u, fc = (w >> 6) & 31u;
    constexpr std::uint64_t kSign = 0x8000000000000000ull;
    const unsigned xo5 = (w >> 1) & 31u;
    const unsigned xo10 = (w >> 1) & 0x3ffu;

    // ps_cmpu0/cmpo0 (lane 0) and ps_cmpu1/cmpo1 (lane 1). The ordered forms
    // FPSCR exception side effects are not modeled, matching scalar fcmpo.
    if ((xo10 == 0u || xo10 == 32u || xo10 == 64u || xo10 == 96u) &&
        ((w >> 21) & 3u) == 0u) {
        const unsigned bf = (w >> 23) & 7u;
        const bool second = (xo10 & 64u) != 0u;
        const float lhs = Lane(second ? state->ps1[fa] : state->fpr[fa]);
        const float rhs = Lane(second ? state->ps1[fb] : state->fpr[fb]);
        const std::uint32_t condition =
            (std::isnan(lhs) || std::isnan(rhs)) ? 1u :
            (lhs < rhs) ? 8u : (lhs > rhs) ? 4u : 2u;
        const unsigned shift = 28u - bf * 4u;
        const std::uint32_t mask = 0xFu << shift;
        state->cr = (state->cr & ~mask) | (condition << shift);
        return true;
    }

    if (xo5 == 8u || xo5 == 16u) { // X-form moves and merges operate on raw lane bits
        if (xo5 == 8u && fa != 0u) return false;
        const unsigned xo10 = (w >> 1) & 0x3ffu;
        const std::uint64_t b0 = state->fpr[fb], b1 = state->ps1[fb];
        const std::uint64_t a0 = state->fpr[fa], a1 = state->ps1[fa];
        std::uint64_t r0 = 0, r1 = 0;
        switch (xo10) {
        case 72:  r0 = b0; r1 = b1; break;                    // ps_mr
        case 40:  r0 = b0 ^ kSign; r1 = b1 ^ kSign; break;   // ps_neg
        case 264: r0 = b0 & ~kSign; r1 = b1 & ~kSign; break; // ps_abs
        case 136: r0 = b0 | kSign; r1 = b1 | kSign; break;   // ps_nabs
        case 528: r0 = a0; r1 = b0; break;                    // ps_merge00
        case 560: r0 = a0; r1 = b1; break;                    // ps_merge01
        case 592: r0 = a1; r1 = b0; break;                    // ps_merge10
        case 624: r0 = a1; r1 = b1; break;                    // ps_merge11
        default: return false;
        }
        state->fpr[fd] = r0; state->ps1[fd] = r1;
        return true;
    }

    const float a0 = Lane(state->fpr[fa]), a1 = Lane(state->ps1[fa]);
    const float b0 = Lane(state->fpr[fb]), b1 = Lane(state->ps1[fb]);
    const float c0 = Lane(state->fpr[fc]), c1 = Lane(state->ps1[fc]);
    volatile float r0 = 0.0f, r1 = 0.0f;
    switch (xo5) {
    case 18: if (fc != 0u) return false; r0 = a0 / b0; r1 = a1 / b1; break;      // ps_div
    case 20: if (fc != 0u) return false; r0 = a0 - b0; r1 = a1 - b1; break;      // ps_sub
    case 21: if (fc != 0u) return false; r0 = a0 + b0; r1 = a1 + b1; break;      // ps_add
    case 25: if (fb != 0u) return false; r0 = a0 * c0; r1 = a1 * c1; break;      // ps_mul
    case 12: if (fb != 0u) return false; r0 = a0 * c0; r1 = a1 * c0; break;      // ps_muls0
    case 13: if (fb != 0u) return false; r0 = a0 * c1; r1 = a1 * c1; break;      // ps_muls1
    case 14: r0 = std::fmaf(a0, c0, b0); r1 = std::fmaf(a1, c0, b1); break;      // ps_madds0
    case 15: r0 = std::fmaf(a0, c1, b0); r1 = std::fmaf(a1, c1, b1); break;      // ps_madds1
    case 28: r0 = std::fmaf(a0, c0, -b0); r1 = std::fmaf(a1, c1, -b1); break;    // ps_msub
    case 29: r0 = std::fmaf(a0, c0, b0); r1 = std::fmaf(a1, c1, b1); break;      // ps_madd
    case 30: r0 = -std::fmaf(a0, c0, -b0); r1 = -std::fmaf(a1, c1, -b1); break;  // ps_nmsub
    case 31: r0 = -std::fmaf(a0, c0, b0); r1 = -std::fmaf(a1, c1, b1); break;    // ps_nmadd
    case 10: r0 = a0 + b1; r1 = c1; break;                                       // ps_sum0
    case 11: r0 = c0; r1 = a0 + b1; break;                                       // ps_sum1
    case 23: { // ps_sel: lane = (FRA >= 0.0) ? FRC : FRB; NaN selects FRB
        const std::uint64_t s0 = BitsToDouble(state->fpr[fa]) >= 0.0 ? state->fpr[fc] : state->fpr[fb];
        const std::uint64_t s1 = BitsToDouble(state->ps1[fa]) >= 0.0 ? state->ps1[fc] : state->ps1[fb];
        state->fpr[fd] = s0; state->ps1[fd] = s1;
        return true;
    }
    default: return false;
    }
    state->fpr[fd] = Widen(r0);
    state->ps1[fd] = Widen(r1);
    return true;
}

void PairedSingleCallback(PPCState* state, std::uint32_t guest_word) noexcept {
    if (state == nullptr) return;
    if (!ExecutePairedSingleOperation(state, guest_word))
        state->memory_fault = kPairedFaultUnsupported;
}

bool BindPairedSingleCallback(PPCState& state, std::string& error) {
    using Callback = void (*)(PPCState*, std::uint32_t) noexcept;
    error.clear();
    if (sizeof(void*) != sizeof(std::uint32_t) || sizeof(Callback) != sizeof(std::uint32_t)) {
        error = "paired-single callback requires a 32-bit New 3DS process; refusing pointer truncation";
        return false;
    }
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(
        static_cast<Callback>(&PairedSingleCallback));
    if (address > std::numeric_limits<std::uint32_t>::max()) {
        error = "paired-single callback address does not fit the 32-bit target ABI";
        return false;
    }
    state.paired_single_callback = static_cast<std::uint32_t>(address);
    return true;
}

} // namespace double_rock::ppc
