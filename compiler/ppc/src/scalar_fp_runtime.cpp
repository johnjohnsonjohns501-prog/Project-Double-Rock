#include "double_rock/scalar_fp_runtime.hpp"

#include <cmath>
#include <cstring>
#include <limits>

namespace double_rock::ppc {
namespace {

double BitsToDouble(std::uint64_t bits) noexcept {
    double value{};
    static_assert(sizeof(value) == sizeof(bits), "binary64 size mismatch");
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

std::uint64_t DoubleToBits(double value) noexcept {
    std::uint64_t bits{};
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

double FusedMultiplyAdd(double a, double c, double b) noexcept {
    volatile double product = a * c;
    const double plain = product + b;
    // The error terms below need headroom; NaN, infinity and extreme sizes
    // take the plain result.
    const double size = std::fabs(product);
    if (!(std::fabs(a) < 1e150 && std::fabs(c) < 1e150 && std::fabs(b) < 1e290 &&
          size > 1e-250 && std::fabs(plain) < 1e290))
        return plain;
    // Exact error of the product (Dekker), then of the sum (Knuth).
    const auto high_half = [](double x) {
        volatile double scaled = x * 134217729.0; // 2^27 + 1
        volatile double rest = scaled - x;
        return static_cast<double>(scaled - rest);
    };
    const double ah = high_half(a), al = a - ah;
    const double ch = high_half(c), cl = c - ch;
    volatile double e1 = ah * ch - product;
    volatile double e2 = e1 + ah * cl;
    volatile double e3 = e2 + al * ch;
    volatile double product_error = e3 + al * cl;
    volatile double sum = product + b;
    volatile double back = sum - product;
    volatile double left = product - (sum - back);
    volatile double sum_error = left + (b - back);
    // Round to odd before the last addition, so that it rounds only once.
    volatile double error = product_error + sum_error;
    volatile double t = error - product_error;
    volatile double lost = (product_error - (error - t)) + (sum_error - t);
    std::uint64_t bits = DoubleToBits(error);
    if (lost != 0.0 && (bits & 1u) == 0u)
        bits += (lost > 0.0) == (error > 0.0) ? 1u : ~std::uint64_t{0u};
    return sum + BitsToDouble(bits);
}

} // namespace

bool ExecuteScalarFloatOperation(PPCState* state, std::uint32_t word) noexcept {
    if (state == nullptr || (word & 1u) != 0u) return false; // Rc=1 needs FPSCR -> CR1.

    const std::uint8_t primary = static_cast<std::uint8_t>(word >> 26);
    const bool single = primary == 59u;
    if (!single && primary != 63u) return false;
    const std::uint16_t xo10 = static_cast<std::uint16_t>((word >> 1) & 0x3ffu);
    const std::uint8_t xo = static_cast<std::uint8_t>(xo10 & 31u);

    if (primary == 63u && xo10 == 583u &&
        ((word >> 16) & 31u) == 0u && ((word >> 11) & 31u) == 0u) {
        // mffs exposes the 32-bit FPSCR in FPR[32:63]. FPR[0:31] is
        // architecturally undefined; preserve it for deterministic tests.
        const std::uint8_t fd = static_cast<std::uint8_t>((word >> 21) & 31u);
        state->fpr[fd] = (state->fpr[fd] & 0xffffffff00000000ull) | state->fpscr;
        return true;
    }

    if (primary == 63u && xo10 == 711u && ((word >> 16) & 1u) == 0u) {
        // Gekko has a 32-bit FPSCR. The L extension bit is ignored by this
        // 32-bit model; W=0 selects the FPR low word (bits 32:63).
        const std::uint8_t frb = static_cast<std::uint8_t>((word >> 11) & 31u);
        const std::uint8_t field_mask = static_cast<std::uint8_t>((word >> 17) & 0xffu);
        const std::uint32_t source = static_cast<std::uint32_t>(state->fpr[frb]);
        constexpr std::uint32_t kFexVxMask = 0x60000000u; // FPSCR bits 1 and 2
        for (unsigned field = 0; field < 8u; ++field) {
            const unsigned mask_bit = 7u - field;
            if ((field_mask & (1u << mask_bit)) == 0u) continue;
            const unsigned shift = 28u - 4u * field;
            const std::uint32_t field_mask32 = 0xFu << shift;
            const std::uint32_t writable = field == 0u
                ? (field_mask32 & ~kFexVxMask) : field_mask32;
            state->fpscr = (state->fpscr & ~writable) | (source & writable);
        }
        return true;
    }

    if (primary == 63u && xo10 == 38u &&
        ((word >> 16) & 31u) == 0u && ((word >> 11) & 31u) == 0u) {
        // FPSCR uses MSB-first bit numbering. FEX (1) and VX (2) are
        // exception-summary bits and cannot be explicitly set by mtfsb1.
        const unsigned bt = (word >> 21) & 31u;
        if (bt != 1u && bt != 2u)
            state->fpscr |= (std::uint32_t{1} << (31u - bt));
        return true;
    }

    if (primary == 59u && xo10 == 24u && ((word >> 16) & 31u) == 0u) {
        // fres FRT,FRB consumes and produces single-precision values. The
        // host's IEEE reciprocal is more precise than the Gekko estimate;
        // exact hardware lookup-table bits and FPSCR flags are not modeled.
        const std::uint8_t fd = static_cast<std::uint8_t>((word >> 21) & 31u);
        const std::uint8_t fb = static_cast<std::uint8_t>((word >> 11) & 31u);
        volatile float operand = static_cast<float>(BitsToDouble(state->fpr[fb]));
        volatile float result = 1.0f / operand;
        state->fpr[fd] = DoubleToBits(static_cast<double>(result));
        return true;
    }

    if (primary == 63u && ((word >> 1) & 31u) == 23u) {
        // fsel FRT,FRA,FRB,FRC: choose FRC when FRA >= 0, otherwise FRB.
        // NaN compares false and therefore selects FRB, matching the FPU rule.
        const std::uint8_t fd = static_cast<std::uint8_t>((word >> 21) & 31u);
        const std::uint8_t fa = static_cast<std::uint8_t>((word >> 16) & 31u);
        const std::uint8_t fb = static_cast<std::uint8_t>((word >> 11) & 31u);
        const std::uint8_t fc = static_cast<std::uint8_t>((word >> 6) & 31u);
        const double condition = BitsToDouble(state->fpr[fa]);
        state->fpr[fd] = condition >= 0.0 ? state->fpr[fc] : state->fpr[fb];
        return true;
    }

    if (primary == 63u && xo10 == 26u && ((word >> 16) & 31u) == 0u) {
        const std::uint8_t fd = static_cast<std::uint8_t>((word >> 21) & 31u);
        const std::uint8_t fb = static_cast<std::uint8_t>((word >> 11) & 31u);
        const double operand = BitsToDouble(state->fpr[fb]);
        // The host produces a correctly rounded reciprocal-square-root value,
        // which is within the Gekko estimate's documented error bound. Exact
        // Gekko lookup-table bit patterns and FPSCR exception updates are not
        // modeled by this stage.
        volatile double result = 1.0 / std::sqrt(operand);
        state->fpr[fd] = DoubleToBits(static_cast<double>(result));
        return true;
    }

    if (single && xo10 == 158u) { // fnmsubs FRT,FRA,FRC,FRB
        const std::uint8_t fd = static_cast<std::uint8_t>((word >> 21) & 31u);
        const std::uint8_t fa = static_cast<std::uint8_t>((word >> 16) & 31u);
        const std::uint8_t fb = static_cast<std::uint8_t>((word >> 11) & 31u);
        const std::uint8_t fc = static_cast<std::uint8_t>((word >> 6) & 31u);
        const double a = BitsToDouble(state->fpr[fa]);
        const double b = BitsToDouble(state->fpr[fb]);
        const double c = BitsToDouble(state->fpr[fc]);
        // fnmsubs computes -(A*C-B) from the FPR operands, then rounds the
        // fused result to binary32. Keep the operands double until the fused
        // operation is complete, as with the other single-result arithmetic.
        volatile double fused = std::fma(a, c, -b);
        volatile float result = static_cast<float>(-fused);
        state->fpr[fd] = DoubleToBits(static_cast<double>(result));
        return true;
    }

    if (primary == 63u && (xo10 == 0u || xo10 == 32u)) {
        if (((word >> 21) & 3u) != 0u) return false;
        const std::uint8_t bf = static_cast<std::uint8_t>((word >> 23) & 7u);
        const std::uint8_t fa = static_cast<std::uint8_t>((word >> 16) & 31u);
        const std::uint8_t fb = static_cast<std::uint8_t>((word >> 11) & 31u);
        const double lhs = BitsToDouble(state->fpr[fa]);
        const double rhs = BitsToDouble(state->fpr[fb]);
        // CR field nibble: LT=8, GT=4, EQ=2, unordered=1. The condition
        // code is updated without disturbing any other CR field.
        const std::uint32_t condition =
            (std::isnan(lhs) || std::isnan(rhs)) ? 1u :
            (lhs < rhs) ? 8u : (lhs > rhs) ? 4u : 2u;
        const unsigned shift = 28u - static_cast<unsigned>(bf) * 4u;
        const std::uint32_t mask = 0xFu << shift;
        state->cr = (state->cr & ~mask) | (condition << shift);
        // fcmpo's VXVC/FX FPSCR side effects are not modeled in this stage.
        return true;
    }

    if (primary == 63u && (xo10 == 12u || xo10 == 15u)) {
        if (((word >> 16) & 31u) != 0u) return false;
        const std::uint8_t fd = static_cast<std::uint8_t>((word >> 21) & 31u);
        const std::uint8_t fb = static_cast<std::uint8_t>((word >> 11) & 31u);
        const double value = BitsToDouble(state->fpr[fb]);
        if (xo10 == 12u) { // frsp: round to binary32, then widen into FPR storage.
            volatile float rounded = static_cast<float>(value);
            state->fpr[fd] = DoubleToBits(static_cast<double>(rounded));
            return true;
        }
        // fctiwz stores the signed, truncated integer word in bits 32-63
        // of the FPR. The upper word is architecturally undefined; keep a
        // stable 0xFFF80000 fill pattern. Out-of-range finite values saturate
        // to the signed endpoints; NaN uses the integer-indefinite word.
        std::uint32_t integer_word = 0x80000000u;
        if (std::isfinite(value)) {
            if (value > 2147483647.0) {
                integer_word = 0x7FFFFFFFu;
            } else if (value < -2147483648.0) {
                integer_word = 0x80000000u;
            } else {
                const auto signed_value = static_cast<std::int32_t>(std::trunc(value));
                integer_word = static_cast<std::uint32_t>(signed_value);
            }
        }
        state->fpr[fd] = 0xFFF8000000000000ull | integer_word;
        return true;
    }
    if (!single && xo == 29u) {
        // DR-152: fmadd FRT,FRA,FRC,FRB = FRA*FRC+FRB, rounded once.
        const auto fpr = [state, word](unsigned shift) {
            return BitsToDouble(state->fpr[(word >> shift) & 31u]);
        };
        state->fpr[(word >> 21) & 31u] =
            DoubleToBits(FusedMultiplyAdd(fpr(16), fpr(6), fpr(11)));
        return true;
    }
    if (xo != 18u && xo != 20u && xo != 21u && xo != 25u) return false;

    const std::uint8_t fd = static_cast<std::uint8_t>((word >> 21) & 31u);
    const std::uint8_t fa = static_cast<std::uint8_t>((word >> 16) & 31u);
    std::uint8_t fb = static_cast<std::uint8_t>((word >> 11) & 31u);
    if (xo == 25u) {
        // fmul/fmuls names FRC, not FRB; the FRB field is reserved.
        if (fb != 0u) return false;
        fb = static_cast<std::uint8_t>((word >> 6) & 31u);
    }

    const double left = BitsToDouble(state->fpr[fa]);
    const double right = BitsToDouble(state->fpr[fb]);

    if (single) {
        // Gekko single-result arithmetic takes the 64-bit FPR operands,
        // performs the operation, then rounds the result to binary32 before
        // widening it back into FPR storage. Do not narrow the inputs first:
        // retail code uses fsubs with the 0x43300000 integer-to-float bias,
        // where the low 32-bit integer would be lost by input narrowing.
        volatile double intermediate = 0.0;
        switch (xo) {
        case 18u: intermediate = left / right; break; // fdivs
        case 20u: intermediate = left - right; break; // fsubs
        case 21u: intermediate = left + right; break; // fadds
        case 25u: intermediate = left * right; break; // fmuls (FRC selected above)
        default: return false;
        }
        volatile float rounded = static_cast<float>(intermediate);
        state->fpr[fd] = DoubleToBits(static_cast<double>(rounded));
    } else {
        // Volatile temporaries force a binary64 result before it is written
        // back; FPSCR exception/status and non-default rounding are not modeled.
        volatile double lhs = left;
        volatile double rhs = right;
        volatile double result = 0.0;
        switch (xo) {
        case 18u: result = lhs / rhs; break; // fdiv
        case 20u: result = lhs - rhs; break; // fsub
        case 21u: result = lhs + rhs; break; // fadd
        case 25u: result = lhs * rhs; break; // fmul (FRC selected above)
        default: return false;
        }
        state->fpr[fd] = DoubleToBits(static_cast<double>(result));
    }
    return true;
}

bool ExecuteScalarFloatArithmetic(PPCState* state, std::uint32_t guest_word) noexcept {
    return ExecuteScalarFloatOperation(state, guest_word);
}

void ScalarFloatArithmeticCallback(PPCState* state, std::uint32_t guest_word) noexcept {
    if (state == nullptr) return;
    if (!ExecuteScalarFloatOperation(state, guest_word))
        state->memory_fault = 1u;
}

bool BindScalarFloatArithmeticCallback(PPCState& state, std::string& error) {
    using Callback = void (*)(PPCState*, std::uint32_t) noexcept;
    error.clear();
    if (sizeof(void*) != sizeof(std::uint32_t) || sizeof(Callback) != sizeof(std::uint32_t)) {
        error = "scalar floating-point callback requires a 32-bit New 3DS process; refusing pointer truncation";
        return false;
    }
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(
        static_cast<Callback>(&ScalarFloatArithmeticCallback));
    if (address > std::numeric_limits<std::uint32_t>::max()) {
        error = "scalar floating-point callback address does not fit the 32-bit target ABI";
        return false;
    }
    state.scalar_fp_callback = static_cast<std::uint32_t>(address);
    return true;
}

} // namespace double_rock::ppc
