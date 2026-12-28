#include "double_rock/integer_runtime.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>

using namespace double_rock::ppc;

namespace {
int failures = 0;
void Check(bool condition, const char* label) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << label << '\n';
    }
}
std::uint32_t X(std::uint32_t rt, std::uint32_t ra, std::uint32_t rb,
                std::uint32_t xo, bool record = false, bool overflow_enable = false) {
    return (31u << 26) | (rt << 21) | (ra << 16) | (rb << 11) |
           (overflow_enable ? 0x400u : 0u) | (xo << 1) | (record ? 1u : 0u);
}
std::uint32_t MTCRF(std::uint32_t rs, std::uint32_t fxm) {
    return (31u << 26) | (rs << 21) | ((fxm & 0xffu) << 12) | (144u << 1);
}
constexpr std::uint32_t kCA = 0x20000000u;
constexpr std::uint32_t kOV = 0x40000000u;
constexpr std::uint32_t kSO = 0x80000000u;
}

int main() {
    PPCState state{};

    state.gpr[4] = 0xffffffffu;
    state.gpr[5] = 1u;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 5, 10)) &&
          state.gpr[3] == 0u && (state.xer & kCA) != 0u,
          "addc writes the low word and sets carry-out");

    state.xer = kCA;
    state.gpr[4] = 5u;
    state.gpr[5] = 6u;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 5, 138)) &&
          state.gpr[3] == 12u && (state.xer & kCA) == 0u,
          "adde includes XER.CA and replaces carry-out");

    state.xer = kCA;
    state.gpr[4] = 0xffffffffu;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 0, 202)) &&
          state.gpr[3] == 0u && (state.xer & kCA) != 0u,
          "addze adds the XER carry bit to RA");

    state.gpr[4] = 0x7fffffffu;
    state.gpr[5] = 1u;
    state.xer = 0u;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 5, 10, false, true)) &&
          state.gpr[3] == 0x80000000u && (state.xer & (kOV | kSO)) == (kOV | kSO),
          "addco reports signed overflow in XER when OE is enabled");
    state.gpr[4] = 1u;
    state.gpr[5] = 1u;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 5, 10, false, true)) &&
          (state.xer & kOV) == 0u && (state.xer & kSO) != 0u,
          "a later non-overflow OE operation clears OV but preserves sticky SO");

    state.gpr[4] = 5u;
    state.xer = kCA;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 0, 200)) &&
          state.gpr[3] == static_cast<std::uint32_t>(-5) && (state.xer & kCA) == 0u,
          "subfze subtracts RA from zero with the incoming XER carry and updates CA");

    state.gpr[4] = 0u;
    state.xer = 0u;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 0, 200)) &&
          state.gpr[3] == 0xffffffffu && (state.xer & kCA) == 0u,
          "subfze with zero carry-in produces negative one and clears CA");

    state.gpr[4] = static_cast<std::uint32_t>(-100);
    state.gpr[5] = 3u;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 5, 491)) &&
          state.gpr[3] == static_cast<std::uint32_t>(-33),
          "divw uses signed division truncated toward zero");

    state.gpr[4] = 100u;
    state.gpr[5] = 4u;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 5, 459)) && state.gpr[3] == 25u,
          "divwu uses unsigned division");

    state.gpr[4] = 17u;
    state.gpr[5] = 0u;
    state.xer = 0u;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 5, 459, false, true)) &&
          state.gpr[3] == 0u && (state.xer & (kOV | kSO)) == (kOV | kSO),
          "divwu by zero uses deterministic zero and sets OV/SO when OE is enabled");

    state.gpr[4] = 0x80000000u;
    state.gpr[5] = 0xffffffffu;
    state.xer = 0u;
    state.cr = 0x12345678u;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 5, 491, true, true)) &&
          state.gpr[3] == 0x80000000u && (state.xer & (kOV | kSO)) == (kOV | kSO) &&
          state.cr == 0x12345678u,
          "divw signed overflow sets OV/SO but leaves undefined CR0 unchanged");

    state.gpr[3] = 0x87654321u;
    state.gpr[5] = 32u;
    state.xer = kCA;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 5, 536)) &&
          state.gpr[4] == 0u && (state.xer & kCA) != 0u,
          "srw with a shift count of 32 or greater produces zero without changing CA");

    state.gpr[3] = static_cast<std::uint32_t>(-9);
    state.gpr[5] = 3u;
    state.xer = 0u;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 5, 792, true)) &&
          state.gpr[4] == static_cast<std::uint32_t>(-2) && (state.xer & kCA) != 0u &&
          (state.cr >> 28) == 0x8u,
          "sraw arithmetic shift sets CA for discarded one-bits and records CR0");

    state.gpr[3] = 0x00000007u;
    state.gpr[5] = 2u;
    state.xer = kCA;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 5, 792)) &&
          state.gpr[4] == 1u && (state.xer & kCA) == 0u,
          "sraw clears CA for a nonnegative source");

    state.gpr[3] = 0x00000f00u;
    state.gpr[5] = 0x0000000fu;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 5, 412)) &&
          state.gpr[4] == 0xfffffff0u,
          "orc computes RS OR complement(RB)");

    state.gpr[4] = static_cast<std::uint32_t>(-2);
    state.gpr[5] = 3u;
    Check(ExecuteIntegerOperation(&state, X(3, 4, 5, 75)) &&
          state.gpr[3] == 0xffffffffu,
          "mulhw stores the signed product high word");

    state.cr = 0x12345678u;
    Check(ExecuteIntegerOperation(&state, X(3, 0, 0, 19)) &&
          state.gpr[3] == 0x12345678u,
          "mfcr copies the condition register to a GPR");

    state.cr = 0x12345678u;
    state.gpr[3] = 0xabcdef01u;
    Check(ExecuteIntegerOperation(&state, MTCRF(3, 0x90u)) &&
          state.cr == 0xa23d5678u,
          "mtcrf updates only the CR fields selected by FXM");

    state.gpr[3] = 0x76543210u;
    Check(ExecuteIntegerOperation(&state, X(3, 7, 0, 210)) &&
          state.segment_registers[7] == 0x76543210u,
          "mtsr stores a segment-register value");
    state.gpr[3] = 0u;
    Check(ExecuteIntegerOperation(&state, X(3, 7, 0, 595)) &&
          state.gpr[3] == 0x76543210u,
          "mfsr reads a segment-register value");

    const std::uint32_t prior_gpr3 = state.gpr[3];
    Check(!ExecuteIntegerOperation(&state, 0u) && state.gpr[3] == prior_gpr3,
          "runtime rejects unsupported primary opcodes without mutating GPR state");
    state.memory_fault = 0u;
    IntegerRuntimeCallback(&state, 0xffffffffu);
    Check(state.memory_fault == 3u, "integer callback reports an unsupported instruction as UnsupportedInstruction");

    const PPCState before = state;
    std::string error;
    const bool bound = BindIntegerRuntimeCallback(state, error);
    if (sizeof(void*) != sizeof(std::uint32_t)) {
        Check(!bound && !error.empty() && state.integer_callback == before.integer_callback,
              "64-bit host refuses integer callback pointer truncation atomically");
    } else {
        Check(bound && error.empty() && state.integer_callback != 0u,
              "32-bit target binds integer callback");
    }

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "Integer runtime tests passed\n";
    return EXIT_SUCCESS;
}
