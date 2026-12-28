#pragma once

#include "double_rock/armv6k_codegen.hpp"

#include <cstdint>
#include <string>

namespace double_rock::ppc {

// Fault codes written to PPCState::memory_fault by the paired-single runtime.
// 2 matches PPCMemoryFault::UnmappedOrInvalidAccess in the memory bridge.
constexpr std::uint32_t kPairedFaultMemory = 2u;
constexpr std::uint32_t kPairedFaultUnsupported = 3u;

// Gekko GQR field layout (LSB numbering): ST_TYPE 2..0, ST_SCALE 13..8,
// LD_TYPE 18..16, LD_SCALE 29..24. Scales are 6-bit two's complement.
enum class QuantType : std::uint8_t { Float = 0, U8 = 4, U16 = 5, S8 = 6, S16 = 7 };

bool DecodeQuantType(std::uint32_t raw, QuantType& type) noexcept; // false for reserved 1-3
int DecodeQuantScale(std::uint32_t raw6) noexcept;                  // -32..31
unsigned QuantElementSize(QuantType type) noexcept;                  // 1, 2 or 4 bytes

// raw is the big-endian element value as read from guest memory.
double DequantizeElement(QuantType type, int scale, std::uint32_t raw) noexcept;
// Returns the big-endian element value to write. Integer types truncate toward
// zero and saturate to the type's range; NaN becomes the type's minimum.
std::uint32_t QuantizeElement(QuantType type, int scale, double value) noexcept;

// Guest memory access abstraction. size is 1, 2 or 4; values are the
// big-endian numeric element value. Implementations must not throw.
struct PairedGuestMemory {
    void* context{};
    bool (*read)(void* context, std::uint32_t address, unsigned size, std::uint32_t& value) noexcept {};
    bool (*write)(void* context, std::uint32_t address, unsigned size, std::uint32_t value) noexcept {};
    // Optional. Returns true when `address` is a fixed hardware port (such as the
    // Wii write-gather pipe at 0xCC008000) rather than a memory location. A
    // quantized store sends every element to that same address, in order, as one
    // access, instead of advancing the address between elements.
    bool (*fixed_port)(void* context, std::uint32_t address) noexcept {};
};

// psq_l/psq_lu/psq_lx/psq_lux and psq_st/psq_stu/psq_stx/psq_stux. `address`
// is the already-computed effective address; RA update is done by generated code.
// Returns 0 on success or a fault code. State is unchanged on fault for loads.
std::uint32_t ExecutePairedQuantizedLoad(PPCState* state, std::uint32_t address,
                                         std::uint32_t guest_word,
                                         const PairedGuestMemory& memory) noexcept;
std::uint32_t ExecutePairedQuantizedStore(PPCState* state, std::uint32_t address,
                                          std::uint32_t guest_word,
                                          const PairedGuestMemory& memory) noexcept;

// Paired-single arithmetic/move subset: ps_add/sub/mul/div, madd/msub/nmadd/
// nmsub, madds0/1, muls0/1, sum0/1, sel, mr/neg/abs/nabs, merge00/01/10/11.
// Rc=1 and unmodeled opcodes (ps_res, ps_rsqrte, ps_cmp*) return false.
bool ExecutePairedSingleOperation(PPCState* state, std::uint32_t guest_word) noexcept;

// AAPCS callback shape emitted by the ARMv6K backend.
void PairedSingleCallback(PPCState* state, std::uint32_t guest_word) noexcept;

// Binds paired_single_callback on the 32-bit process; rejects pointer truncation.
bool BindPairedSingleCallback(PPCState& state, std::string& error);

} // namespace double_rock::ppc
