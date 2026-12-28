#pragma once

#include "double_rock/armv6k_codegen.hpp"

#include <cstdint>
#include <string>

namespace double_rock::ppc {

// Executes the Stage 15 integer/system instruction subset from the original
// guest instruction word. Returns false for invalid or unsupported encodings.
bool ExecuteIntegerOperation(PPCState* state, std::uint32_t guest_word) noexcept;
void IntegerRuntimeCallback(PPCState* state, std::uint32_t guest_word) noexcept;

// Callback pointers in PPCState are 32-bit New 3DS process addresses. Host
// builds intentionally reject binding rather than truncate a 64-bit pointer.
bool BindIntegerRuntimeCallback(PPCState& state, std::string& error);

} // namespace double_rock::ppc
