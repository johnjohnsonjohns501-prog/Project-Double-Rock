#include <random>
#include "double_rock/scalar_fp_runtime.hpp"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>

using namespace double_rock::ppc;
namespace {
int failures = 0;
void Check(bool ok, const char* label) {
    if (!ok) { ++failures; std::cerr << "FAIL: " << label << '\n'; }
}
std::uint64_t ToBits(double value) {
    std::uint64_t bits{};
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}
double FromBits(std::uint64_t bits) {
    double value{};
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}
std::uint32_t AForm(unsigned primary, unsigned fd, unsigned fa,
                    unsigned fb, unsigned fc, unsigned xo5, bool rc = false) {
    return (primary << 26) | (fd << 21) | (fa << 16) | (fb << 11) |
           (fc << 6) | (xo5 << 1) | (rc ? 1u : 0u);
}
std::uint32_t CompareForm(unsigned primary, unsigned bf, unsigned fa,
                          unsigned fb, unsigned xo10) {
    return (primary << 26) | (bf << 23) | (fa << 16) | (fb << 11) | (xo10 << 1);
}
std::uint32_t UnaryForm(unsigned fd, unsigned fb, unsigned xo10) {
    return (63u << 26) | (fd << 21) | (fb << 11) | (xo10 << 1);
}
}

int main() {
    PPCState state{};
    // Stage 17: FPSCR transfers and bit handling.
    state.fpscr = 0xA5C3F00Fu;
    state.fpr[31] = 0x1122334455667788ull;
    Check(ExecuteScalarFloatOperation(&state, 0xFFE0048Eu) &&
          state.fpr[31] == 0x11223344A5C3F00Full,
          "mffs transfers FPSCR into the low FPR word and preserves the undefined upper word");
    state.fpscr = 0x12345678u;
    const std::uint32_t fpscr_protected = state.fpscr & 0x60000000u;
    const std::uint32_t fpscr_source = 0xA5C3F00Fu;
    Check(ExecuteScalarFloatOperation(&state, 0xFDFEFD8Eu) &&
          state.fpscr == ((fpscr_source & ~0x60000000u) | fpscr_protected),
          "mtfsf copies selected fields while preserving derived FEX and VX summary bits");
    const std::uint32_t before_mtfsb1 = state.fpscr;
    Check(ExecuteScalarFloatOperation(&state, 0xFFA0004Cu) && state.fpscr == before_mtfsb1,
          "mtfsb1 does not directly alter the derived VX summary bit");
    Check(!ExecuteScalarFloatOperation(&state, 0xFDFEFD8Fu),
          "mtfsf Rc=1 remains rejected until CR1 update is modeled");

    // Stage 17: Gekko estimate and fused single-precision negative multiply-subtract.
    state.fpr[4] = ToBits(4.0);
    Check(ExecuteScalarFloatOperation(&state, 0xFCA02034u) &&
          std::fabs(FromBits(state.fpr[5]) - 0.5) < 1.0e-15,
          "frsqrte produces a reciprocal-square-root estimate for a positive finite operand");
    state.fpr[4] = ToBits(4.0);
    Check(ExecuteScalarFloatOperation(&state, AForm(59, 5, 0, 4, 0, 24)) &&
          FromBits(state.fpr[5]) == 0.25,
          "fres produces a single-precision reciprocal estimate");
    state.fpr[1] = ToBits(2.0); state.fpr[2] = ToBits(11.0); state.fpr[3] = ToBits(17.0);
    Check(ExecuteScalarFloatOperation(&state, AForm(63, 6, 1, 2, 3, 23)) &&
          FromBits(state.fpr[6]) == 17.0,
          "fsel selects FRC when FRA is nonnegative");
    state.fpr[1] = ToBits(-2.0);
    Check(ExecuteScalarFloatOperation(&state, AForm(63, 6, 1, 2, 3, 23)) &&
          FromBits(state.fpr[6]) == 11.0,
          "fsel selects FRB when FRA is negative");
    state.fpr[1] = ToBits(std::numeric_limits<double>::quiet_NaN());
    Check(ExecuteScalarFloatOperation(&state, AForm(63, 6, 1, 2, 3, 23)) &&
          FromBits(state.fpr[6]) == 11.0,
          "fsel selects FRB when FRA is unordered");
    state.fpr[6] = ToBits(1.5);
    state.fpr[4] = ToBits(2.25);
    state.fpr[1] = ToBits(0.5);
    Check(ExecuteScalarFloatOperation(&state, 0xECC6093Cu) &&
          FromBits(state.fpr[6]) == -2.875,
          "fnmsubs computes the fused single-precision B minus A times C result with destination aliasing");

    state.fpr[1] = ToBits(3.5);
    state.fpr[2] = ToBits(2.0);

    Check(ExecuteScalarFloatArithmetic(&state, AForm(59, 3, 1, 2, 0, 21)) &&
          FromBits(state.fpr[3]) == 5.5, "fadds computes binary32 result and widens to FPR");
    Check(ExecuteScalarFloatArithmetic(&state, AForm(59, 3, 1, 2, 0, 20)) &&
          FromBits(state.fpr[3]) == 1.5, "fsubs computes binary32 result");
    Check(ExecuteScalarFloatArithmetic(&state, AForm(59, 3, 1, 0, 2, 25)) &&
          FromBits(state.fpr[3]) == 7.0, "fmuls reads its second source from FRC");
    Check(ExecuteScalarFloatArithmetic(&state, AForm(59, 3, 1, 2, 0, 18)) &&
          FromBits(state.fpr[3]) == 1.75, "fdivs computes binary32 result");

    // The retail MM9 DOL uses this exact magic-double sequence at 0x80111E3C
    // to convert a 32-bit integer to a single-precision FPR value. The
    // 0x43300000 bias and the low-word integer must remain full double inputs
    // until subtraction; narrowing operands first incorrectly produces zero.
    constexpr double kPpcIntegerToFloatBias = 0x1.0p52;
    state.fpr[1] = ToBits(kPpcIntegerToFloatBias + 480.0);
    state.fpr[3] = ToBits(kPpcIntegerToFloatBias);
    Check(ExecuteScalarFloatOperation(&state, 0xEC411828u) &&
          FromBits(state.fpr[2]) == 480.0,
          "retail Gekko fsubs preserves the 0x43300000 integer-to-float bias difference");

    state.fpr[1] = ToBits(kPpcIntegerToFloatBias + 512.0);
    state.fpr[3] = ToBits(-kPpcIntegerToFloatBias);
    Check(ExecuteScalarFloatOperation(&state, AForm(59, 2, 1, 3, 0, 21)) &&
          FromBits(state.fpr[2]) == 512.0,
          "fadds keeps double-precision input significance before single-result rounding");

    state.fpr[1] = ToBits(3.5);
    state.fpr[2] = ToBits(2.0);
    Check(ExecuteScalarFloatArithmetic(&state, AForm(63, 4, 1, 2, 0, 21)) &&
          FromBits(state.fpr[4]) == 5.5, "fadd computes binary64 result");
    Check(ExecuteScalarFloatArithmetic(&state, AForm(63, 4, 1, 2, 0, 20)) &&
          FromBits(state.fpr[4]) == 1.5, "fsub computes binary64 result");
    Check(ExecuteScalarFloatArithmetic(&state, AForm(63, 4, 1, 0, 2, 25)) &&
          FromBits(state.fpr[4]) == 7.0, "fmul reads its second source from FRC");
    Check(ExecuteScalarFloatArithmetic(&state, AForm(63, 4, 1, 2, 0, 18)) &&
          FromBits(state.fpr[4]) == 1.75, "fdiv computes binary64 result");

    state.fpr[1] = ToBits(2.0);
    state.fpr[2] = ToBits(3.0);
    state.cr = 0xA5A5A5A5u;
    const std::uint32_t fcmpo = CompareForm(63, 2, 1, 2, 32);
    Check(ExecuteScalarFloatOperation(&state, fcmpo) &&
          ((state.cr >> 20) & 0xFu) == 8u &&
          (state.cr & 0x000FFFFFu) == (0xA5A5A5A5u & 0x000FFFFFu),
          "fcmpo writes LT in its selected CR field and preserves other fields");
    const std::uint32_t fcmpu = CompareForm(63, 3, 2, 2, 0);
    Check(ExecuteScalarFloatOperation(&state, fcmpu) &&
          ((state.cr >> 16) & 0xFu) == 2u,
          "fcmpu writes EQ for equal operands");
    state.fpr[1] = ToBits(std::numeric_limits<double>::quiet_NaN());
    Check(ExecuteScalarFloatOperation(&state, CompareForm(63, 1, 1, 2, 0)) &&
          ((state.cr >> 24) & 0xFu) == 1u,
          "floating compare writes unordered for NaN operands");

    state.fpr[4] = ToBits(1.0 + 0x1p-25);
    Check(ExecuteScalarFloatOperation(&state, UnaryForm(5, 4, 12)) &&
          FromBits(state.fpr[5]) == static_cast<double>(static_cast<float>(1.0 + 0x1p-25)),
          "frsp rounds to binary32 and widens the result back into FPR storage");
    state.fpr[4] = ToBits(17.99);
    Check(ExecuteScalarFloatOperation(&state, UnaryForm(5, 4, 15)) &&
          state.fpr[5] == 0xFFF8000000000011ull,
          "fctiwz truncates a positive finite value toward zero");
    state.fpr[4] = ToBits(-12.99);
    Check(ExecuteScalarFloatOperation(&state, UnaryForm(5, 4, 15)) &&
          state.fpr[5] == 0xFFF80000FFFFFFF4ull,
          "fctiwz truncates a negative finite value toward zero");
    state.fpr[4] = ToBits(2147483648.0);
    Check(ExecuteScalarFloatOperation(&state, UnaryForm(5, 4, 15)) &&
          state.fpr[5] == 0xFFF800007FFFFFFFull,
          "fctiwz saturates positive overflow to INT32_MAX");
    state.fpr[4] = ToBits(-2147483649.0);
    Check(ExecuteScalarFloatOperation(&state, UnaryForm(5, 4, 15)) &&
          state.fpr[5] == 0xFFF8000080000000ull,
          "fctiwz saturates negative overflow to INT32_MIN");
    state.fpr[4] = ToBits(std::numeric_limits<double>::quiet_NaN());
    Check(ExecuteScalarFloatOperation(&state, UnaryForm(5, 4, 15)) &&
          state.fpr[5] == 0xFFF8000080000000ull,
          "fctiwz uses integer-indefinite for NaN input");

    state.fpr[1] = ToBits(3.5);
    state.fpr[2] = ToBits(2.0);
    const auto old = state.fpr[1];
    Check(ExecuteScalarFloatArithmetic(&state, AForm(63, 1, 1, 2, 0, 21)) &&
          FromBits(state.fpr[1]) == 5.5 && state.fpr[2] == ToBits(2.0),
          "destination may alias a source without corrupting the other source");
    state.fpr[1] = old;

    Check(!ExecuteScalarFloatArithmetic(&state, AForm(63, 3, 1, 2, 0, 21, true)),
          "Rc=1 is rejected until FPSCR-to-CR1 is implemented");
    Check(!ExecuteScalarFloatArithmetic(&state, AForm(59, 3, 1, 2, 7, 25)),
          "fmuls rejects nonzero reserved FRB field");
    { // DR-152: fmadd rounds once; compare with the host's exact fma().
        std::mt19937_64 random(152u);
        PPCState state{};
        unsigned wrong = 0u, twice = 0u;
        const auto pick = [&random](int spread) {
            const double mantissa = 1.0 + static_cast<double>(random() >> 12u) * 0x1p-52;
            const double value = std::ldexp(mantissa, static_cast<int>(random() % spread) - spread / 2);
            return (random() & 1u) != 0u ? -value : value;
        };
        for (unsigned i = 0u; i < 400000u; ++i) {
            const double a = pick(40), c = pick(40);
            double b = pick(120);
            if (i % 4u == 0u) b = -a * c;             // nearly cancels
            if (i % 4u == 1u) b = a * c * 0x1p-53;    // near a rounding tie
            state.fpr[1] = ToBits(a); state.fpr[2] = ToBits(c); state.fpr[3] = ToBits(b);
            // FRT=4, FRA=1, FRB=3, FRC=2
            const bool ok = ExecuteScalarFloatArithmetic(&state, AForm(63, 4, 1, 3, 2, 29));
            wrong += !ok || FromBits(state.fpr[4]) != std::fma(a, c, b);
            volatile double product = a * c;
            twice += product + b != std::fma(a, c, b);
        }
        Check(wrong == 0u, "fmadd matches exact fused results");
        Check(twice > 1000u, "the comparison includes cases that rounding twice gets wrong");
    }
    Check(!ExecuteScalarFloatArithmetic(&state, AForm(63, 3, 1, 2, 0, 9)),
          "unimplemented floating opcode rejected");

    state.memory_fault = 0;
    ScalarFloatArithmeticCallback(&state, AForm(59, 3, 1, 2, 0, 21));
    Check(state.memory_fault == 0 && FromBits(state.fpr[3]) == 5.5,
          "callback wrapper executes supported instruction");
    ScalarFloatArithmeticCallback(&state, AForm(59, 3, 1, 2, 0, 21, true));
    Check(state.memory_fault == 1, "callback marks unsupported form as guest runtime fault");

    PPCState bind_state{};
    bind_state.scalar_fp_callback = 0x12345678u;
    std::string bind_error;
    const bool bound = BindScalarFloatArithmeticCallback(bind_state, bind_error);
    if (sizeof(void*) == 4) {
        Check(bound && bind_error.empty() && bind_state.scalar_fp_callback != 0u,
              "32-bit target binds the scalar FP callback");
    } else {
        Check(!bound && !bind_error.empty() && bind_state.scalar_fp_callback == 0x12345678u,
              "64-bit host rejects callback pointer truncation without modifying state");
    }

    if (failures != 0) {
        std::cerr << failures << " scalar floating-point runtime test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "Scalar floating-point runtime tests passed\n";
    return EXIT_SUCCESS;
}
