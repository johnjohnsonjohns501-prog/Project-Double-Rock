#include "double_rock/integer_runtime.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

namespace double_rock::ppc {
namespace {
constexpr std::uint32_t kXerSo = 0x80000000u;
constexpr std::uint32_t kXerOv = 0x40000000u;
constexpr std::uint32_t kXerCa = 0x20000000u;

std::uint32_t RT(std::uint32_t word) noexcept { return (word >> 21) & 31u; }
std::uint32_t RA(std::uint32_t word) noexcept { return (word >> 16) & 31u; }
std::uint32_t RB(std::uint32_t word) noexcept { return (word >> 11) & 31u; }
std::uint32_t XO(std::uint32_t word) noexcept { return (word >> 1) & 0x3ffu; }

std::int32_t SignedWord(std::uint32_t value) noexcept {
    std::int32_t result{};
    static_assert(sizeof(result) == sizeof(value), "32-bit integer size mismatch");
    std::memcpy(&result, &value, sizeof(result));
    return result;
}

void SetCarry(PPCState& state, bool carry) noexcept {
    state.xer = (state.xer & ~kXerCa) | (carry ? kXerCa : 0u);
}

void SetOverflow(PPCState& state, bool overflow) noexcept {
    state.xer &= ~kXerOv;
    if (overflow) state.xer |= kXerOv | kXerSo;
}

void RecordCR0(PPCState& state, std::uint32_t result) noexcept {
    const std::int32_t signed_result = SignedWord(result);
    std::uint32_t nibble = signed_result < 0 ? 8u : signed_result > 0 ? 4u : 2u;
    if ((state.xer & kXerSo) != 0u) nibble |= 1u;
    state.cr = (state.cr & 0x0fffffffu) | (nibble << 28);
}

bool AddWithCarry(PPCState& state, std::uint32_t word, bool use_xer_carry,
                  bool add_zero_extended) noexcept {
    const std::uint32_t a = state.gpr[RA(word)];
    const std::uint32_t b = add_zero_extended ? 0u : state.gpr[RB(word)];
    const std::uint32_t carry_in = use_xer_carry && (state.xer & kXerCa) != 0u ? 1u : 0u;
    const std::uint64_t unsigned_sum = static_cast<std::uint64_t>(a) + b + carry_in;
    const std::uint32_t result = static_cast<std::uint32_t>(unsigned_sum);
    state.gpr[RT(word)] = result;
    SetCarry(state, (unsigned_sum >> 32) != 0u);

    const std::int64_t signed_sum = static_cast<std::int64_t>(SignedWord(a)) +
                                    static_cast<std::int64_t>(SignedWord(b)) + carry_in;
    const bool overflow = signed_sum > std::numeric_limits<std::int32_t>::max() ||
                          signed_sum < std::numeric_limits<std::int32_t>::min();
    if ((word & 0x400u) != 0u) SetOverflow(state, overflow);
    if ((word & 1u) != 0u) RecordCR0(state, result);
    return true;
}

bool ExecuteDiv(PPCState& state, std::uint32_t word, bool is_signed) noexcept {
    const std::uint32_t dividend = state.gpr[RA(word)];
    const std::uint32_t divisor = state.gpr[RB(word)];
    std::uint32_t result = 0u;
    bool overflow = divisor == 0u;
    if (is_signed && divisor != 0u) {
        const std::int32_t a = SignedWord(dividend);
        const std::int32_t b = SignedWord(divisor);
        if (a == std::numeric_limits<std::int32_t>::min() && b == -1) {
            overflow = true;
            // The architecture leaves this quotient undefined. Use a stable
            // value so diagnostics/tests remain deterministic.
            result = 0x80000000u;
        } else {
            result = static_cast<std::uint32_t>(a / b); // C++ signed division truncates toward zero.
        }
    } else if (!is_signed && divisor != 0u) {
        result = dividend / divisor;
    }
    // A divide-by-zero quotient is architecturally undefined. Keep a stable
    // zero result; when OE=1, the architecturally defined OV/SO state is set.
    state.gpr[RT(word)] = result;
    if ((word & 0x400u) != 0u) SetOverflow(state, overflow);
    if ((word & 1u) != 0u && divisor != 0u && !(is_signed && overflow)) RecordCR0(state, result);
    return true;
}

bool ExecuteArithmeticShift(PPCState& state, std::uint32_t word) noexcept {
    const std::uint32_t source = state.gpr[RT(word)];
    const std::uint32_t amount = state.gpr[RB(word)] & 0x3fu;
    const bool negative = (source & 0x80000000u) != 0u;
    std::uint32_t result = source;
    bool carry = false;
    if (amount == 0u) {
        result = source;
    } else if (amount >= 32u) {
        result = negative ? 0xffffffffu : 0u;
        carry = negative;
    } else {
        result = source >> amount;
        if (negative) result |= (~std::uint32_t{0}) << (32u - amount);
        const std::uint32_t discarded_mask = (std::uint32_t{1} << amount) - 1u;
        carry = negative && (source & discarded_mask) != 0u;
    }
    state.gpr[RA(word)] = result;
    SetCarry(state, carry);
    if ((word & 1u) != 0u) RecordCR0(state, result);
    return true;
}

bool ExecuteLogicalRightShift(PPCState& state, std::uint32_t word) noexcept {
    const std::uint32_t source = state.gpr[RT(word)];
    const std::uint32_t amount = state.gpr[RB(word)] & 0x3fu;
    const std::uint32_t result = amount >= 32u ? 0u : source >> amount;
    state.gpr[RA(word)] = result;
    if ((word & 1u) != 0u) RecordCR0(state, result);
    return true;
}

} // namespace

bool ExecuteIntegerOperation(PPCState* state, std::uint32_t word) noexcept {
    if (state == nullptr || (word >> 26) != 31u) return false;
    const std::uint32_t xo = XO(word);
    const std::uint32_t xo9 = xo & 0x1ffu;

    // XO arithmetic forms have a separate OE bit at instruction bit 21.
    if (xo9 == 10u) return AddWithCarry(*state, word, false, false); // addc
    if (xo9 == 138u) return AddWithCarry(*state, word, true, false); // adde
    if (xo9 == 202u) {
        if (RB(word) != 0u) return false;
        return AddWithCarry(*state, word, true, true); // addze
    }
    if (xo9 == 200u) {
        if (RB(word) != 0u) return false;
        const std::uint32_t a = state->gpr[RA(word)];
        const std::uint32_t carry_in = (state->xer & kXerCa) != 0u ? 1u : 0u;
        const std::uint64_t sum = static_cast<std::uint64_t>(~a) + carry_in;
        const std::uint32_t result = static_cast<std::uint32_t>(sum);
        state->gpr[RT(word)] = result;
        SetCarry(*state, (sum >> 32) != 0u);
        const std::int64_t signed_sum = -static_cast<std::int64_t>(SignedWord(a)) - 1 + carry_in;
        const bool overflow = signed_sum > std::numeric_limits<std::int32_t>::max() ||
                              signed_sum < std::numeric_limits<std::int32_t>::min();
        if ((word & 0x400u) != 0u) SetOverflow(*state, overflow);
        if ((word & 1u) != 0u) RecordCR0(*state, result);
        return true;
    }
    if (xo9 == 459u) return ExecuteDiv(*state, word, false); // divwu
    if (xo9 == 491u) return ExecuteDiv(*state, word, true);  // divw

    // X-form instructions below use the full 10-bit XO and have no OE field.
    switch (xo) {
    case 19: // mfcr RT
        if (RA(word) != 0u || RB(word) != 0u || (word & 1u) != 0u) return false;
        state->gpr[RT(word)] = state->cr;
        return true;
    case 75: { // mulhw RT,RA,RB
        const std::int64_t product = static_cast<std::int64_t>(SignedWord(state->gpr[RA(word)])) *
                                     static_cast<std::int64_t>(SignedWord(state->gpr[RB(word)]));
        const std::uint64_t bits = static_cast<std::uint64_t>(product);
        const std::uint32_t result = static_cast<std::uint32_t>(bits >> 32);
        state->gpr[RT(word)] = result;
        if ((word & 1u) != 0u) RecordCR0(*state, result);
        return true;
    }
    case 144: { // mtcrf FXM,RS
        if ((word & 0x801u) != 0u) return false; // reserved L and Rc bits must be zero
        const std::uint32_t field_mask = (word >> 12) & 0xffu;
        const std::uint32_t source = state->gpr[RT(word)];
        for (std::uint32_t field = 0; field < 8u; ++field) {
            if ((field_mask & (1u << (7u - field))) == 0u) continue;
            const std::uint32_t shift = 28u - field * 4u;
            const std::uint32_t mask = 0xfu << shift;
            state->cr = (state->cr & ~mask) | (source & mask);
        }
        return true;
    }
    case 200: // handled above with OE bit stripped
        return false;
    case 210: { // mtsr SR,RS; SR number is the low four bits of RA field.
        const std::uint32_t sr = RA(word);
        if (sr >= 16u || RB(word) != 0u || (word & 1u) != 0u) return false;
        state->segment_registers[sr] = state->gpr[RT(word)];
        return true;
    }
    case 412: { // orc RA,RS,RB
        const std::uint32_t result = state->gpr[RT(word)] | ~state->gpr[RB(word)];
        state->gpr[RA(word)] = result;
        if ((word & 1u) != 0u) RecordCR0(*state, result);
        return true;
    }
    case 536: // srw RA,RS,RB
        return ExecuteLogicalRightShift(*state, word);
    case 595: { // mfsr RT,SR
        const std::uint32_t sr = RA(word);
        if (sr >= 16u || RB(word) != 0u || (word & 1u) != 0u) return false;
        state->gpr[RT(word)] = state->segment_registers[sr];
        return true;
    }
    case 792: // sraw RA,RS,RB
        return ExecuteArithmeticShift(*state, word);
    default:
        return false;
    }
}

void IntegerRuntimeCallback(PPCState* state, std::uint32_t guest_word) noexcept {
    if (state == nullptr) return;
    if (!ExecuteIntegerOperation(state, guest_word)) state->memory_fault = 3u; // UnsupportedInstruction
}

bool BindIntegerRuntimeCallback(PPCState& state, std::string& error) {
    using Callback = void (*)(PPCState*, std::uint32_t) noexcept;
    error.clear();
    if (sizeof(void*) != sizeof(std::uint32_t) || sizeof(Callback) != sizeof(std::uint32_t)) {
        error = "integer runtime callback requires a 32-bit New 3DS process; refusing pointer truncation";
        return false;
    }
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(
        static_cast<Callback>(&IntegerRuntimeCallback));
    if (address > std::numeric_limits<std::uint32_t>::max()) {
        error = "integer runtime callback address does not fit the 32-bit target ABI";
        return false;
    }
    state.integer_callback = static_cast<std::uint32_t>(address);
    return true;
}

} // namespace double_rock::ppc
