#pragma once

#include "double_rock/armv6k_codegen.hpp"

#include <cstdint>
#include <string>

namespace double_rock::ppc {

// Execute the modeled scalar floating-point subset. FPR values are raw IEEE-754
// binary64 bit patterns. This includes arithmetic, compares, frsp and fctiwz;
// FPSCR exception/status behavior is deliberately not complete.
bool ExecuteScalarFloatOperation(PPCState* state, std::uint32_t guest_word) noexcept;
// Compatibility entry point retained for existing callers and tests.
bool ExecuteScalarFloatArithmetic(PPCState* state, std::uint32_t guest_word) noexcept;

// AAPCS callback shape emitted by the ARMv6K backend:
// void callback(PPCState* state, std::uint32_t guest_instruction_word).
void ScalarFloatArithmeticCallback(PPCState* state, std::uint32_t guest_word) noexcept;

// Bind the callback into PPCState on the 32-bit New 3DS process. Host-side
// 64-bit tools reject pointer truncation and leave the state unchanged.
bool BindScalarFloatArithmeticCallback(PPCState& state, std::string& error);

} // namespace double_rock::ppc
