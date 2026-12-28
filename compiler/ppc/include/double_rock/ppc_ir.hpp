#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace double_rock::ppc {

enum class IROp : std::uint8_t {
    Unsupported, Nop, LoadImmediate, AddImmediate, AddImmediateShifted,
    AddImmediateCarry, MultiplyImmediate, OrImmediate, XorImmediate, AndImmediate,
    LoadWord, StoreWord, LoadByte, StoreByte, LoadHalfword, LoadHalfwordAlgebraic,
    StoreHalfword, LoadMultipleWord, StoreMultipleWord,
    Add, SubtractFrom, SubtractFromExtended, SubtractFromCarry, SubtractFromCarryImmediate,
    MultiplyWord, MultiplyHighUnsigned, ShiftLeftRegister, Negate, And, AndComplement, Or, Xor, Nor, Nand,
    ExtendSignByte, ExtendSignHalfword, ShiftRightArithmeticImmediate,
    CompareSignedImmediate, CompareUnsignedImmediate, CompareSignedRegister,
    TrapWordImmediate,
    CompareUnsignedRegister, RotateLeftMask, RotateLeftMaskVariable, RotateLeftInsert,
    MoveCRField, CRAnd, CRAndComplement, CREquivalent, CRNand, CRNor, CROr,
    CROrComplement, CRXor,
    MoveFromSPR, MoveToSPR, MoveFromTimeBase, MoveFromMSR, MoveToMSR, CountLeadingZeros, IntegerRuntime,
    MoveFloat, NegateFloat, AbsoluteFloat,
    FloatAdd, FloatSubtract, FloatMultiply, FloatDivide,
    FloatCompareOrdered, FloatCompareUnordered,
    FloatRoundToSingle, FloatConvertToIntegerWordZero,
    MoveFromFPSCR, MoveToFPSCRFields, SetFPSCRBit,
    FloatReciprocalSquareRootEstimate, FloatReciprocalEstimate, FloatSelect,
    FloatFusedNegativeMultiplySubtractSingle,
    FloatFusedMultiplyAdd,
    LoadFloatSingle, LoadFloatDouble, StoreFloatSingle, StoreFloatDouble,
    LoadPairedQuantized, StorePairedQuantized, PairedSingleOp, DataCacheBlockZero,
    Branch, BranchConditional, BranchIndirect, SystemCall, ReturnFromInterrupt
};

struct IRInstruction {
    std::uint32_t guest_address{};
    std::uint32_t guest_word{};
    IROp op{IROp::Unsupported};
    std::uint8_t rd{}; // PPC destination/source register field (RT or RA)
    std::uint8_t ra{};
    std::uint8_t rb{};
    std::uint8_t bo{}; // conditional branch option field
    std::uint8_t bi{}; // conditional branch condition-bit index
    std::int32_t immediate{};
    std::uint32_t target{};
    bool record{}; // Rc for arithmetic/logical ops; LK for branch ops
    bool update{};
    bool indexed{}; // indexed lwzx/lwzux/stwx/stwux uses RA+RB instead of displacement
    bool byte_reverse{}; // indexed byte-reverse load/store (lwbrx/lhbrx/stwbrx/sthbrx)
    bool absolute{};
    std::uint8_t cr_field{}; // destination CR field for compare instructions
    std::uint8_t trap_option{}; // twi TO bits: signed/unsigned LT,GT,EQ tests
    std::uint16_t special_register{}; // SPR number for mfspr/mtspr
    bool compare_64bit{}; // PPC L bit; unsupported by this 32-bit runtime
    std::uint8_t shift{}; // rlwinm SH field
    std::uint8_t mask_begin{}; // rlwinm MB field, MSB numbered
    std::uint8_t mask_end{}; // rlwinm ME field, MSB numbered
    bool indirect_ctr{}; // bctr/bcctr target is CTR; otherwise LR
    bool paired_w{}; // psq_* W bit: 1 = single element (ps0 only)
    std::uint8_t paired_i{}; // psq_* I field: selects GQR0-GQR7
};

// Number of generic, explicitly whitelisted hardware SPR slots appended to PPCState.
constexpr std::size_t kGenericSpecialRegisterStorageCount = 67u;
// Returns the compact PPCState storage slot for a modeled generic SPR, or -1.
std::int16_t GenericSpecialRegisterStorageIndex(std::uint16_t spr) noexcept;
// Dedicated state is used for XER/LR/CTR, GQR0-7, HID2/HID0 and timebase.
// The additional whitelist is based on SPRs observed in the verified MM9 DOL.
bool IsModeledSpecialRegister(std::uint16_t spr) noexcept;

IRInstruction LiftInstruction(std::uint32_t address, std::uint32_t word) noexcept;

struct LiftReport {
    std::vector<IRInstruction> instructions;
    std::vector<std::uint32_t> unsupported_addresses;
};
LiftReport LiftWords(std::uint32_t base, const std::vector<std::uint32_t>& words);
const char* IROpName(IROp op) noexcept;

} // namespace double_rock::ppc
