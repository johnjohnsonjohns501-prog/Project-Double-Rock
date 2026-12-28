#include "double_rock/armv6k_codegen.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <sstream>
#include <type_traits>
#include <utility>

namespace double_rock::ppc {
namespace {
static_assert(std::is_standard_layout<PPCState>::value, "PPCState must be standard layout");
static_assert(offsetof(PPCState, gpr) == 0, "unexpected GPR offset");
static_assert(offsetof(PPCState, pc) == 128, "unexpected PC offset");
static_assert(offsetof(PPCState, cr) == 132, "unexpected CR offset");
static_assert(offsetof(PPCState, xer) == 136, "unexpected XER offset");
static_assert(offsetof(PPCState, lr) == 140, "unexpected LR offset");
static_assert(offsetof(PPCState, ctr) == 144, "unexpected CTR offset");
static_assert(offsetof(PPCState, memory_context) == 148, "unexpected memory context offset");
static_assert(offsetof(PPCState, load32_callback) == 152, "unexpected load callback offset");
static_assert(offsetof(PPCState, store32_callback) == 156, "unexpected store callback offset");
static_assert(offsetof(PPCState, memory_fault) == 160, "unexpected memory fault offset");
static_assert(offsetof(PPCState, load8_callback) == 164, "unexpected byte-load callback offset");
static_assert(offsetof(PPCState, load16_callback) == 168, "unexpected halfword-load callback offset");
static_assert(offsetof(PPCState, store8_callback) == 172, "unexpected byte-store callback offset");
static_assert(offsetof(PPCState, store16_callback) == 176, "unexpected halfword-store callback offset");
static_assert(offsetof(PPCState, load_f32_to_fpr_callback) == 180, "unexpected f32-load callback offset");
static_assert(offsetof(PPCState, load_f64_to_fpr_callback) == 184, "unexpected f64-load callback offset");
static_assert(offsetof(PPCState, store_f32_from_fpr_callback) == 188, "unexpected f32-store callback offset");
static_assert(offsetof(PPCState, store_f64_from_fpr_callback) == 192, "unexpected f64-store callback offset");
static_assert(offsetof(PPCState, fpr) == 200, "unexpected FPR array offset");
static_assert(offsetof(PPCState, msr) == 456, "unexpected MSR offset");
static_assert(offsetof(PPCState, scalar_fp_callback) == 460, "unexpected scalar FP callback offset");
static_assert(offsetof(PPCState, gqr) == 464, "unexpected GQR array offset");
static_assert(offsetof(PPCState, hid0) == 496, "unexpected HID0 offset");
static_assert(offsetof(PPCState, hid2) == 500, "unexpected HID2 offset");
static_assert(offsetof(PPCState, psq_load_callback) == 504, "unexpected psq load callback offset");
static_assert(offsetof(PPCState, psq_store_callback) == 508, "unexpected psq store callback offset");
static_assert(offsetof(PPCState, paired_single_callback) == 512, "unexpected paired-single callback offset");
static_assert(offsetof(PPCState, ps1) == 520, "unexpected ps1 array offset");
static_assert(offsetof(PPCState, segment_registers) == 776, "unexpected segment-register array offset");
static_assert(offsetof(PPCState, integer_callback) == 840, "unexpected integer callback offset");
static_assert(offsetof(PPCState, timebase) == 848, "unexpected time-base offset");
static_assert(offsetof(PPCState, generic_spr_storage) == 856, "unexpected generic SPR storage offset");
static_assert(offsetof(PPCState, fpscr) == 1124, "unexpected FPSCR offset");
static_assert(offsetof(PPCState, dcbz_callback) == 1128, "unexpected dcbz callback offset");
static_assert(offsetof(PPCState, srr0) == 1132, "unexpected SRR0 offset");
static_assert(offsetof(PPCState, srr1) == 1136, "unexpected SRR1 offset");
static_assert(offsetof(PPCState, exception_pending) == 1140, "unexpected exception-pending offset");
static_assert(offsetof(PPCState, exception_kind) == 1144, "unexpected exception-kind offset");
static_assert(offsetof(PPCState, exception_vector) == 1148, "unexpected exception-vector offset");
static_assert(offsetof(PPCState, exception_fault) == 1152, "unexpected exception-fault offset");
static_assert(offsetof(PPCState, system_call_callback) == 1156, "unexpected system-call callback offset");
static_assert(offsetof(PPCState, return_from_interrupt_callback) == 1160, "unexpected rfi callback offset");
static_assert(offsetof(PPCState, program_exception_callback) == 1164, "unexpected program-exception callback offset");

constexpr std::uint8_t kCondEQ = 0x0;
constexpr std::uint8_t kCondNE = 0x1;
constexpr std::uint8_t kCondCC = 0x3;
constexpr std::uint8_t kCondHI = 0x8;
constexpr std::uint8_t kCondLT = 0xB;
constexpr std::uint8_t kCondGT = 0xC;
constexpr std::uint8_t kCondAL = 0xE;
constexpr std::uint32_t kPushR4R8LR = 0xE92D41F0u;
constexpr std::uint32_t kPopR4R8PC = 0xE8BD81F0u;
constexpr std::uint32_t kMovR4R0 = 0xE1A04000u;
constexpr std::uint32_t kBlxR12 = 0xE12FFF3Cu;

std::uint32_t Ror(std::uint32_t value, unsigned amount) noexcept {
    amount &= 31u;
    if (amount == 0) return value;
    return (value >> amount) | (value << (32u - amount));
}

bool EncodeRotatedImmediate(std::uint32_t value, std::uint16_t& encoded) noexcept {
    for (unsigned rotate = 0; rotate < 16; ++rotate) {
        for (unsigned imm8 = 0; imm8 < 256; ++imm8) {
            if (Ror(imm8, rotate * 2u) == value) {
                encoded = static_cast<std::uint16_t>((rotate << 8) | imm8);
                return true;
            }
        }
    }
    return false;
}

std::uint32_t DataProcImm(std::uint8_t cond, std::uint8_t opcode,
                          bool set_flags, std::uint8_t rn, std::uint8_t rd,
                          std::uint16_t imm12) noexcept {
    return (static_cast<std::uint32_t>(cond) << 28) | 0x02000000u |
           (static_cast<std::uint32_t>(opcode) << 21) |
           (set_flags ? 0x00100000u : 0u) |
           (static_cast<std::uint32_t>(rn) << 16) |
           (static_cast<std::uint32_t>(rd) << 12) | imm12;
}

std::uint32_t DataProcReg(std::uint8_t opcode, bool set_flags,
                          std::uint8_t rn, std::uint8_t rd,
                          std::uint8_t rm) noexcept {
    return 0xE0000000u | (static_cast<std::uint32_t>(opcode) << 21) |
           (set_flags ? 0x00100000u : 0u) |
           (static_cast<std::uint32_t>(rn) << 16) |
           (static_cast<std::uint32_t>(rd) << 12) | rm;
}

struct BranchFixup { std::size_t instruction_index{}; std::uint8_t condition{}; std::size_t target_index{}; };

class Emitter {
public:
    std::vector<std::uint32_t> words;
    std::vector<BranchFixup> branches;

    void Emit(std::uint32_t word) { words.push_back(word); }
    std::size_t EmitBranch(std::uint8_t condition = kCondAL) {
        const std::size_t at = words.size();
        Emit((static_cast<std::uint32_t>(condition) << 28) | 0x0A000000u);
        branches.push_back({at, condition, 0});
        return branches.size() - 1u;
    }
    std::size_t EmitCall() { // BL
        const std::size_t at = words.size();
        Emit(0xEB000000u);
        branches.push_back({at, kCondAL, 0});
        return branches.size() - 1u;
    }
    void SetBranchTarget(std::size_t fixup, std::size_t target) {
        branches.at(fixup).target_index = target;
    }
    void EmitLoadConstant(std::uint8_t rd, std::uint32_t value) {
        // Keep generated blocks independent of end-of-block literal pools. A
        // large PPC block can exceed ARM's +/-4095-byte LDR-literal range.
        // First try MOV and its one-instruction MVN complement form.
        std::uint16_t imm12 = 0;
        if (EncodeRotatedImmediate(value, imm12)) {
            Emit(DataProcImm(kCondAL, 13, false, 0, rd, imm12));
            return;
        }
        if (EncodeRotatedImmediate(~value, imm12)) {
            Emit(DataProcImm(kCondAL, 15, false, 0, rd, imm12));
            return;
        }

        // Every 32-bit constant can be assembled from at most four aligned
        // byte lanes. Each lane is an ARM rotated-immediate operand.
        bool initialized = false;
        for (unsigned shift = 0; shift < 32u; shift += 8u) {
            const std::uint32_t lane = value & (0xffu << shift);
            if (lane == 0u) continue;
            if (!EncodeRotatedImmediate(lane, imm12)) {
                // Defensive fallback: aligned byte lanes are always encodable.
                throw "internal ARM immediate cannot encode constant byte lane";
            }
            if (!initialized) {
                Emit(DataProcImm(kCondAL, 13, false, 0, rd, imm12)); // MOV
                initialized = true;
            } else {
                Emit(DataProcImm(kCondAL, 12, false, rd, rd, imm12)); // ORR
            }
        }
        if (!initialized) Emit(DataProcImm(kCondAL, 13, false, 0, rd, 0)); // MOV #0
    }
    void EmitLoadRegister(std::uint8_t host_rd, std::uint8_t guest_reg) {
        const std::uint32_t offset = static_cast<std::uint32_t>(guest_reg) * 4u;
        Emit(0xE5940000u | (static_cast<std::uint32_t>(host_rd) << 12) | offset);
    }
    void EmitStoreRegister(std::uint8_t host_rm, std::uint8_t guest_reg) {
        const std::uint32_t offset = static_cast<std::uint32_t>(guest_reg) * 4u;
        Emit(0xE5840000u | (static_cast<std::uint32_t>(host_rm) << 12) | offset);
    }
    void EmitLoadState(std::uint8_t host_rd, std::uint32_t offset) {
        Emit(0xE5940000u | (static_cast<std::uint32_t>(host_rd) << 12) | offset);
    }
    void EmitStoreState(std::uint8_t host_rm, std::uint32_t offset) {
        Emit(0xE5840000u | (static_cast<std::uint32_t>(host_rm) << 12) | offset);
    }
    bool Finalize(std::string& error) {
        for (const BranchFixup& fixup : branches) {
            const std::int64_t delta = static_cast<std::int64_t>(fixup.target_index) -
                                       static_cast<std::int64_t>(fixup.instruction_index + 2u);
            if (delta < -0x800000ll || delta > 0x7fffffll) {
                error = "internal ARM branch target is outside the signed 24-bit range";
                return false;
            }
            words[fixup.instruction_index] |= static_cast<std::uint32_t>(delta) & 0x00FFFFFFu;
        }
        return true;
    }
};


void EmitCompareResult(Emitter& e, std::uint8_t cr_field, bool is_unsigned) {
    constexpr std::uint32_t kXerOffset = static_cast<std::uint32_t>(offsetof(PPCState, xer));
    constexpr std::uint32_t kCrOffset = static_cast<std::uint32_t>(offsetof(PPCState, cr));
    const unsigned shift = 28u - (static_cast<unsigned>(cr_field) * 4u);
    const std::uint32_t field_mask = 0xFu << shift;
    std::uint16_t encoded_mask = 0;
    if (!EncodeRotatedImmediate(field_mask, encoded_mask))
        throw "ARMv6K CR field mask is not encodable";

    e.Emit(0xE3A06000u); // MOV r6,#0
    if (is_unsigned) {
        e.Emit(0x33A06008u); // MOVCC r6,#8 (unsigned less-than)
        e.Emit(0x83A06004u); // MOVHI r6,#4 (unsigned greater-than)
    } else {
        e.Emit(0xB3A06008u); // MOVLT r6,#8 (signed less-than)
        e.Emit(0xC3A06004u); // MOVGT r6,#4 (signed greater-than)
    }
    e.Emit(0x03A06002u); // MOVEQ r6,#2
    e.EmitLoadState(5, kXerOffset);
    e.Emit(0xE1A05FA5u); // MOV r5,r5,LSR #31 (XER[SO])
    e.Emit(0xE1866005u); // ORR r6,r6,r5
    e.EmitLoadState(5, kCrOffset);
    e.Emit(DataProcImm(kCondAL, 14, false, 5, 5, encoded_mask)); // BIC old CR field
    if (shift != 0u)
        e.Emit(0xE1A06006u | (shift << 7)); // MOV r6,r6,LSL #shift
    e.Emit(0xE1855006u); // ORR r5,r5,r6
    e.EmitStoreState(5, kCrOffset);
}

bool EmitCompare(Emitter& e, const IRInstruction& ins, std::string& error) {
    if (ins.compare_64bit) {
        error = "64-bit PPC compare is not supported by the 32-bit guest backend";
        return false;
    }
    if (ins.cr_field > 7u || ins.ra > 31u || ins.rb > 31u) {
        error = "PPC compare contains an invalid CR field or GPR index";
        return false;
    }
    e.EmitLoadRegister(5, ins.ra); // RA=0 is GPR0 for compare instructions.
    if (ins.op == IROp::CompareSignedImmediate ||
        ins.op == IROp::CompareUnsignedImmediate) {
        e.EmitLoadConstant(6, static_cast<std::uint32_t>(ins.immediate));
    } else {
        e.EmitLoadRegister(6, ins.rb);
    }
    e.Emit(0xE1550006u); // CMP r5,r6; ARM signed/unsigned conditions select CR nibble.
    const bool is_unsigned = ins.op == IROp::CompareUnsignedImmediate ||
                             ins.op == IROp::CompareUnsignedRegister;
    EmitCompareResult(e, ins.cr_field, is_unsigned);
    return true;
}

void EmitRecordCR0(Emitter& e) {
    e.Emit(0xE3550000u); // CMP r5,#0
    e.Emit(0xE3A06000u); // MOV r6,#0
    e.Emit(0x43A06008u); // MOVMI r6,#8
    e.Emit(0xC3A06004u); // MOVGT r6,#4
    e.Emit(0x03A06002u); // MOVEQ r6,#2
    e.EmitLoadState(5, static_cast<std::uint32_t>(offsetof(PPCState, xer)));
    e.Emit(0xE1A05FA5u); // MOV r5,r5,LSR #31
    e.Emit(0xE1866005u); // ORR r6,r6,r5
    e.EmitLoadState(5, static_cast<std::uint32_t>(offsetof(PPCState, cr)));
    std::uint16_t mask = 0;
    if (!EncodeRotatedImmediate(0xF0000000u, mask)) throw "ARMv6K CR mask is not encodable";
    e.Emit(DataProcImm(kCondAL, 14, false, 5, 5, mask));
    e.Emit(0xE1A06E06u); // MOV r6,r6,LSL #28
    e.Emit(0xE1855006u); // ORR r5,r5,r6
    e.EmitStoreState(5, static_cast<std::uint32_t>(offsetof(PPCState, cr)));
}

std::uint32_t PPCMask(std::uint8_t begin, std::uint8_t end) noexcept {
    std::uint32_t mask = 0;
    unsigned bit = begin;
    for (;;) {
        mask |= std::uint32_t{1} << (31u - bit);
        if (bit == end) break;
        bit = (bit + 1u) & 31u;
    }
    return mask;
}

bool EmitRotateLeftMask(Emitter& e, const IRInstruction& ins, std::string& error) {
    if (ins.ra > 31u || ins.rd > 31u || ins.shift > 31u ||
        ins.mask_begin > 31u || ins.mask_end > 31u) {
        error = "rlwinm contains an invalid GPR, shift, or mask field";
        return false;
    }
    e.EmitLoadRegister(5, ins.ra);
    if (ins.shift != 0u) {
        const unsigned rotate_right = 32u - ins.shift;
        // MOV r5,r5,ROR #(32-SH); immediate ROR zero is deliberately avoided.
        e.Emit(0xE1A05065u | (rotate_right << 7));
    }
    const std::uint32_t mask = PPCMask(ins.mask_begin, ins.mask_end);
    std::uint16_t encoded_mask = 0;
    if (EncodeRotatedImmediate(mask, encoded_mask)) {
        e.Emit(DataProcImm(kCondAL, 0, false, 5, 5, encoded_mask));
    } else {
        e.EmitLoadConstant(6, mask);
        e.Emit(DataProcReg(0, false, 5, 5, 6));
    }
    e.EmitStoreRegister(5, ins.rd);
    if (ins.record) EmitRecordCR0(e);
    return true;
}

bool EmitRotateLeftMaskVariable(Emitter& e, const IRInstruction& ins, std::string& error) {
    if (ins.ra > 31u || ins.rd > 31u || ins.rb > 31u ||
        ins.mask_begin > 31u || ins.mask_end > 31u) {
        error = "rlwnm contains an invalid GPR or mask field";
        return false;
    }
    e.EmitLoadRegister(5, ins.ra); // source RS
    e.EmitLoadRegister(7, ins.rb); // variable shift count RB
    std::uint16_t shift_mask = 0;
    if (!EncodeRotatedImmediate(31u, shift_mask)) {
        error = "internal ARM immediate cannot encode PPC rotate count mask";
        return false;
    }
    e.Emit(DataProcImm(kCondAL, 0, false, 7, 7, shift_mask)); // AND r7,r7,#31
    e.Emit(DataProcImm(kCondAL, 3, false, 7, 7, 0)); // RSB r7,r7,#0: ROR count = -n mod 32
    e.Emit(0xE1A05775u); // MOV r5,r5,ROR r7 (PPC rotate-left by RB[0:4])

    const std::uint32_t mask = PPCMask(ins.mask_begin, ins.mask_end);
    std::uint16_t encoded_mask = 0;
    if (EncodeRotatedImmediate(mask, encoded_mask)) {
        e.Emit(DataProcImm(kCondAL, 0, false, 5, 5, encoded_mask));
    } else {
        e.EmitLoadConstant(6, mask);
        e.Emit(DataProcReg(0, false, 5, 5, 6));
    }
    e.EmitStoreRegister(5, ins.rd);
    if (ins.record) EmitRecordCR0(e);
    return true;
}

void EmitMoveShiftRight(Emitter& e, std::uint8_t rd, std::uint8_t rm, unsigned amount) {
    // ARM immediate LSR. A zero shift is an ordinary MOV, not LSR #32.
    const std::uint32_t base = 0xE1A00020u | (static_cast<std::uint32_t>(rd) << 12) | rm;
    if (amount == 0u) e.Emit(0xE1A00000u | (static_cast<std::uint32_t>(rd) << 12) | rm);
    else e.Emit(base | (static_cast<std::uint32_t>(amount) << 7));
}

void EmitMoveShiftLeft(Emitter& e, std::uint8_t rd, std::uint8_t rm, unsigned amount) {
    e.Emit(0xE1A00000u | (static_cast<std::uint32_t>(rd) << 12) |
           (static_cast<std::uint32_t>(amount) << 7) | rm);
}

void EmitMoveShiftArithmeticRight(Emitter& e, std::uint8_t rd,
                                  std::uint8_t rm, unsigned amount) {
    // ARM immediate ASR. In this PPC lowering a zero shift means an ordinary MOV.
    if (amount == 0u) {
        e.Emit(0xE1A00000u | (static_cast<std::uint32_t>(rd) << 12) | rm);
        return;
    }
    e.Emit(0xE1A00040u | (static_cast<std::uint32_t>(rd) << 12) |
           (static_cast<std::uint32_t>(amount) << 7) | rm);
}

void EmitExtractCRBit(Emitter& e, std::uint8_t host_rd, std::uint8_t guest_bit) {
    EmitMoveShiftRight(e, host_rd, 5, 31u - guest_bit);
    std::uint16_t one = 0;
    if (!EncodeRotatedImmediate(1u, one)) throw "ARMv6K immediate cannot encode one";
    e.Emit(DataProcImm(kCondAL, 0, false, host_rd, host_rd, one));
}

bool EmitCRLogical(Emitter& e, const IRInstruction& ins, std::string& error) {
    if (ins.rd > 31u || ins.ra > 31u || ins.rb > 31u) {
        error = "CR logical instruction contains an invalid CR bit index";
        return false;
    }
    constexpr auto cr_offset = static_cast<std::uint32_t>(offsetof(PPCState, cr));
    e.EmitLoadState(5, cr_offset); // Preserve old CR while extracting both source bits.
    EmitExtractCRBit(e, 6, ins.ra);
    EmitExtractCRBit(e, 7, ins.rb);

    switch (ins.op) {
    case IROp::CRAnd:
        e.Emit(DataProcReg(0, false, 6, 6, 7)); // AND
        break;
    case IROp::CRAndComplement:
        e.Emit(DataProcReg(14, false, 6, 6, 7)); // BIC = A & ~B
        break;
    case IROp::CREquivalent:
        e.Emit(DataProcReg(1, false, 6, 6, 7)); // EOR
        e.Emit(DataProcImm(kCondAL, 1, false, 6, 6, 1u)); // invert 0/1
        break;
    case IROp::CRNand:
        e.Emit(DataProcReg(0, false, 6, 6, 7));
        e.Emit(DataProcImm(kCondAL, 1, false, 6, 6, 1u));
        break;
    case IROp::CRNor:
        e.Emit(DataProcReg(12, false, 6, 6, 7));
        e.Emit(DataProcImm(kCondAL, 1, false, 6, 6, 1u));
        break;
    case IROp::CROr:
        e.Emit(DataProcReg(12, false, 6, 6, 7));
        break;
    case IROp::CROrComplement:
        e.Emit(DataProcImm(kCondAL, 1, false, 7, 7, 1u)); // B = !B
        e.Emit(DataProcReg(12, false, 6, 6, 7));
        break;
    case IROp::CRXor:
        e.Emit(DataProcReg(1, false, 6, 6, 7));
        break;
    default:
        error = "internal CR logical opcode dispatch error";
        return false;
    }

    const std::uint32_t bit_mask = std::uint32_t{1} << (31u - ins.rd);
    e.EmitLoadConstant(8, bit_mask);
    e.Emit(DataProcReg(14, false, 5, 5, 8)); // clear old destination bit
    EmitMoveShiftLeft(e, 6, 6, 31u - ins.rd);
    e.Emit(DataProcReg(12, false, 5, 5, 6)); // insert new bit
    e.EmitStoreState(5, cr_offset);
    return true;
}

bool EmitMoveCRField(Emitter& e, const IRInstruction& ins, std::string& error) {
    if (ins.cr_field > 7u || ins.ra > 7u) {
        error = "mcrf contains an invalid CR field index";
        return false;
    }
    constexpr auto cr_offset = static_cast<std::uint32_t>(offsetof(PPCState, cr));
    const unsigned source_shift = 28u - (static_cast<unsigned>(ins.ra) * 4u);
    const unsigned dest_shift = 28u - (static_cast<unsigned>(ins.cr_field) * 4u);
    const std::uint32_t dest_mask = 0xFu << dest_shift;
    std::uint16_t encoded_mask = 0;
    std::uint16_t encoded_nibble = 0;
    if (!EncodeRotatedImmediate(dest_mask, encoded_mask) ||
        !EncodeRotatedImmediate(0xFu, encoded_nibble)) {
        error = "internal ARM immediates cannot encode mcrf masks";
        return false;
    }
    e.EmitLoadState(5, cr_offset);
    EmitMoveShiftRight(e, 6, 5, source_shift);
    e.Emit(DataProcImm(kCondAL, 0, false, 6, 6, encoded_nibble)); // isolate source CR nibble
    EmitMoveShiftLeft(e, 6, 6, dest_shift);
    e.Emit(DataProcImm(kCondAL, 14, false, 5, 5, encoded_mask)); // clear destination field
    e.Emit(DataProcReg(12, false, 5, 5, 6));
    e.EmitStoreState(5, cr_offset);
    return true;
}

bool EmitRotateLeftInsert(Emitter& e, const IRInstruction& ins, std::string& error) {
    if (ins.ra > 31u || ins.rd > 31u || ins.shift > 31u ||
        ins.mask_begin > 31u || ins.mask_end > 31u) {
        error = "rlwimi contains an invalid GPR, shift, or mask field";
        return false;
    }
    e.EmitLoadRegister(5, ins.ra); // source RS
    if (ins.shift != 0u) {
        const unsigned rotate_right = 32u - ins.shift;
        e.Emit(0xE1A05065u | (rotate_right << 7));
    }
    e.EmitLoadConstant(6, PPCMask(ins.mask_begin, ins.mask_end));
    e.Emit(DataProcReg(0, false, 5, 5, 6)); // AND rotated source with mask
    e.EmitLoadRegister(7, ins.rd);          // old destination RA
    e.Emit(DataProcReg(14, false, 7, 7, 6)); // BIC old destination, mask
    e.Emit(DataProcReg(12, false, 5, 5, 7)); // ORR selected source bits into old RA
    e.EmitStoreRegister(5, ins.rd);
    if (ins.record) EmitRecordCR0(e);
    return true;
}

void EmitUpdateXerCarryFromArm(Emitter& e) {
    constexpr std::uint32_t kXerOffset = static_cast<std::uint32_t>(offsetof(PPCState, xer));
    e.Emit(0xE10F7000u); // MRS r7,CPSR; ARM C means no borrow for SUBS.
    e.EmitLoadConstant(6, 0x20000000u); // PPC XER.CA bit 29.
    e.Emit(DataProcReg(0, false, 7, 7, 6)); // isolate ARM CPSR.C.
    e.EmitLoadState(8, kXerOffset);
    e.Emit(DataProcReg(14, false, 8, 8, 6)); // clear old XER.CA.
    e.Emit(DataProcReg(12, false, 8, 8, 7)); // install new XER.CA.
    e.EmitStoreState(8, kXerOffset);
}

bool EmitFloatUnary(Emitter& e, const IRInstruction& ins, std::string& error) {
    if (ins.rd > 31u || ins.rb > 31u || ins.record) {
        error = "scalar floating-point unary operation has an invalid FPR or unsupported Rc form";
        return false;
    }
    const std::uint32_t base = static_cast<std::uint32_t>(offsetof(PPCState, fpr));
    const std::uint32_t source = base + static_cast<std::uint32_t>(ins.rb) * 8u;
    const std::uint32_t destination = base + static_cast<std::uint32_t>(ins.rd) * 8u;

    // FPRs are raw IEEE-754 binary64 bit patterns. On the little-endian ARM
    // host, the low word is at +0 and sign/exponent bits are in the high word
    // at +4. fmr/fneg/fabs are exact bitwise operations; no host FPU is used.
    e.EmitLoadState(5, source);
    e.EmitLoadState(6, source + 4u);
    if (ins.op == IROp::NegateFloat || ins.op == IROp::AbsoluteFloat) {
        std::uint16_t sign_mask = 0;
        if (!EncodeRotatedImmediate(0x80000000u, sign_mask)) {
            error = "internal ARM immediate cannot encode IEEE-754 sign bit";
            return false;
        }
        const std::uint8_t opcode = ins.op == IROp::NegateFloat ? 1u : 14u;
        // EOR toggles sign for fneg; BIC clears sign for fabs.
        e.Emit(DataProcImm(kCondAL, opcode, false, 6, 6, sign_mask));
    } else if (ins.op != IROp::MoveFloat) {
        error = "internal scalar floating-point unary opcode dispatch error";
        return false;
    }
    e.EmitStoreState(5, destination);
    e.EmitStoreState(6, destination + 4u);
    return true;
}

bool EmitInstruction(Emitter& e, const IRInstruction& ins, std::string& error) {
    constexpr std::uint8_t kLeft = 5;
    constexpr std::uint8_t kRight = 6;
    switch (ins.op) {
    case IROp::Nop:
        return true;
    case IROp::MoveFloat:
    case IROp::NegateFloat:
    case IROp::AbsoluteFloat:
        return EmitFloatUnary(e, ins, error);
    case IROp::MoveFromMSR:
        e.EmitLoadState(kLeft, static_cast<std::uint32_t>(offsetof(PPCState, msr)));
        e.EmitStoreRegister(kLeft, ins.rd);
        return true;
    case IROp::MoveToMSR:
        e.EmitLoadRegister(kLeft, ins.rd);
        e.EmitStoreState(kLeft, static_cast<std::uint32_t>(offsetof(PPCState, msr)));
        return true;
    case IROp::MoveFromSPR:
    case IROp::MoveToSPR: {
        std::uint32_t offset = 0;
        switch (ins.special_register) {
        case 1: offset = static_cast<std::uint32_t>(offsetof(PPCState, xer)); break;
        case 8: offset = static_cast<std::uint32_t>(offsetof(PPCState, lr)); break;
        case 9: offset = static_cast<std::uint32_t>(offsetof(PPCState, ctr)); break;
        case 26: offset = static_cast<std::uint32_t>(offsetof(PPCState, srr0)); break;
        case 27: offset = static_cast<std::uint32_t>(offsetof(PPCState, srr1)); break;
        case 912: case 913: case 914: case 915:
        case 916: case 917: case 918: case 919:
            offset = static_cast<std::uint32_t>(offsetof(PPCState, gqr)) +
                     4u * static_cast<std::uint32_t>(ins.special_register - 912u);
            break;
        case 920: offset = static_cast<std::uint32_t>(offsetof(PPCState, hid2)); break;
        case 1008: offset = static_cast<std::uint32_t>(offsetof(PPCState, hid0)); break;
        case 284: offset = static_cast<std::uint32_t>(offsetof(PPCState, timebase)); break; // TBL
        case 285: offset = static_cast<std::uint32_t>(offsetof(PPCState, timebase)) + 4u; break; // TBU
        case 287:
            if (ins.op == IROp::MoveToSPR) {
                error = "PVR is read-only";
                return false;
            }
            // Keep PVR as guest-provided state in the generic slot; the runtime
            // initializer can set the Broadway revision appropriate to its target.
            [[fallthrough]];
        default: {
            const std::int16_t slot = GenericSpecialRegisterStorageIndex(ins.special_register);
            if (slot < 0) {
                error = "unsupported PowerPC special register";
                return false;
            }
            offset = static_cast<std::uint32_t>(offsetof(PPCState, generic_spr_storage)) +
                     4u * static_cast<std::uint32_t>(slot);
            break;
        }
        }
        if (ins.op == IROp::MoveFromSPR) {
            e.EmitLoadState(kLeft, offset);
            e.EmitStoreRegister(kLeft, ins.rd);
        } else {
            e.EmitLoadRegister(kLeft, ins.rd);
            e.EmitStoreState(kLeft, offset);
        }
        return true;
    }
    case IROp::MoveFromTimeBase: {
        if (ins.special_register != 268u && ins.special_register != 269u) {
            error = "unsupported PowerPC time-base register";
            return false;
        }
        const std::uint32_t offset = static_cast<std::uint32_t>(offsetof(PPCState, timebase)) +
                                     (ins.special_register == 269u ? 4u : 0u);
        e.EmitLoadState(kLeft, offset);
        e.EmitStoreRegister(kLeft, ins.rd);
        return true;
    }
    case IROp::CountLeadingZeros:
        e.EmitLoadRegister(kLeft, ins.ra);
        // ARM CLZ is available on ARMv6K and computes PPC cntlzw exactly.
        e.Emit(0xE16F0F10u | (static_cast<std::uint32_t>(kLeft) << 12) | kLeft);
        e.EmitStoreRegister(kLeft, ins.rd);
        if (ins.record) EmitRecordCR0(e);
        return true;
    case IROp::LoadImmediate:
        e.EmitLoadConstant(kLeft, static_cast<std::uint32_t>(ins.immediate));
        e.EmitStoreRegister(kLeft, ins.rd);
        return true;
    case IROp::SubtractFromCarryImmediate:
    case IROp::SubtractFromCarry: {
        // PPC subtract-from forms compute RB/SIMM - RA. ARM SUBS sets C
        // exactly when the unsigned subtraction did not borrow, matching XER.CA.
        e.EmitLoadRegister(kLeft, ins.ra);
        if (ins.op == IROp::SubtractFromCarryImmediate)
            e.EmitLoadConstant(kRight, static_cast<std::uint32_t>(ins.immediate));
        else
            e.EmitLoadRegister(kRight, ins.rb);
        e.Emit(DataProcReg(2, true, kRight, kRight, kLeft)); // SUBS r6,r6,r5
        // Preserve the arithmetic result before the XER helper, which uses
        // r6 as a temporary while extracting ARM CPSR.C for PPC XER.CA.
        // STR and MOV (without S) leave the SUBS flags intact for that helper.
        e.EmitStoreRegister(kRight, ins.rd);
        if (ins.record)
            e.Emit(0xE1A05006u); // Preserve result in r5 for later CR0 recording.
        EmitUpdateXerCarryFromArm(e);
        if (ins.record)
            EmitRecordCR0(e);
        return true;
    }
    case IROp::MultiplyWord: {
        e.EmitLoadRegister(kLeft, ins.ra);
        e.EmitLoadRegister(kRight, ins.rb);
        // The low 32 bits of a 32x32 product are identical for signed and
        // unsigned multiplication; PPC mullw overflow does not affect result.
        e.Emit(0xE0000090u | (static_cast<std::uint32_t>(kLeft) << 16) |
               (static_cast<std::uint32_t>(kRight) << 8) | kLeft); // MUL r5,r5,r6
        e.EmitStoreRegister(kLeft, ins.rd);
        if (ins.record) EmitRecordCR0(e);
        return true;
    }
    case IROp::MultiplyHighUnsigned: {
        e.EmitLoadRegister(kLeft, ins.ra);
        e.EmitLoadRegister(kRight, ins.rb);
        // UMULL r7,r8,r5,r6: use distinct destination/source registers to
        // avoid architecturally constrained long-multiply register overlap.
        e.Emit(0xE0800090u | (8u << 16) | (7u << 12) |
               (static_cast<std::uint32_t>(kLeft) << 8) | kRight);
        e.Emit(0xE1A05008u); // MOV r5,r8; high product word is now in r5.
        e.EmitStoreRegister(kLeft, ins.rd);
        if (ins.record) EmitRecordCR0(e);
        return true;
    }
    case IROp::ShiftLeftRegister: {
        e.EmitLoadRegister(kLeft, ins.ra);
        e.EmitLoadRegister(kRight, ins.rb);
        e.Emit(DataProcImm(kCondAL, 0, false, kRight, kRight, 0x03Fu)); // RB & 63
        // ARM LSL by register yields zero for counts 32..63, as required by slw.
        e.Emit(0xE1A00010u | (static_cast<std::uint32_t>(kLeft) << 12) |
               (static_cast<std::uint32_t>(kRight) << 8) | kLeft); // MOV r5,r5,LSL r6
        e.EmitStoreRegister(kLeft, ins.rd);
        if (ins.record) EmitRecordCR0(e);
        return true;
    }
    case IROp::AndComplement:
        e.EmitLoadRegister(kLeft, ins.ra);
        e.EmitLoadRegister(kRight, ins.rb);
        e.Emit(DataProcReg(14, false, kLeft, kLeft, kRight)); // BIC source A by source B
        e.EmitStoreRegister(kLeft, ins.rd);
        if (ins.record) EmitRecordCR0(e);
        return true;
    case IROp::Negate:
        e.EmitLoadRegister(kLeft, ins.ra);
        e.Emit(DataProcImm(kCondAL, 3, false, kLeft, kLeft, 0)); // RSB r5,r5,#0
        e.EmitStoreRegister(kLeft, ins.rd);
        if (ins.record) EmitRecordCR0(e);
        return true;
    case IROp::SubtractFromExtended: {
        e.EmitLoadState(7, static_cast<std::uint32_t>(offsetof(PPCState, xer)));
        EmitMoveShiftRight(e, 7, 7, 29u);
        e.EmitLoadConstant(6, 1u);
        e.Emit(DataProcReg(0, false, 7, 7, 6)); // keep XER.CA only
        e.Emit(0xE3570001u); // CMP r7,#1: ARM carry becomes guest XER.CA
        e.EmitLoadRegister(kLeft, ins.ra);
        e.EmitLoadRegister(kRight, ins.rb);
        e.Emit(DataProcReg(6, true, kRight, kRight, kLeft)); // SBCS r6,r6,r5; C is the new XER.CA
        e.EmitStoreRegister(kRight, ins.rd);
        e.Emit(0xE10F7000u); // MRS r7,CPSR
        e.EmitLoadConstant(5, 0x20000000u);
        e.Emit(DataProcReg(0, false, 7, 7, 5)); // isolate carry flag
        e.EmitLoadState(8, static_cast<std::uint32_t>(offsetof(PPCState, xer)));
        e.Emit(DataProcReg(14, false, 8, 8, 5)); // clear old XER.CA
        e.Emit(DataProcReg(12, false, 8, 8, 7)); // install new XER.CA
        e.EmitStoreState(8, static_cast<std::uint32_t>(offsetof(PPCState, xer)));
        if (ins.record) {
            e.Emit(0xE1A05006u); // MOV r5,r6 for CR0 result recording
            EmitRecordCR0(e);
        }
        return true;
    }
    case IROp::Nor:
    case IROp::Nand:
        e.EmitLoadRegister(kLeft, ins.ra);
        e.EmitLoadRegister(kRight, ins.rb);
        // ORR or AND the sources
        e.Emit(DataProcReg(ins.op == IROp::Nor ? 12 : 0, false, kLeft, kLeft, kRight));
        e.Emit(DataProcReg(15, false, 0, kLeft, kLeft)); // MVN combined value
        e.EmitStoreRegister(kLeft, ins.rd);
        if (ins.record) EmitRecordCR0(e);
        return true;
    case IROp::ExtendSignByte:
    case IROp::ExtendSignHalfword: {
        const unsigned width_shift = ins.op == IROp::ExtendSignByte ? 24u : 16u;
        e.EmitLoadRegister(kLeft, ins.ra);
        EmitMoveShiftLeft(e, kLeft, kLeft, width_shift);
        EmitMoveShiftArithmeticRight(e, kLeft, kLeft, width_shift);
        e.EmitStoreRegister(kLeft, ins.rd);
        if (ins.record) EmitRecordCR0(e);
        return true;
    }
    case IROp::ShiftRightArithmeticImmediate: {
        e.EmitLoadRegister(kLeft, ins.ra);
        e.Emit(0xE1A07005u); // preserve original source in r7 for XER.CA
        EmitMoveShiftArithmeticRight(e, kLeft, kLeft, ins.shift);
        e.EmitStoreRegister(kLeft, ins.rd);
        if (ins.shift == 0u) {
            e.Emit(0xE3A08000u); // zero: no bits were shifted out
        } else {
            const std::uint32_t discarded_mask =
                (std::uint32_t{1} << ins.shift) - 1u;
            e.EmitLoadConstant(6, discarded_mask);
            e.Emit(DataProcReg(0, false, 7, 6, 6)); // r6 = discarded source bits
            EmitMoveShiftRight(e, 8, 7, 31u); // r8 = source sign bit
            e.Emit(0xE3560000u); // CMP r6,#0
            e.Emit(0x03A08000u); // MOVEQ r8,#0: CA only when negative bits were discarded
        }
        EmitMoveShiftLeft(e, 8, 8, 29u); // XER[CA] is bit 29
        e.EmitLoadState(6, static_cast<std::uint32_t>(offsetof(PPCState, xer)));
        e.EmitLoadConstant(7, 0x20000000u);
        e.Emit(DataProcReg(14, false, 6, 6, 7)); // clear old CA
        e.Emit(DataProcReg(12, false, 6, 6, 8)); // install new CA
        e.EmitStoreState(6, static_cast<std::uint32_t>(offsetof(PPCState, xer)));
        if (ins.record) EmitRecordCR0(e);
        return true;
    }
    case IROp::AddImmediate:
    case IROp::AddImmediateShifted: {
        if (ins.ra == 0) e.EmitLoadConstant(kLeft, 0);
        else e.EmitLoadRegister(kLeft, ins.ra);
        std::uint32_t imm = static_cast<std::uint32_t>(ins.immediate);
        if (ins.op == IROp::AddImmediateShifted) imm <<= 16;
        e.EmitLoadConstant(kRight, imm);
        e.Emit(DataProcReg(4, false, kLeft, kLeft, kRight));
        e.EmitStoreRegister(kLeft, ins.rd);
        return true;
    }
    case IROp::AddImmediateCarry: {
        // Unlike addi/addis, addic uses GPR[RA] even when RA is zero.
        // In particular, addic. r0,r0,-1 must decrement the guest r0 value.
        e.EmitLoadRegister(kLeft, ins.ra);
        e.EmitLoadConstant(kRight, static_cast<std::uint32_t>(ins.immediate));
        e.Emit(DataProcReg(4, true, kLeft, kLeft, kRight)); // ADDS sets ARM carry
        e.Emit(0xE10F7000u); // MRS r7,CPSR; PPC XER.CA follows ARM carry from this addition
        e.EmitLoadConstant(6, 0x20000000u);
        e.Emit(DataProcReg(0, false, 7, 7, 6)); // isolate CPSR.C (bit 29)
        e.EmitLoadState(8, static_cast<std::uint32_t>(offsetof(PPCState, xer)));
        e.Emit(DataProcReg(14, false, 8, 8, 6)); // clear existing XER.CA
        e.Emit(DataProcReg(12, false, 8, 8, 7)); // set XER.CA from CPSR.C
        e.EmitStoreState(8, static_cast<std::uint32_t>(offsetof(PPCState, xer)));
        e.EmitStoreRegister(kLeft, ins.rd);
        if (ins.record) EmitRecordCR0(e);
        return true;
    }
    case IROp::MultiplyImmediate: {
        // Unlike addi/addis, mulli uses GPR[RA] even when RA is zero. MM9's AX
        // buffer rotation uses "mulli r0,r0,3" for its modulo-3 index.
        e.EmitLoadRegister(kLeft, ins.ra);
        e.EmitLoadConstant(kRight, static_cast<std::uint32_t>(ins.immediate));
        e.Emit(0xE0000090u | (static_cast<std::uint32_t>(kLeft) << 16) |
               (static_cast<std::uint32_t>(kRight) << 8) | kLeft);
        e.EmitStoreRegister(kLeft, ins.rd);
        return true;
    }
    case IROp::OrImmediate:
    case IROp::XorImmediate:
    case IROp::AndImmediate: {
        e.EmitLoadRegister(kLeft, ins.ra);
        e.EmitLoadConstant(kRight, static_cast<std::uint32_t>(ins.immediate));
        const std::uint8_t opcode = ins.op == IROp::OrImmediate ? 12u :
                                    ins.op == IROp::XorImmediate ? 1u : 0u;
        e.Emit(DataProcReg(opcode, false, kLeft, kLeft, kRight));
        e.EmitStoreRegister(kLeft, ins.rd);
        if (ins.record) EmitRecordCR0(e);
        return true;
    }
    case IROp::Add:
    case IROp::SubtractFrom:
    case IROp::And:
    case IROp::Or:
    case IROp::Xor: {
        e.EmitLoadRegister(kLeft, ins.ra);
        e.EmitLoadRegister(kRight, ins.rb);
        std::uint8_t opcode = 4;
        if (ins.op == IROp::SubtractFrom) opcode = 2;
        if (ins.op == IROp::And) opcode = 0;
        if (ins.op == IROp::Or) opcode = 12;
        if (ins.op == IROp::Xor) opcode = 1;
        if (ins.op == IROp::SubtractFrom)
            e.Emit(DataProcReg(opcode, false, kRight, kLeft, kLeft));
        else
            e.Emit(DataProcReg(opcode, false, kLeft, kLeft, kRight));
        e.EmitStoreRegister(kLeft, ins.rd);
        if (ins.record) EmitRecordCR0(e);
        return true;
    }
    default: {
        std::ostringstream out;
        out << "no ARMv6K lowering for PPC IR op " << IROpName(ins.op);
        error = out.str();
        return false;
    }
    }
}

void EmitAddress(Emitter& e, const IRInstruction& ins) {
    if (ins.ra == 0u) e.EmitLoadConstant(5, 0);
    else e.EmitLoadRegister(5, ins.ra);
    if (ins.indexed) {
        e.EmitLoadRegister(6, ins.rb);
    } else {
        e.EmitLoadConstant(6, static_cast<std::uint32_t>(ins.immediate));
    }
    e.Emit(DataProcReg(4, false, 5, 5, 6)); // ADD r5,r5,r6
}

void EmitMemoryAccess(Emitter& e, const IRInstruction& ins,
                      std::vector<std::size_t>& fault_branches) {
    constexpr std::uint32_t kPcOffset = static_cast<std::uint32_t>(offsetof(PPCState, pc));
    constexpr std::uint32_t kFaultOffset = static_cast<std::uint32_t>(offsetof(PPCState, memory_fault));
    EmitAddress(e, ins); // r5 = effective guest address
    e.Emit(0xE1A07005u); // MOV r7,r5; callee-saved across the AAPCS helper call
    e.EmitLoadConstant(6, ins.guest_address);
    e.EmitStoreState(6, kPcOffset); // retain the faulting guest PC until the block completes

    const bool is_load = ins.op == IROp::LoadWord ||
                         ins.op == IROp::LoadByte ||
                         ins.op == IROp::LoadHalfword ||
                         ins.op == IROp::LoadHalfwordAlgebraic;
    const bool is_byte = ins.op == IROp::LoadByte || ins.op == IROp::StoreByte;
    const bool is_halfword = ins.op == IROp::LoadHalfword ||
                             ins.op == IROp::LoadHalfwordAlgebraic ||
                             ins.op == IROp::StoreHalfword;
    if (!is_load) {
        e.EmitLoadRegister(6, ins.rd); // store value before callback clobbers caller-saved regs
        if (ins.byte_reverse && !is_byte) {
            // ARMv6 REV reverses all bytes; REV16 reverses bytes within
            // each halfword, leaving the low 16-bit value correctly swapped.
            e.Emit(is_halfword ? 0xE6BF6FB6u : 0xE6BF6F36u);
        }
    }
    e.Emit(0xE1A00004u); // MOV r0,r4 (PPCState*)
    e.Emit(0xE1A01007u); // MOV r1,r7 (guest address)
    if (!is_load) e.Emit(0xE1A02006u); // MOV r2,r6 (store value; callback narrows it)
    std::uint32_t callback_offset = 0;
    if (is_byte)
        callback_offset = static_cast<std::uint32_t>(is_load ? offsetof(PPCState, load8_callback) : offsetof(PPCState, store8_callback));
    else if (is_halfword)
        callback_offset = static_cast<std::uint32_t>(is_load ? offsetof(PPCState, load16_callback) : offsetof(PPCState, store16_callback));
    else
        callback_offset = static_cast<std::uint32_t>(is_load ? offsetof(PPCState, load32_callback) : offsetof(PPCState, store32_callback));
    e.EmitLoadState(12, callback_offset); // LDR ip,[state,#width-specific callback]
    e.Emit(0xE35C0000u); // CMP ip,#0
    fault_branches.push_back(e.EmitBranch(kCondEQ));
    e.Emit(0xE12FFF3Cu); // BLX ip
    if (is_load) {
        e.Emit(0xE1A06000u); // MOV r6,r0 (preserve load result)
        if (ins.byte_reverse && !is_byte)
            e.Emit(is_halfword ? 0xE6BF6FB6u : 0xE6BF6F36u);
    }
    e.EmitLoadState(0, kFaultOffset);
    e.Emit(0xE3500000u); // CMP r0,#0
    fault_branches.push_back(e.EmitBranch(kCondNE));
    if (is_load) {
        if (ins.op == IROp::LoadHalfwordAlgebraic) {
            EmitMoveShiftLeft(e, 6, 6, 16u);
            EmitMoveShiftArithmeticRight(e, 6, 6, 16u);
        }
        e.EmitStoreRegister(6, ins.rd);
    }
    if (ins.update) e.EmitStoreRegister(7, ins.ra); // update RA only after successful memory access
}

void EmitFloatingMemoryAccess(Emitter& e, const IRInstruction& ins,
                              std::vector<std::size_t>& fault_branches) {
    constexpr std::uint32_t kPcOffset = static_cast<std::uint32_t>(offsetof(PPCState, pc));
    constexpr std::uint32_t kFaultOffset = static_cast<std::uint32_t>(offsetof(PPCState, memory_fault));
    EmitAddress(e, ins); // r5 = guest effective address
    e.Emit(0xE1A07005u); // preserve address in callee-saved r7
    e.EmitLoadConstant(6, ins.guest_address);
    e.EmitStoreState(6, kPcOffset);
    e.Emit(0xE1A00004u); // r0 = PPCState*
    e.Emit(0xE1A01007u); // r1 = guest address
    e.EmitLoadConstant(2, ins.rd); // r2 = FPR index

    std::uint32_t callback_offset = 0;
    switch (ins.op) {
    case IROp::LoadFloatSingle:
        callback_offset = static_cast<std::uint32_t>(offsetof(PPCState, load_f32_to_fpr_callback));
        break;
    case IROp::LoadFloatDouble:
        callback_offset = static_cast<std::uint32_t>(offsetof(PPCState, load_f64_to_fpr_callback));
        break;
    case IROp::StoreFloatSingle:
        callback_offset = static_cast<std::uint32_t>(offsetof(PPCState, store_f32_from_fpr_callback));
        break;
    case IROp::StoreFloatDouble:
        callback_offset = static_cast<std::uint32_t>(offsetof(PPCState, store_f64_from_fpr_callback));
        break;
    default:
        throw "internal floating memory opcode dispatch error";
    }
    e.EmitLoadState(12, callback_offset); // callback(state,address,fpr_index)
    e.Emit(0xE35C0000u); // CMP ip,#0
    fault_branches.push_back(e.EmitBranch(kCondEQ));
    e.Emit(kBlxR12);
    e.EmitLoadState(0, kFaultOffset);
    e.Emit(0xE3500000u); // CMP r0,#0
    fault_branches.push_back(e.EmitBranch(kCondNE));
    if (ins.update)
        e.EmitStoreRegister(7, ins.ra); // update only after successful callback
}


void EmitIntegerRuntime(Emitter& e, const IRInstruction& ins,
                        std::vector<std::size_t>& fault_branches) {
    constexpr std::uint32_t kPcOffset = static_cast<std::uint32_t>(offsetof(PPCState, pc));
    constexpr std::uint32_t kFaultOffset = static_cast<std::uint32_t>(offsetof(PPCState, memory_fault));
    constexpr std::uint32_t kCallbackOffset = static_cast<std::uint32_t>(offsetof(PPCState, integer_callback));
    // Integer helper receives (PPCState*, original guest instruction word).
    // Keeping the original encoding preserves Rc/OE and special field details.
    e.EmitLoadConstant(5, ins.guest_address);
    e.EmitStoreState(5, kPcOffset);
    e.Emit(0xE1A00004u); // r0 = PPCState*
    e.EmitLoadConstant(1, ins.guest_word); // r1 = guest instruction encoding
    e.EmitLoadState(12, kCallbackOffset);
    e.Emit(0xE35C0000u); // CMP ip,#0
    fault_branches.push_back(e.EmitBranch(kCondEQ));
    e.Emit(kBlxR12);
    e.EmitLoadState(0, kFaultOffset);
    e.Emit(0xE3500000u); // CMP r0,#0
    fault_branches.push_back(e.EmitBranch(kCondNE));
}

void EmitScalarFloatArithmetic(Emitter& e, const IRInstruction& ins,
                               std::vector<std::size_t>& fault_branches) {
    constexpr std::uint32_t kPcOffset = static_cast<std::uint32_t>(offsetof(PPCState, pc));
    constexpr std::uint32_t kFaultOffset = static_cast<std::uint32_t>(offsetof(PPCState, memory_fault));
    constexpr std::uint32_t kCallbackOffset = static_cast<std::uint32_t>(offsetof(PPCState, scalar_fp_callback));
    // The runtime helper receives (PPCState*, original guest instruction word).
    // Keeping the raw word preserves the A-form FRC operand encoding for fmul.
    e.EmitLoadConstant(5, ins.guest_address);
    e.EmitStoreState(5, kPcOffset);
    e.Emit(0xE1A00004u); // r0 = PPCState*
    e.EmitLoadConstant(1, ins.guest_word); // r1 = guest instruction encoding
    e.EmitLoadState(12, kCallbackOffset);
    e.Emit(0xE35C0000u); // CMP ip,#0
    fault_branches.push_back(e.EmitBranch(kCondEQ));
    e.Emit(kBlxR12);
    e.EmitLoadState(0, kFaultOffset);
    e.Emit(0xE3500000u); // CMP r0,#0
    fault_branches.push_back(e.EmitBranch(kCondNE));
}

void EmitDataCacheBlockZero(Emitter& e, const IRInstruction& ins,
                             std::vector<std::size_t>& fault_branches) {
    constexpr std::uint32_t kPcOffset = static_cast<std::uint32_t>(offsetof(PPCState, pc));
    constexpr std::uint32_t kFaultOffset = static_cast<std::uint32_t>(offsetof(PPCState, memory_fault));
    constexpr std::uint32_t kCallbackOffset = static_cast<std::uint32_t>(offsetof(PPCState, dcbz_callback));
    EmitAddress(e, ins); // r5 = EA; runtime aligns it to the 32-byte Gekko block.
    e.EmitLoadConstant(6, ins.guest_address);
    e.EmitStoreState(6, kPcOffset);
    e.Emit(0xE1A00004u); // r0 = PPCState*
    e.Emit(0xE1A01005u); // r1 = guest effective address
    e.EmitLoadState(12, kCallbackOffset);
    e.Emit(0xE35C0000u); // CMP ip,#0
    fault_branches.push_back(e.EmitBranch(kCondEQ));
    e.Emit(kBlxR12);
    e.EmitLoadState(0, kFaultOffset);
    e.Emit(0xE3500000u); // CMP r0,#0
    fault_branches.push_back(e.EmitBranch(kCondNE));
}

// psq_l/psq_lu/psq_lx/psq_lux and the store forms. The runtime callback
// receives (PPCState*, guest effective address, original guest word) and decodes
// W/I/FRT itself, reading the selected GQR from PPCState.
void EmitPairedQuantizedMemory(Emitter& e, const IRInstruction& ins,
                               std::vector<std::size_t>& fault_branches) {
    constexpr std::uint32_t kPcOffset = static_cast<std::uint32_t>(offsetof(PPCState, pc));
    constexpr std::uint32_t kFaultOffset = static_cast<std::uint32_t>(offsetof(PPCState, memory_fault));
    const std::uint32_t callback_offset = static_cast<std::uint32_t>(
        ins.op == IROp::LoadPairedQuantized ? offsetof(PPCState, psq_load_callback)
                                            : offsetof(PPCState, psq_store_callback));
    EmitAddress(e, ins); // r5 = effective address
    e.Emit(0xE1A07005u); // MOV r7,r5 (callee-saved)
    e.EmitLoadConstant(6, ins.guest_address);
    e.EmitStoreState(6, kPcOffset);
    e.Emit(0xE1A00004u); // r0 = PPCState*
    e.Emit(0xE1A01007u); // r1 = effective address
    e.EmitLoadConstant(2, ins.guest_word); // r2 = guest instruction word
    e.EmitLoadState(12, callback_offset);
    e.Emit(0xE35C0000u); // CMP ip,#0
    fault_branches.push_back(e.EmitBranch(kCondEQ));
    e.Emit(kBlxR12);
    e.EmitLoadState(0, kFaultOffset);
    e.Emit(0xE3500000u); // CMP r0,#0
    fault_branches.push_back(e.EmitBranch(kCondNE));
    if (ins.update) e.EmitStoreRegister(7, ins.ra); // update RA only after success
}

// Non-memory paired-single instructions: callback(PPCState*, guest word).
void EmitPairedSingleOperation(Emitter& e, const IRInstruction& ins,
                               std::vector<std::size_t>& fault_branches) {
    constexpr std::uint32_t kPcOffset = static_cast<std::uint32_t>(offsetof(PPCState, pc));
    constexpr std::uint32_t kFaultOffset = static_cast<std::uint32_t>(offsetof(PPCState, memory_fault));
    constexpr std::uint32_t kCallbackOffset = static_cast<std::uint32_t>(offsetof(PPCState, paired_single_callback));
    e.EmitLoadConstant(5, ins.guest_address);
    e.EmitStoreState(5, kPcOffset);
    e.Emit(0xE1A00004u); // r0 = PPCState*
    e.EmitLoadConstant(1, ins.guest_word);
    e.EmitLoadState(12, kCallbackOffset);
    e.Emit(0xE35C0000u); // CMP ip,#0
    fault_branches.push_back(e.EmitBranch(kCondEQ));
    e.Emit(kBlxR12);
    e.EmitLoadState(0, kFaultOffset);
    e.Emit(0xE3500000u); // CMP r0,#0
    fault_branches.push_back(e.EmitBranch(kCondNE));
}

void EmitBranch(Emitter& e, const IRInstruction& ins, std::vector<std::size_t>& local_branches) {
    constexpr std::uint32_t kLrOffset = static_cast<std::uint32_t>(offsetof(PPCState, lr));
    constexpr std::uint32_t kCtrOffset = static_cast<std::uint32_t>(offsetof(PPCState, ctr));
    constexpr std::uint32_t kCrOffset = static_cast<std::uint32_t>(offsetof(PPCState, cr));
    constexpr std::uint32_t kPcOffset = static_cast<std::uint32_t>(offsetof(PPCState, pc));
    const std::uint32_t next_pc = ins.guest_address + 4u;
    if (ins.record) {
        e.EmitLoadConstant(5, next_pc);
        e.EmitStoreState(5, kLrOffset);
    }
    if (ins.op == IROp::Branch) {
        e.EmitLoadConstant(5, ins.target);
        e.EmitStoreState(5, kPcOffset);
        return;
    }

    // PPC bc: decrement/test CTR unless BO[2] disables it; test CR[BI]
    // unless BO[0] disables it. Any failed predicate selects fallthrough.
    if ((ins.bo & 0x04u) == 0u) {
        e.EmitLoadState(5, kCtrOffset);
        e.Emit(0xE2455001u); // SUB r5,r5,#1 (32-bit wrap, no flags required)
        e.EmitStoreState(5, kCtrOffset);
        e.Emit(0xE3550000u); // CMP r5,#0
        const std::uint8_t fail_condition = (ins.bo & 0x02u) ? kCondNE : kCondEQ;
        local_branches.push_back(e.EmitBranch(fail_condition));
    }
    if ((ins.bo & 0x10u) == 0u) {
        e.EmitLoadState(5, kCrOffset);
        const unsigned shift = 31u - ins.bi;
        e.Emit(0xE1A05025u | (shift << 7)); // MOV r5,r5,LSR #shift
        e.Emit(0xE2055001u); // AND r5,r5,#1
        e.Emit(0xE3550000u); // CMP r5,#0
        const std::uint8_t expected = (ins.bo & 0x08u) ? 1u : 0u;
        local_branches.push_back(e.EmitBranch(expected ? kCondEQ : kCondNE));
    }
    e.EmitLoadConstant(5, ins.target);
    e.EmitStoreState(5, kPcOffset);
    const std::size_t to_epilogue = e.EmitBranch(kCondAL);
    const std::size_t fallthrough = e.words.size();
    e.EmitLoadConstant(5, next_pc);
    e.EmitStoreState(5, kPcOffset);
    const std::size_t epilogue_branch = e.EmitBranch(kCondAL);
    const std::size_t epilogue = e.words.size();
    e.SetBranchTarget(to_epilogue, epilogue);
    e.SetBranchTarget(epilogue_branch, epilogue);
    for (std::size_t fixup : local_branches) e.SetBranchTarget(fixup, fallthrough);
}

void EmitExceptionCallback(Emitter& e, const IRInstruction& ins,
                           std::uint32_t callback_offset) {
    constexpr std::uint32_t kPcOffset = static_cast<std::uint32_t>(offsetof(PPCState, pc));
    constexpr std::uint32_t kFaultOffset = static_cast<std::uint32_t>(offsetof(PPCState, exception_fault));
    constexpr std::uint32_t kCallbackUnavailable = 1u;

    // Preserve the faulting instruction address for diagnostics. The runtime
    // callback writes the architectural next PC/vector into PPCState.
    e.EmitLoadConstant(5, ins.guest_address);
    e.EmitStoreState(5, kPcOffset);
    e.Emit(0xE1A00004u); // r0 = PPCState*
    e.EmitLoadConstant(1, ins.guest_address); // r1 = guest instruction address
    e.EmitLoadState(12, callback_offset);
    e.Emit(0xE35C0000u); // CMP ip,#0
    const std::size_t callback_missing = e.EmitBranch(kCondEQ);
    e.Emit(kBlxR12);
    const std::size_t callback_done = e.EmitBranch(kCondAL);
    const std::size_t missing_handler = e.words.size();
    e.EmitLoadConstant(5, kCallbackUnavailable);
    e.EmitStoreState(5, kFaultOffset);
    const std::size_t done = e.words.size();
    e.SetBranchTarget(callback_missing, missing_handler);
    e.SetBranchTarget(callback_done, done);
}

void EmitTrapWordImmediate(Emitter& e, const IRInstruction& ins,
                           std::vector<std::size_t>& program_exception_branches) {
    if (ins.trap_option == 0u)
        return;

    constexpr std::uint32_t kProgramExceptionCallbackOffset =
        static_cast<std::uint32_t>(offsetof(PPCState, program_exception_callback));
    e.EmitLoadRegister(5, ins.ra);
    e.EmitLoadConstant(6, static_cast<std::uint32_t>(ins.immediate));
    e.Emit(DataProcReg(10, true, 5, 0, 6)); // CMP r5,r6; guest CR/XER are untouched.

    std::vector<std::size_t> trap_branches;
    if ((ins.trap_option & 0x01u) != 0u) trap_branches.push_back(e.EmitBranch(kCondLT));
    if ((ins.trap_option & 0x02u) != 0u) trap_branches.push_back(e.EmitBranch(kCondGT));
    if ((ins.trap_option & 0x04u) != 0u) trap_branches.push_back(e.EmitBranch(kCondEQ));
    if ((ins.trap_option & 0x08u) != 0u) trap_branches.push_back(e.EmitBranch(kCondCC));
    if ((ins.trap_option & 0x10u) != 0u) trap_branches.push_back(e.EmitBranch(kCondHI));
    if (trap_branches.empty())
        return;

    const std::size_t no_trap = e.EmitBranch(kCondAL);
    const std::size_t trap_handler = e.words.size();
    EmitExceptionCallback(e, ins, kProgramExceptionCallbackOffset);
    program_exception_branches.push_back(e.EmitBranch(kCondAL));
    const std::size_t done = e.words.size();
    e.SetBranchTarget(no_trap, done);
    for (const std::size_t branch : trap_branches)
        e.SetBranchTarget(branch, trap_handler);
}

void EmitPvrWrite(Emitter& e, const IRInstruction& ins,
                  std::vector<std::size_t>& program_exception_branches) {
    constexpr std::uint32_t kMsrOffset = static_cast<std::uint32_t>(offsetof(PPCState, msr));
    constexpr std::uint32_t kProgramExceptionCallbackOffset =
        static_cast<std::uint32_t>(offsetof(PPCState, program_exception_callback));
    constexpr std::uint32_t kMsrProblemState = 0x00004000u; // MSR[PR]

    // PowerPC 750/Broadway: mtspr PVR in supervisor mode is a no-op.
    // In problem state, access to the supervisor-only PVR raises a Program exception.
    e.EmitLoadState(5, kMsrOffset);
    e.EmitLoadConstant(6, kMsrProblemState);
    e.Emit(DataProcReg(0, false, 5, 5, 6)); // AND r5,r5,r6
    e.Emit(0xE3550000u); // CMP r5,#0
    const std::size_t supervisor_path = e.EmitBranch(kCondEQ);

    EmitExceptionCallback(e, ins, kProgramExceptionCallbackOffset);
    program_exception_branches.push_back(e.EmitBranch(kCondAL));
    e.SetBranchTarget(supervisor_path, e.words.size());
}

bool EmitBranchIndirect(Emitter& e, const IRInstruction& ins,
                        std::vector<std::size_t>& local_branches,
                        std::string& error) {
    constexpr std::uint32_t kLrOffset = static_cast<std::uint32_t>(offsetof(PPCState, lr));
    constexpr std::uint32_t kCtrOffset = static_cast<std::uint32_t>(offsetof(PPCState, ctr));
    constexpr std::uint32_t kCrOffset = static_cast<std::uint32_t>(offsetof(PPCState, cr));
    constexpr std::uint32_t kPcOffset = static_cast<std::uint32_t>(offsetof(PPCState, pc));
    const std::uint64_t next_pc64 = static_cast<std::uint64_t>(ins.guest_address) + 4u;
    if (next_pc64 > std::numeric_limits<std::uint32_t>::max()) {
        error = "indirect branch fallthrough/LR address wraps the guest address space";
        return false;
    }
    const std::uint32_t next_pc = static_cast<std::uint32_t>(next_pc64);

    if (ins.indirect_ctr && (ins.bo & 0x04u) == 0u) {
        error = "bcctr/bctrl cannot request CTR decrement/test because CTR supplies the target";
        return false;
    }

    // Capture the target before updating LR: bclrl must branch to the old LR.
    e.EmitLoadState(7, ins.indirect_ctr ? kCtrOffset : kLrOffset);
    std::uint16_t low_bits = 0;
    if (!EncodeRotatedImmediate(3u, low_bits)) {
        error = "ARM immediate encoder could not represent the indirect target alignment mask";
        return false;
    }
    e.Emit(DataProcImm(kCondAL, 14, false, 7, 7, low_bits)); // BIC r7,r7,#3

    if (ins.record) {
        e.EmitLoadConstant(5, next_pc);
        e.EmitStoreState(5, kLrOffset);
    }

    if (!ins.indirect_ctr && (ins.bo & 0x04u) == 0u) {
        e.EmitLoadState(5, kCtrOffset);
        e.Emit(0xE2455001u); // SUB r5,r5,#1
        e.EmitStoreState(5, kCtrOffset);
        e.Emit(0xE3550000u); // CMP r5,#0
        const std::uint8_t fail_condition = (ins.bo & 0x02u) ? kCondNE : kCondEQ;
        local_branches.push_back(e.EmitBranch(fail_condition));
    }
    if ((ins.bo & 0x10u) == 0u) {
        e.EmitLoadState(5, kCrOffset);
        const unsigned shift = 31u - ins.bi;
        e.Emit(0xE1A05025u | (shift << 7)); // MOV r5,r5,LSR #shift
        e.Emit(0xE2055001u); // AND r5,r5,#1
        e.Emit(0xE3550000u); // CMP r5,#0
        const std::uint8_t expected = (ins.bo & 0x08u) ? 1u : 0u;
        local_branches.push_back(e.EmitBranch(expected ? kCondEQ : kCondNE));
    }

    e.EmitStoreState(7, kPcOffset); // taken: dispatch target from LR/CTR
    const std::size_t to_epilogue = e.EmitBranch(kCondAL);
    const std::size_t fallthrough = e.words.size();
    e.EmitLoadConstant(5, next_pc);
    e.EmitStoreState(5, kPcOffset);
    const std::size_t fallthrough_to_epilogue = e.EmitBranch(kCondAL);
    const std::size_t epilogue = e.words.size();
    e.SetBranchTarget(to_epilogue, epilogue);
    e.SetBranchTarget(fallthrough_to_epilogue, epilogue);
    for (std::size_t fixup : local_branches)
        e.SetBranchTarget(fixup, fallthrough);
    return true;
}

std::string HexAddress(std::uint32_t address) {
    std::ostringstream out;
    out << "0x" << std::hex << std::uppercase << address;
    return out.str();
}
} // namespace

static bool ValidateBlock(const std::vector<IRInstruction>& block,
                          ARMv6KCodegenResult& result, bool& has_terminator) {
    if (block.empty()) {
        result.error = "cannot compile an empty PPC basic block";
        return false;
    }
    has_terminator = false;
    for (std::size_t i = 0; i < block.size(); ++i) {
        const std::uint64_t expected = static_cast<std::uint64_t>(block.front().guest_address) + i * 4u;
        if (expected > std::numeric_limits<std::uint32_t>::max() ||
            block[i].guest_address != static_cast<std::uint32_t>(expected)) {
            result.error = "PPC IR instructions are not one contiguous, aligned basic block";
            return false;
        }
        if ((block[i].guest_address & 3u) != 0) {
            result.error = "PPC IR contains an unaligned guest instruction address";
            return false;
        }
        if (block[i].rd > 31u || block[i].ra > 31u || block[i].rb > 31u ||
            block[i].bo > 31u || block[i].bi > 31u) {
            result.unsupported_addresses.push_back(block[i].guest_address);
            result.error = "PPC IR register or branch field is outside its architectural range at " +
                           HexAddress(block[i].guest_address);
            return false;
        }
        const bool terminator = block[i].op == IROp::Branch ||
                                block[i].op == IROp::BranchConditional ||
                                block[i].op == IROp::BranchIndirect ||
                                block[i].op == IROp::SystemCall ||
                                block[i].op == IROp::ReturnFromInterrupt;
        if (has_terminator || (terminator && i + 1u != block.size())) {
            result.unsupported_addresses.push_back(block[i].guest_address);
            result.error = "control-flow terminator must be the final instruction in a basic block at " +
                           HexAddress(block[i].guest_address);
            return false;
        }
        has_terminator = terminator;
        if ((block[i].op == IROp::MoveFromSPR || block[i].op == IROp::MoveToSPR) &&
            !IsModeledSpecialRegister(block[i].special_register)) {
            result.unsupported_addresses.push_back(block[i].guest_address);
        }
        if ((block[i].op == IROp::MoveFromTimeBase &&
             block[i].special_register != 268u && block[i].special_register != 269u) ||
            block[i].op == IROp::Unsupported ||
            (block[i].op == IROp::MoveCRField &&
             (block[i].cr_field > 7u || block[i].ra > 7u)) ||
            ((block[i].op == IROp::CompareSignedImmediate ||
              block[i].op == IROp::CompareUnsignedImmediate ||
              block[i].op == IROp::CompareSignedRegister ||
              block[i].op == IROp::CompareUnsignedRegister) &&
             (block[i].compare_64bit || block[i].cr_field > 7u)) ||
            ((block[i].op == IROp::FloatCompareOrdered ||
              block[i].op == IROp::FloatCompareUnordered) && block[i].cr_field > 7u)) {
            result.unsupported_addresses.push_back(block[i].guest_address);
        }
        const bool float_load = block[i].op == IROp::LoadFloatSingle ||
                                block[i].op == IROp::LoadFloatDouble;
        const bool float_store = block[i].op == IROp::StoreFloatSingle ||
                                 block[i].op == IROp::StoreFloatDouble;
        if ((float_load || float_store) && block[i].update && block[i].ra == 0u)
            result.unsupported_addresses.push_back(block[i].guest_address);
        if ((block[i].op == IROp::LoadPairedQuantized || block[i].op == IROp::StorePairedQuantized) &&
            (block[i].paired_i > 7u || (block[i].update && block[i].ra == 0u)))
            result.unsupported_addresses.push_back(block[i].guest_address);
        const bool load_memory = block[i].op == IROp::LoadWord ||
                                 block[i].op == IROp::LoadByte ||
                                 block[i].op == IROp::LoadHalfword ||
                                 block[i].op == IROp::LoadHalfwordAlgebraic;
        const bool store_memory = block[i].op == IROp::StoreWord ||
                                  block[i].op == IROp::StoreByte ||
                                  block[i].op == IROp::StoreHalfword;
        if ((load_memory || store_memory) && block[i].update &&
            (block[i].ra == 0u || (load_memory && block[i].rd == block[i].ra))) {
            result.unsupported_addresses.push_back(block[i].guest_address);
        }
    }
    if (!result.unsupported_addresses.empty()) {
        result.error = "basic block contains unsupported or architecturally invalid instructions";
        return false;
    }
    return true;
}

static void FinishBlock(Emitter& emitter, ARMv6KCodegenResult& result,
                        std::size_t hot_words = ~std::size_t{0}) {
    if (hot_words != ~std::size_t{0}) {
        // Distances between the two parts are not known yet.
        const auto crosses = [&](const BranchFixup& fixup) {
            if ((fixup.instruction_index < hot_words) == (fixup.target_index < hot_words)) return false;
            result.split_branches.push_back({static_cast<std::uint32_t>(fixup.instruction_index),
                                             static_cast<std::uint32_t>(fixup.target_index)});
            return true;
        };
        emitter.branches.erase(std::remove_if(emitter.branches.begin(), emitter.branches.end(), crosses),
                               emitter.branches.end());
        result.hot_words = static_cast<std::uint32_t>(hot_words);
    }
    if (!emitter.Finalize(result.error)) return;
    result.arm_words = std::move(emitter.words);
    result.little_endian_bytes.reserve(result.arm_words.size() * 4u);
    for (std::uint32_t word : result.arm_words) {
        result.little_endian_bytes.push_back(static_cast<std::uint8_t>(word));
        result.little_endian_bytes.push_back(static_cast<std::uint8_t>(word >> 8));
        result.little_endian_bytes.push_back(static_cast<std::uint8_t>(word >> 16));
        result.little_endian_bytes.push_back(static_cast<std::uint8_t>(word >> 24));
    }
    result.success = true;
}

ARMv6KCodegenResult CompileBasicBlock(const std::vector<IRInstruction>& block) {
    ARMv6KCodegenResult result;
    bool has_terminator = false;
    if (!ValidateBlock(block, result, has_terminator)) return result;

    Emitter emitter;
    emitter.Emit(kPushR4R8LR);
    emitter.Emit(kMovR4R0);
    std::vector<std::size_t> memory_fault_branches;
    std::vector<std::size_t> program_exception_branches;
    try {
        for (const IRInstruction& ins : block) {
            if (ins.op == IROp::LoadMultipleWord || ins.op == IROp::StoreMultipleWord) {
                const IROp scalar_op = ins.op == IROp::LoadMultipleWord ?
                                       IROp::LoadWord : IROp::StoreWord;
                for (unsigned reg = ins.rd; reg < 32u; ++reg) {
                    IRInstruction scalar = ins;
                    scalar.op = scalar_op;
                    scalar.rd = static_cast<std::uint8_t>(reg);
                    scalar.immediate = ins.immediate +
                        static_cast<std::int32_t>((reg - ins.rd) * 4u);
                    scalar.indexed = false;
                    scalar.update = false;
                    EmitMemoryAccess(emitter, scalar, memory_fault_branches);
                }
            } else if (ins.op == IROp::LoadWord || ins.op == IROp::StoreWord ||
                ins.op == IROp::LoadByte || ins.op == IROp::StoreByte ||
                ins.op == IROp::LoadHalfword || ins.op == IROp::LoadHalfwordAlgebraic ||
                ins.op == IROp::StoreHalfword) {
                EmitMemoryAccess(emitter, ins, memory_fault_branches);
            } else if (ins.op == IROp::LoadFloatSingle ||
                       ins.op == IROp::LoadFloatDouble ||
                       ins.op == IROp::StoreFloatSingle ||
                       ins.op == IROp::StoreFloatDouble) {
                EmitFloatingMemoryAccess(emitter, ins, memory_fault_branches);
            } else if (ins.op == IROp::LoadPairedQuantized ||
                       ins.op == IROp::StorePairedQuantized) {
                EmitPairedQuantizedMemory(emitter, ins, memory_fault_branches);
            } else if (ins.op == IROp::PairedSingleOp) {
                EmitPairedSingleOperation(emitter, ins, memory_fault_branches);
            } else if (ins.op == IROp::CompareSignedImmediate ||
                       ins.op == IROp::CompareUnsignedImmediate ||
                       ins.op == IROp::CompareSignedRegister ||
                       ins.op == IROp::CompareUnsignedRegister) {
                std::string compare_error;
                if (!EmitCompare(emitter, ins, compare_error)) {
                    result.unsupported_addresses.push_back(ins.guest_address);
                    result.error = compare_error + " at " + HexAddress(ins.guest_address);
                    return result;
                }
            } else if (ins.op == IROp::TrapWordImmediate) {
                EmitTrapWordImmediate(emitter, ins, program_exception_branches);
            } else if (ins.op == IROp::RotateLeftMask) {
                std::string rotate_error;
                if (!EmitRotateLeftMask(emitter, ins, rotate_error)) {
                    result.unsupported_addresses.push_back(ins.guest_address);
                    result.error = rotate_error + " at " + HexAddress(ins.guest_address);
                    return result;
                }
            } else if (ins.op == IROp::RotateLeftMaskVariable) {
                std::string rotate_error;
                if (!EmitRotateLeftMaskVariable(emitter, ins, rotate_error)) {
                    result.unsupported_addresses.push_back(ins.guest_address);
                    result.error = rotate_error + " at " + HexAddress(ins.guest_address);
                    return result;
                }
            } else if (ins.op == IROp::RotateLeftInsert) {
                std::string rotate_error;
                if (!EmitRotateLeftInsert(emitter, ins, rotate_error)) {
                    result.unsupported_addresses.push_back(ins.guest_address);
                    result.error = rotate_error + " at " + HexAddress(ins.guest_address);
                    return result;
                }
            } else if (ins.op == IROp::MoveCRField) {
                std::string cr_error;
                if (!EmitMoveCRField(emitter, ins, cr_error)) {
                    result.unsupported_addresses.push_back(ins.guest_address);
                    result.error = cr_error + " at " + HexAddress(ins.guest_address);
                    return result;
                }
            } else if (ins.op == IROp::CRAnd || ins.op == IROp::CRAndComplement ||
                       ins.op == IROp::CREquivalent || ins.op == IROp::CRNand ||
                       ins.op == IROp::CRNor || ins.op == IROp::CROr ||
                       ins.op == IROp::CROrComplement || ins.op == IROp::CRXor) {
                std::string cr_error;
                if (!EmitCRLogical(emitter, ins, cr_error)) {
                    result.unsupported_addresses.push_back(ins.guest_address);
                    result.error = cr_error + " at " + HexAddress(ins.guest_address);
                    return result;
                }
            } else if (ins.op == IROp::IntegerRuntime) {
                EmitIntegerRuntime(emitter, ins, memory_fault_branches);
            } else if (ins.op == IROp::DataCacheBlockZero) {
                EmitDataCacheBlockZero(emitter, ins, memory_fault_branches);
            } else if (ins.op == IROp::FloatAdd || ins.op == IROp::FloatSubtract ||
                       ins.op == IROp::FloatMultiply || ins.op == IROp::FloatDivide ||
                       ins.op == IROp::FloatCompareOrdered ||
                       ins.op == IROp::FloatCompareUnordered ||
                       ins.op == IROp::FloatRoundToSingle ||
                       ins.op == IROp::FloatConvertToIntegerWordZero ||
                       ins.op == IROp::MoveFromFPSCR ||
                       ins.op == IROp::MoveToFPSCRFields ||
                       ins.op == IROp::SetFPSCRBit ||
                       ins.op == IROp::FloatReciprocalSquareRootEstimate ||
                       ins.op == IROp::FloatReciprocalEstimate ||
                       ins.op == IROp::FloatSelect ||
                       ins.op == IROp::FloatFusedNegativeMultiplySubtractSingle ||
                       ins.op == IROp::FloatFusedMultiplyAdd) {
                EmitScalarFloatArithmetic(emitter, ins, memory_fault_branches);
            } else if (ins.op == IROp::MoveToSPR && ins.special_register == 287u) {
                EmitPvrWrite(emitter, ins, program_exception_branches);
            } else if (ins.op == IROp::SystemCall) {
                EmitExceptionCallback(emitter, ins,
                    static_cast<std::uint32_t>(offsetof(PPCState, system_call_callback)));
            } else if (ins.op == IROp::ReturnFromInterrupt) {
                EmitExceptionCallback(emitter, ins,
                    static_cast<std::uint32_t>(offsetof(PPCState, return_from_interrupt_callback)));
            } else if (ins.op == IROp::Branch || ins.op == IROp::BranchConditional) {
                std::vector<std::size_t> local_branches;
                EmitBranch(emitter, ins, local_branches);
                // EmitBranch already targets its internal epilogue. No later
                // PPC instructions are allowed by the validation above.
            } else if (ins.op == IROp::BranchIndirect) {
                std::vector<std::size_t> local_branches;
                std::string branch_error;
                if (!EmitBranchIndirect(emitter, ins, local_branches, branch_error)) {
                    result.unsupported_addresses.push_back(ins.guest_address);
                    result.error = branch_error + " at " + HexAddress(ins.guest_address);
                    return result;
                }
            } else {
                std::string lowering_error;
                if (!EmitInstruction(emitter, ins, lowering_error)) {
                    result.unsupported_addresses.push_back(ins.guest_address);
                    result.error = lowering_error + " at " + HexAddress(ins.guest_address);
                    return result;
                }
            }
        }
        if (!has_terminator) {
            const std::uint64_t next_pc = static_cast<std::uint64_t>(block.back().guest_address) + 4u;
            if (next_pc > std::numeric_limits<std::uint32_t>::max()) {
                result.error = "fallthrough PC wraps the 32-bit guest address space";
                return result;
            }
            emitter.EmitLoadConstant(5, static_cast<std::uint32_t>(next_pc));
            emitter.EmitStoreState(5, static_cast<std::uint32_t>(offsetof(PPCState, pc)));
        }
        if (!memory_fault_branches.empty()) {
            const std::size_t normal_to_epilogue = emitter.EmitBranch(kCondAL);
            const std::size_t fault_handler = emitter.words.size();
            const auto fault_offset = static_cast<std::uint32_t>(offsetof(PPCState, memory_fault));
            emitter.EmitLoadState(0, fault_offset);
            emitter.Emit(0xE3500000u); // CMP r0,#0
            const std::size_t already_faulted = emitter.EmitBranch(kCondNE);
            emitter.EmitLoadConstant(5, 1u); // callback missing: synthesize CallbackUnavailable
            emitter.EmitStoreState(5, fault_offset);
            const std::size_t epilogue = emitter.words.size();
            emitter.SetBranchTarget(normal_to_epilogue, epilogue);
            emitter.SetBranchTarget(already_faulted, epilogue);
            for (std::size_t fixup : memory_fault_branches)
                emitter.SetBranchTarget(fixup, fault_handler);
        }
        const std::size_t epilogue = emitter.words.size();
        for (std::size_t fixup : program_exception_branches)
            emitter.SetBranchTarget(fixup, epilogue);
        emitter.Emit(kPopR4R8PC);
    } catch (const char* message) {
        result.error = message;
        return result;
    }

    FinishBlock(emitter, result);
    return result;
}

// ---------------------------------------------------------------------------
// Version 2.0 generator. r4 = PPCState*, r9 = FlatMem1::ram, r11 = link_budget;
// r5-r8 and r10 hold guest registers; r0-r3 and r12 are scratch.
namespace {
constexpr std::uint32_t kStatePc = static_cast<std::uint32_t>(offsetof(PPCState, pc));
constexpr std::uint32_t kStateFault = static_cast<std::uint32_t>(offsetof(PPCState, memory_fault));
constexpr std::uint32_t kStateFpr = static_cast<std::uint32_t>(offsetof(PPCState, fpr));
constexpr std::uint32_t kStatePs1 = static_cast<std::uint32_t>(offsetof(PPCState, ps1));
constexpr std::uint32_t kStateBudget = static_cast<std::uint32_t>(offsetof(PPCState, link_budget));
constexpr int kCr = 32, kXer = 33, kLr = 34, kCtr = 35, kNone = -1;
constexpr std::uint8_t kCondCS = 0x2;
constexpr std::uint8_t kCondMI = 0x4;
constexpr std::uint8_t kCondVS = 0x6;

struct SlowPath {
    std::size_t from{};        // branch fixup into the slow path
    std::size_t resume{};      // word to continue at
    std::uint32_t pc{};
    std::uint32_t callback{};
    std::ptrdiff_t also_from{-1}; // a second such branch, or -1
    // r0 holds the guest address - 0x80000000 at either branch.
    int value{-1};             // host register passed in r2, or -1
    bool value_constant{};     // value is a number instead
    int result{-1};            // host register for r0, or -1
    std::uint32_t before_word{}, after_word{}; // extra instruction, or 0
};

class LinkedEmitter {
public:
    Emitter e;
    std::vector<BlockLink> links;
    struct FifoFault { std::size_t from; std::uint32_t pc; };
    std::vector<FifoFault> fifo_faults;   // the pc is not stored yet
    // The instruction being compiled, and whether the CR field it writes has to
    // reach PPCState.
    std::size_t position{};
    bool field_needed{true};
    // What the ARM flags mean after the instruction at `at`: the condition for
    // each bit of a CR field, or -1 for one they do not hold.
    struct Flags { int field; int less; int greater; int summary; std::size_t at; };
    Flags flags{-1, -1, -1, -1, 0u};
    // The ARM condition for "CR bit `bit` is set" at the current instruction.
    int Condition(unsigned bit) const {
        if (flags.field != static_cast<int>(bit >> 2) || flags.at + 1u != position) return -1;
        switch (bit & 3u) {
        case 0u: return flags.less;
        case 1u: return flags.greater;
        case 2u: return kCondEQ;
        default: return flags.summary;
        }
    }

    std::uint8_t Get(int id) {
        for (Slot& s : slots_)
            if (s.guest == id) { s.age = ++clock_; return s.host; }
        Slot& s = Oldest();
        s.guest = id;
        e.EmitLoadState(s.host, Offset(id));
        return s.host;
    }
    // A host register to compute `id` into. The caller stores it with Put.
    std::uint8_t Def(int id) {
        for (Slot& s : slots_)
            if (s.guest == id) { s.age = ++clock_; return s.host; }
        Slot& s = Oldest();
        s.guest = id;
        return s.host;
    }
    std::uint8_t Temp() {
        Slot& s = Oldest();
        s.guest = kNone;
        return s.host;
    }
    void Put(int id, std::uint8_t host) { e.EmitStoreState(host, Offset(id)); }
    void Forget(int id) { for (Slot& s : slots_) if (s.guest == id) s.guest = kNone; }
    void Bind(int id, std::uint8_t host) {
        Forget(id);
        for (Slot& s : slots_) if (s.host == host) s.guest = id;
    }
    void ForgetAll() { for (Slot& s : slots_) s.guest = kNone; }

    std::vector<SharedReference> shared;
    struct ColdExit { std::size_t from; std::uint32_t target; bool ran_out; };
    std::vector<ColdExit> cold_exits;
    const LinkedBlockContext* context{};

    void JumpShared(std::uint8_t condition, SharedCode to) {
        shared.push_back({static_cast<std::uint32_t>(e.words.size()), to});
        e.Emit(std::uint32_t{condition} << 28 | 0x0A000000u);
    }
    void CallShared(SharedCode to) {
        shared.push_back({static_cast<std::uint32_t>(e.words.size()), to});
        e.Emit(0xEB000000u);
    }
    void Epilogue() { JumpShared(kCondAL, SharedCode::Epilogue); }
    // `last`: nothing of this block's common part comes after it.
    void Exit(std::uint32_t target, bool linkable, bool last) {
        if (!linkable || !context->can_link || !context->can_link(target)) {
            cold_exits.push_back({e.EmitBranch(), target, false});
            return;
        }
        e.Emit(0xE25BB001u); // SUBS r11,r11,#1: carry clear if it was 0
        if (last && target == context->placed_next) {
            cold_exits.push_back({e.EmitBranch(kCondCC), target, true});
            return;
        }
        links.push_back({static_cast<std::uint32_t>(e.words.size()), target});
        e.Emit(0x2A000000u); // BCS target
        cold_exits.push_back({e.EmitBranch(), target, true});
    }
    // The value of a base register that never changes, or 0.
    std::uint32_t SmallData(int id) const {
        return id == 2 ? context->small_data_r2 : id == 13 ? context->small_data_r13 : 0u;
    }

private:
    struct Slot { std::uint8_t host; int guest; unsigned age; };
    Slot slots_[5] = {{5, kNone, 0}, {6, kNone, 0}, {7, kNone, 0}, {8, kNone, 0}, {10, kNone, 0}};
    unsigned clock_ = 0;
    Slot& Oldest() {
        Slot* best = &slots_[0];
        for (Slot& s : slots_) if (s.age < best->age) best = &s;
        best->age = ++clock_;
        return *best;
    }
    static std::uint32_t Offset(int id) {
        switch (id) {
        case kCr: return static_cast<std::uint32_t>(offsetof(PPCState, cr));
        case kXer: return static_cast<std::uint32_t>(offsetof(PPCState, xer));
        case kLr: return static_cast<std::uint32_t>(offsetof(PPCState, lr));
        case kCtr: return static_cast<std::uint32_t>(offsetof(PPCState, ctr));
        default: return static_cast<std::uint32_t>(id) * 4u;
        }
    }
};

// rd = rn + value, without touching the flags or any other register.
void AddConstant(Emitter& e, std::uint8_t rd, std::uint8_t rn, std::uint32_t value) {
    std::uint16_t imm = 0;
    if (value == 0u) {
        if (rd != rn) e.Emit(0xE1A00000u | (std::uint32_t{rd} << 12) | rn);
        return;
    }
    if (EncodeRotatedImmediate(value, imm)) {
        e.Emit(DataProcImm(kCondAL, 4, false, rn, rd, imm));
        return;
    }
    const std::uint32_t negative = 0u - value;
    if (EncodeRotatedImmediate(negative, imm)) {
        e.Emit(DataProcImm(kCondAL, 2, false, rn, rd, imm));
        return;
    }
    // Two pieces if that is enough, else one for each byte.
    for (const bool subtract : {false, true}) {
        const std::uint32_t amount = subtract ? negative : value;
        for (unsigned s = 0; s < 32u; s += 2u) {
            const std::uint32_t window = s == 0u ? 0xFFu : 0xFFu << s | 0xFFu >> (32u - s);
            std::uint16_t rest = 0;
            if ((amount & window) == 0u || !EncodeRotatedImmediate(amount & window, imm) ||
                !EncodeRotatedImmediate(amount & ~window, rest))
                continue;
            e.Emit(DataProcImm(kCondAL, subtract ? 2 : 4, false, rn, rd, imm));
            e.Emit(DataProcImm(kCondAL, subtract ? 2 : 4, false, rd, rd, rest));
            return;
        }
    }
    const auto lanes = [](std::uint32_t v) {
        unsigned n = 0;
        for (unsigned s = 0; s < 32u; s += 8u) n += (v >> s & 0xFFu) != 0u;
        return n;
    };
    const bool subtract = lanes(negative) < lanes(value);
    const std::uint32_t amount = subtract ? negative : value;
    for (unsigned s = 0; s < 32u; s += 8u) {
        const std::uint32_t lane = amount & (0xFFu << s);
        if (lane == 0u) continue;
        if (!EncodeRotatedImmediate(lane, imm)) throw "byte lane is not encodable";
        e.Emit(DataProcImm(kCondAL, subtract ? 2 : 4, false, rn, rd, imm));
        rn = rd;
    }
}

// Flags of the last comparison become one CR field, with XER.SO.
void PutField(LinkedEmitter& f, unsigned field, std::uint8_t less, std::uint8_t greater) {
    Emitter& e = f.e;
    f.flags = {static_cast<int>(field), less, greater, -1, f.position};
    if (!f.field_needed) return;
    const unsigned shift = 28u - field * 4u;
    std::uint16_t mask = 0;
    if (!EncodeRotatedImmediate(0xFu << shift, mask)) throw "CR mask is not encodable";
    e.Emit(0xE3A00002u);                                             // MOV r0,#2
    e.Emit((std::uint32_t{less} << 28) | 0x03A00008u);              // MOVlt r0,#8
    e.Emit((std::uint32_t{greater} << 28) | 0x03A00004u);           // MOVgt r0,#4
    const std::uint8_t xer = f.Get(kXer);
    e.Emit(0xE1800FA0u | xer);                                       // ORR r0,r0,xer,LSR #31
    const std::uint8_t cr = f.Get(kCr);
    e.Emit(DataProcImm(kCondAL, 14, false, cr, cr, mask));          // BIC cr,cr,#mask
    e.Emit(0xE1800000u | (std::uint32_t{cr} << 16) | (std::uint32_t{cr} << 12) | (shift << 7)); // ORR cr,cr,r0,LSL #shift
    f.Put(kCr, cr);
}

void RecordResult(LinkedEmitter& f, std::uint8_t host) {
    f.e.Emit(0xE3500000u | (std::uint32_t{host} << 16)); // CMP host,#0
    PutField(f, 0u, kCondLT, kCondGT);
}

void CompareConstant(Emitter& e, std::uint8_t rn, std::uint32_t value) {
    std::uint16_t imm = 0;
    if (EncodeRotatedImmediate(value, imm)) {
        e.Emit(DataProcImm(kCondAL, 10, true, rn, 0, imm)); // CMP
    } else if (value != 0x80000000u && EncodeRotatedImmediate(0u - value, imm)) {
        e.Emit(DataProcImm(kCondAL, 11, true, rn, 0, imm)); // CMN
    } else {
        e.EmitLoadConstant(0, value);
        e.Emit(DataProcReg(10, true, rn, 0, 0));
    }
}

// rd = rn & mask, using r0 only when the mask needs it.
void AndConstant(Emitter& e, std::uint8_t rd, std::uint8_t rn, std::uint32_t mask) {
    std::uint16_t imm = 0;
    if (mask == 0xFFFFFFFFu) {
        if (rd != rn) e.Emit(0xE1A00000u | (std::uint32_t{rd} << 12) | rn);
    } else if (EncodeRotatedImmediate(mask, imm)) {
        e.Emit(DataProcImm(kCondAL, 0, false, rn, rd, imm));
    } else if (EncodeRotatedImmediate(~mask, imm)) {
        e.Emit(DataProcImm(kCondAL, 14, false, rn, rd, imm));
    } else if (mask == 0xFFFFu) {
        e.Emit(0xE6FF0070u | (std::uint32_t{rd} << 12) | rn); // UXTH
    } else {
        e.EmitLoadConstant(0, mask);
        e.Emit(DataProcReg(0, false, rn, rd, 0));
    }
}

void PutCarry(LinkedEmitter& f) { // ARM C becomes XER.CA
    Emitter& e = f.e;
    e.Emit(0xE3A00000u); // MOV r0,#0
    e.Emit(0x23A00202u); // MOVCS r0,#0x20000000
    const std::uint8_t xer = f.Get(kXer);
    e.Emit(0xE3C00202u | (std::uint32_t{xer} << 16) | (std::uint32_t{xer} << 12)); // BIC xer,xer,#0x20000000
    e.Emit(DataProcReg(12, false, xer, xer, 0));
    f.Put(kXer, xer);
}

// Simple integer instructions. False: use the reference lowering.
bool EmitInteger(LinkedEmitter& f, const IRInstruction& ins) {
    Emitter& e = f.e;
    const std::uint32_t imm = static_cast<std::uint32_t>(ins.immediate);
    const auto done = [&](std::uint8_t host) {
        f.Put(ins.rd, host);
        if (ins.record) RecordResult(f, host);
        return true;
    };
    const auto three = [&](std::uint8_t opcode) {
        const std::uint8_t a = f.Get(ins.ra), b = f.Get(ins.rb), d = f.Def(ins.rd);
        e.Emit(DataProcReg(opcode, false, a, d, b));
        return done(d);
    };
    switch (ins.op) {
    case IROp::Nop: return true;
    case IROp::LoadImmediate: {
        const std::uint8_t d = f.Def(ins.rd);
        e.EmitLoadConstant(d, imm);
        f.Put(ins.rd, d);
        return true;
    }
    case IROp::AddImmediate:
    case IROp::AddImmediateShifted: {
        const std::uint32_t value = ins.op == IROp::AddImmediateShifted ? imm << 16 : imm;
        if (ins.ra == 0u) {
            const std::uint8_t d = f.Def(ins.rd);
            e.EmitLoadConstant(d, value);
            f.Put(ins.rd, d);
            return true;
        }
        const std::uint8_t a = f.Get(ins.ra), d = f.Def(ins.rd);
        AddConstant(e, d, a, value);
        f.Put(ins.rd, d);
        return true;
    }
    case IROp::Add: return three(4);
    case IROp::SubtractFrom: return three(3); // RSB: rb - ra
    case IROp::And: return three(0);
    case IROp::AndComplement: return three(14);
    case IROp::Xor: return three(1);
    case IROp::Or:
        if (ins.ra == ins.rb) {
            const std::uint8_t a = f.Get(ins.ra), d = f.Def(ins.rd);
            if (a != d) e.Emit(0xE1A00000u | (std::uint32_t{d} << 12) | a);
            return done(d);
        }
        return three(12);
    case IROp::Nor:
    case IROp::Nand: {
        const std::uint8_t a = f.Get(ins.ra), b = f.Get(ins.rb), d = f.Def(ins.rd);
        e.Emit(DataProcReg(ins.op == IROp::Nor ? 12 : 0, false, a, d, b));
        e.Emit(DataProcReg(15, false, 0, d, d));
        return done(d);
    }
    case IROp::Negate: {
        const std::uint8_t a = f.Get(ins.ra), d = f.Def(ins.rd);
        e.Emit(DataProcImm(kCondAL, 3, false, a, d, 0));
        return done(d);
    }
    case IROp::CountLeadingZeros: {
        const std::uint8_t a = f.Get(ins.ra), d = f.Def(ins.rd);
        e.Emit(0xE16F0F10u | (std::uint32_t{d} << 12) | a);
        return done(d);
    }
    case IROp::ExtendSignByte:
    case IROp::ExtendSignHalfword: {
        const std::uint8_t a = f.Get(ins.ra), d = f.Def(ins.rd);
        e.Emit((ins.op == IROp::ExtendSignByte ? 0xE6AF0070u : 0xE6BF0070u) |
               (std::uint32_t{d} << 12) | a); // SXTB, SXTH
        return done(d);
    }
    case IROp::OrImmediate:
    case IROp::XorImmediate:
    case IROp::AndImmediate: {
        const std::uint8_t a = f.Get(ins.ra), d = f.Def(ins.rd);
        if (ins.op == IROp::AndImmediate) {
            AndConstant(e, d, a, imm);
            return done(d);
        }
        const std::uint8_t opcode = ins.op == IROp::OrImmediate ? 12u : 1u;
        std::uint16_t encoded = 0;
        std::uint8_t from = a;
        if (imm == 0u) {
            if (a != d) e.Emit(0xE1A00000u | (std::uint32_t{d} << 12) | a);
        } else if (EncodeRotatedImmediate(imm, encoded)) {
            e.Emit(DataProcImm(kCondAL, opcode, false, a, d, encoded));
        } else {
            for (unsigned s = 0; s < 32u; s += 8u) {
                const std::uint32_t lane = imm & (0xFFu << s);
                if (lane == 0u) continue;
                if (!EncodeRotatedImmediate(lane, encoded)) throw "byte lane is not encodable";
                e.Emit(DataProcImm(kCondAL, opcode, false, from, d, encoded));
                from = d;
            }
        }
        return done(d);
    }
    case IROp::MultiplyWord: {
        const std::uint8_t a = f.Get(ins.ra), b = f.Get(ins.rb), d = f.Def(ins.rd);
        e.Emit(0xE0000090u | (std::uint32_t{d} << 16) | (std::uint32_t{b} << 8) | a);
        return done(d);
    }
    case IROp::MultiplyImmediate: {
        const std::uint8_t a = f.Get(ins.ra), d = f.Def(ins.rd);
        e.EmitLoadConstant(0, imm);
        e.Emit(0xE0000090u | (std::uint32_t{d} << 16) | a << 8);
        f.Put(ins.rd, d);
        return true;
    }
    case IROp::MultiplyHighUnsigned: {
        const std::uint8_t a = f.Get(ins.ra), b = f.Get(ins.rb), d = f.Def(ins.rd);
        e.Emit(0xE0810090u | (2u << 12) | (std::uint32_t{b} << 8) | a); // UMULL r2,r1,a,b
        e.Emit(0xE1A00001u | (std::uint32_t{d} << 12));
        return done(d);
    }
    case IROp::ShiftLeftRegister: {
        const std::uint8_t a = f.Get(ins.ra), b = f.Get(ins.rb), d = f.Def(ins.rd);
        e.Emit(0xE200003Fu | (std::uint32_t{b} << 16)); // AND r0,b,#63
        e.Emit(0xE1A00010u | (std::uint32_t{d} << 12) | a);
        return done(d);
    }
    case IROp::IntegerRuntime: {
        const std::uint32_t w = ins.guest_word;
        const std::uint8_t t = w >> 21 & 31u, a5 = w >> 16 & 31u, b5 = w >> 11 & 31u;
        const std::uint32_t xo = w >> 1 & 0x3FFu;
        if (xo == 536u) { // srw RA,RS,RB
            const std::uint8_t s = f.Get(t), b = f.Get(b5), d = f.Def(a5);
            e.Emit(0xE200003Fu | (std::uint32_t{b} << 16));
            e.Emit(0xE1A00030u | (std::uint32_t{d} << 12) | s); // MOV d,s,LSR r0
            f.Put(a5, d);
            if ((w & 1u) != 0u) RecordResult(f, d);
            return true;
        }
        if (xo == 75u) { // mulhw RT,RA,RB
            const std::uint8_t a = f.Get(a5), b = f.Get(b5), d = f.Def(t);
            e.Emit(0xE0C10090u | (2u << 12) | (std::uint32_t{b} << 8) | a); // SMULL r2,r1,a,b
            e.Emit(0xE1A00001u | (std::uint32_t{d} << 12));
            f.Put(t, d);
            if ((w & 1u) != 0u) RecordResult(f, d);
            return true;
        }
        return false;
    }
    case IROp::SubtractFromCarryImmediate:
    case IROp::SubtractFromCarry: {
        const std::uint8_t a = f.Get(ins.ra);
        std::uint8_t b = 0;
        if (ins.op == IROp::SubtractFromCarryImmediate) e.EmitLoadConstant(0, imm);
        else b = f.Get(ins.rb);
        const std::uint8_t d = f.Def(ins.rd);
        e.Emit(DataProcReg(2, true, b, d, a)); // SUBS d,b,a
        f.Put(ins.rd, d);
        PutCarry(f);
        if (ins.record) RecordResult(f, d);
        return true;
    }
    case IROp::AddImmediateCarry: {
        const std::uint8_t a = f.Get(ins.ra);
        e.EmitLoadConstant(0, imm);
        const std::uint8_t d = f.Def(ins.rd);
        e.Emit(DataProcReg(4, true, a, d, 0)); // ADDS d,a,r0
        f.Put(ins.rd, d);
        PutCarry(f);
        if (ins.record) RecordResult(f, d);
        return true;
    }
    case IROp::ShiftRightArithmeticImmediate: {
        const std::uint8_t a = f.Get(ins.ra);
        if (ins.shift == 0u) {
            e.Emit(0xE3A00000u); // MOV r0,#0
        } else {
            // Carry: a one was shifted out of a negative number.
            e.Emit(0xE1B00000u | ((32u - ins.shift) << 7) | a); // MOVS r0,a,LSL #(32-n)
            e.Emit(0x11A00FA0u | a);                              // MOVNE r0,a,LSR #31
        }
        const std::uint8_t xer = f.Get(kXer);
        e.Emit(0xE3C00202u | (std::uint32_t{xer} << 16) | (std::uint32_t{xer} << 12));
        e.Emit(0xE1800E80u | (std::uint32_t{xer} << 16) | (std::uint32_t{xer} << 12)); // ORR xer,xer,r0,LSL #29
        f.Put(kXer, xer);
        const std::uint8_t d = f.Def(ins.rd);
        EmitMoveShiftArithmeticRight(e, d, a, ins.shift);
        return done(d);
    }
    case IROp::RotateLeftMask: {
        const std::uint8_t a = f.Get(ins.ra), d = f.Def(ins.rd);
        const std::uint32_t mask = PPCMask(ins.mask_begin, ins.mask_end);
        if (ins.shift == 0u) {
            AndConstant(e, d, a, mask);
        } else if (mask == 0xFFFFFFFFu << ins.shift) {
            EmitMoveShiftLeft(e, d, a, ins.shift);
        } else if (mask == 0xFFFFFFFFu >> (32u - ins.shift)) {
            EmitMoveShiftRight(e, d, a, 32u - ins.shift);
        } else {
            e.Emit(0xE1A00060u | (std::uint32_t{d} << 12) | ((32u - ins.shift) << 7) | a); // MOV d,a,ROR
            AndConstant(e, d, d, mask);
        }
        return done(d);
    }
    case IROp::RotateLeftInsert: {
        const std::uint32_t mask = PPCMask(ins.mask_begin, ins.mask_end);
        const std::uint8_t a = f.Get(ins.ra), d = f.Get(ins.rd);
        if (ins.shift != 0u) e.Emit(0xE1A01060u | ((32u - ins.shift) << 7) | a); // MOV r1,a,ROR
        else e.Emit(0xE1A01000u | a);
        std::uint16_t encoded = 0;
        if (EncodeRotatedImmediate(mask, encoded)) {
            e.Emit(DataProcImm(kCondAL, 0, false, 1, 1, encoded));
            e.Emit(DataProcImm(kCondAL, 14, false, d, d, encoded));
        } else {
            e.EmitLoadConstant(0, mask);
            e.Emit(DataProcReg(0, false, 1, 1, 0));
            e.Emit(DataProcReg(14, false, d, d, 0));
        }
        e.Emit(DataProcReg(12, false, d, d, 1));
        return done(d);
    }
    case IROp::CompareSignedImmediate:
    case IROp::CompareUnsignedImmediate:
    case IROp::CompareSignedRegister:
    case IROp::CompareUnsignedRegister: {
        const bool is_unsigned = ins.op == IROp::CompareUnsignedImmediate ||
                                 ins.op == IROp::CompareUnsignedRegister;
        const std::uint8_t a = f.Get(ins.ra);
        if (ins.op == IROp::CompareSignedImmediate || ins.op == IROp::CompareUnsignedImmediate)
            CompareConstant(e, a, imm);
        else
            e.Emit(DataProcReg(10, true, a, 0, f.Get(ins.rb)));
        PutField(f, ins.cr_field, is_unsigned ? kCondCC : kCondLT, is_unsigned ? kCondHI : kCondGT);
        return true;
    }
    case IROp::MoveFromSPR:
    case IROp::MoveToSPR: {
        const int id = ins.special_register == 8u ? kLr : ins.special_register == 9u ? kCtr
                     : ins.special_register == 1u ? kXer : kNone;
        if (id == kNone) return false;
        const int from = ins.op == IROp::MoveFromSPR ? id : ins.rd;
        const int to = ins.op == IROp::MoveFromSPR ? ins.rd : id;
        const std::uint8_t s = f.Get(from), d = f.Def(to);
        e.Emit(0xE1A00000u | (std::uint32_t{d} << 12) | s);
        f.Put(to, d);
        return true;
    }
    default: return false;
    }
}

// Small data through r2 or r13: the address is a constant in MEM1.
bool KnownInMem1(const LinkedEmitter& f, const IRInstruction& ins) {
    if (ins.indexed || ins.update || ins.ra == 0u) return false;
    const std::uint32_t base = f.SmallData(ins.ra);
    return base != 0u && base + static_cast<std::uint32_t>(ins.immediate) + 0x80000000u < 0x017FFFF8u;
}

// r0 = effective address - 0x80000000, the place in MEM1 if there is one. For
// an update form, returns a host register with the address itself, which
// survives a call; otherwise -1.
int LinkedAddress(LinkedEmitter& f, const IRInstruction& ins) {
    Emitter& e = f.e;
    constexpr std::uint32_t kBase = 0x80000000u;
    const std::uint32_t imm = static_cast<std::uint32_t>(ins.immediate);
    if (KnownInMem1(f, ins)) {
        e.EmitLoadConstant(0, f.SmallData(ins.ra) + imm + kBase);
        return -1;
    }
    if (ins.ra == 0u) {
        if (ins.indexed) AddConstant(e, 0, f.Get(ins.rb), kBase);
        else e.EmitLoadConstant(0, imm + kBase);
        return -1;
    }
    const std::uint8_t a = f.Get(ins.ra);
    if (!ins.update && !ins.indexed) {
        AddConstant(e, 0, a, imm + kBase);
        return -1;
    }
    const std::uint8_t b = ins.indexed ? f.Get(ins.rb) : 0u;
    const std::uint8_t to = ins.update ? f.Temp() : 0u;
    if (ins.indexed) e.Emit(DataProcReg(4, false, a, to, b));
    else AddConstant(e, to, a, imm);
    AddConstant(e, 0, to, kBase);
    return ins.update ? to : -1;
}

constexpr std::uint32_t kInMem1 = 0xE3500506u;  // CMP r0,#0x01800000: LO if so
constexpr std::uint32_t kWhenLo = 0x30000000u;

// After it LO means: in MEM1, and the line is free for stores. Changes r2.
void EmitStoreCheck(Emitter& e, bool known = false) {
    if (known) {
        e.Emit(0xE7592520u); // LDRB r2,[r9,-r0,LSR #10]: 1 if not free
        e.Emit(0xE3520001u); // CMP r2,#1
        return;
    }
    e.Emit(kInMem1);
    e.Emit(0x37592520u); // LDRLOB r2,[r9,-r0,LSR #10]: 1 if not free
    e.Emit(0x33520001u); // CMPLO r2,#1
}

void FinishUpdate(LinkedEmitter& f, const IRInstruction& ins, int address) {
    if (!ins.update) return;
    f.Put(ins.ra, static_cast<std::uint8_t>(address));
    f.Bind(ins.ra, static_cast<std::uint8_t>(address));
}

// `stw r0,-0x8000(r3)` with 0xCC01 in the upper half of r3 is how everything
// is written to the graphics FIFO, and nothing else looks like it.
bool LooksLikeFifo(const IRInstruction& ins) {
    return !ins.indexed && !ins.update && !ins.byte_reverse && ins.ra != 0u &&
           ins.immediate == -0x8000;
}

// Branches away, with r0 as it was, unless the address is the FIFO's.
std::size_t EmitFifoCheck(Emitter& e) {
    e.Emit(0xE2202313u); // EOR r2,r0,#0x4C000000
    e.Emit(0xE3520902u); // CMP r2,#0x8000
    return e.EmitBranch(kCondNE);
}
// Sends r1 there.
void EmitFifoStore(LinkedEmitter& f, const IRInstruction& ins, std::uint32_t callback) {
    Emitter& e = f.e;
    e.Emit(0xE1A00004u); // MOV r0,r4
    e.EmitLoadState(12, callback);
    e.Emit(kBlxR12);
    e.Emit(0xE3500000u); // CMP r0,#0
    f.fifo_faults.push_back({e.EmitBranch(kCondNE), ins.guest_address});
}

void LinkedMemoryAccess(LinkedEmitter& f, const IRInstruction& ins, std::vector<SlowPath>& slow) {
    Emitter& e = f.e;
    const bool load = ins.op == IROp::LoadWord || ins.op == IROp::LoadByte ||
                      ins.op == IROp::LoadHalfword || ins.op == IROp::LoadHalfwordAlgebraic;
    const bool byte = ins.op == IROp::LoadByte || ins.op == IROp::StoreByte;
    const bool half = ins.op == IROp::LoadHalfword || ins.op == IROp::LoadHalfwordAlgebraic ||
                      ins.op == IROp::StoreHalfword;
    const bool algebraic = ins.op == IROp::LoadHalfwordAlgebraic;
    const bool swap = ins.byte_reverse && !byte;
    const bool known = KnownInMem1(f, ins);
    const int address = LinkedAddress(f, ins);
    SlowPath path;
    path.pc = ins.guest_address;
    const std::uint8_t value = load ? f.Def(ins.rd) : f.Get(ins.rd);
    const std::uint32_t v = std::uint32_t{value} << 12;
    if (load && known) {
        if (byte) {
            e.Emit(0xE7D90000u | v);                                  // LDRB v,[r9,r0]
        } else if (half) {
            e.Emit((algebraic && swap ? 0xE19900F0u : 0xE19900B0u) | v); // LDRSH / LDRH
            if (algebraic && !swap) e.Emit(0xE6FF0FB0u | v | value);
            else if (!swap) e.Emit(0xE6BF0FB0u | v | value);
        } else {
            e.Emit(0xE7990000u | v);                                  // LDR v,[r9,r0]
            if (!swap) e.Emit(0xE6BF0F30u | v | value);
        }
        f.Put(ins.rd, value);
        return;
    }
    if (load) {
        path.result = value;
        e.Emit(kInMem1);
        if (byte) {
            path.callback = static_cast<std::uint32_t>(offsetof(PPCState, load8_callback));
            e.Emit(kWhenLo | 0x07D90000u | v);         // LDRLOB v,[r9,r0]
            path.from = e.EmitBranch(kCondCS);
        } else if (half) {
            path.callback = static_cast<std::uint32_t>(offsetof(PPCState, load16_callback));
            e.Emit(kWhenLo | (algebraic && swap ? 0x019900F0u : 0x019900B0u) | v); // LDRLOSH / LDRLOH
            path.from = e.EmitBranch(kCondCS);
            if (algebraic && !swap) e.Emit(0xE6FF0FB0u | v | value);  // REVSH
            else if (!swap) e.Emit(0xE6BF0FB0u | v | value);          // REV16
            if (swap) path.before_word = 0xE6BF0FB0u;                  // REV16 r0,r0
            if (algebraic) path.after_word = 0xE6BF0070u | v | value; // SXTH
        } else {
            path.callback = static_cast<std::uint32_t>(offsetof(PPCState, load32_callback));
            e.Emit(kWhenLo | 0x07990000u | v);         // LDRLO v,[r9,r0]
            path.from = e.EmitBranch(kCondCS);
            if (!swap) e.Emit(0xE6BF0F30u | v | value); // REV
            else path.before_word = 0xE6BF0F30u;
        }
    } else {
        path.value = value;
        path.callback = static_cast<std::uint32_t>(
            byte ? offsetof(PPCState, store8_callback) : half ? offsetof(PPCState, store16_callback)
                                                              : offsetof(PPCState, store32_callback));
        if (!known && LooksLikeFifo(ins)) {
            path.from = EmitFifoCheck(e);
            e.Emit(0xE1A01000u | value);               // MOV r1,v
            EmitFifoStore(f, ins, static_cast<std::uint32_t>(
                byte ? offsetof(PPCState, fifo8_callback) : half ? offsetof(PPCState, fifo16_callback)
                                                                 : offsetof(PPCState, fifo32_callback)));
        } else {
            EmitStoreCheck(e, known);
            path.from = e.EmitBranch(kCondCS);
            if (byte) {
                e.Emit(0xE7C90000u | v);                   // STRB v,[r9,r0]
            } else if (half) {
                if (!swap) e.Emit(0xE6BF2FB0u | value);    // REV16 r2,v
                e.Emit(0xE18900B0u | (swap ? v : 2u << 12)); // STRH
                if (swap) path.before_word = 0xE6BF2FB2u;  // REV16 r2,r2
            } else {
                if (!swap) e.Emit(0xE6BF2F30u | value);    // REV r2,v
                e.Emit(0xE7890000u | (swap ? v : 2u << 12)); // STR
                if (swap) path.before_word = 0xE6BF2F32u;  // REV r2,r2
            }
        }
    }
    path.resume = e.words.size();
    slow.push_back(path);
    if (load) f.Put(ins.rd, value);
    FinishUpdate(f, ins, address);
}

void EmitStateDouble(Emitter& e, std::uint32_t d, std::uint32_t at, bool store) {
    e.Emit((store ? 0xED840B00u : 0xED940B00u) | (d << 12) | (at >> 2)); // V{LDR,STR} d,[r4,#at]
}

void LinkedFloatMemory(LinkedEmitter& f, const IRInstruction& ins, std::vector<SlowPath>& slow) {
    Emitter& e = f.e;
    const bool load = ins.op == IROp::LoadFloatSingle || ins.op == IROp::LoadFloatDouble;
    const bool single = ins.op == IROp::LoadFloatSingle || ins.op == IROp::StoreFloatSingle;
    const std::uint32_t fpr = kStateFpr + ins.rd * 8u, ps1 = kStatePs1 + ins.rd * 8u;
    const bool known = KnownInMem1(f, ins);
    const int address = LinkedAddress(f, ins);
    SlowPath path;
    path.pc = ins.guest_address;
    path.value = ins.rd;
    path.value_constant = true;
    path.callback = static_cast<std::uint32_t>(
        load ? (single ? offsetof(PPCState, load_f32_to_fpr_callback) : offsetof(PPCState, load_f64_to_fpr_callback))
             : (single ? offsetof(PPCState, store_f32_from_fpr_callback) : offsetof(PPCState, store_f64_from_fpr_callback)));
    if (load) {
        if (!known) {
            e.Emit(kInMem1);
            path.from = e.EmitBranch(kCondCS);
        }
        if (single) {
            e.Emit(0xE7990000u);  // LDR r0,[r9,r0]
            e.Emit(0xE6BF0F30u);  // REV r0,r0
            e.Emit(0xEE000A10u);  // VMOV s0,r0
            e.Emit(0xEEB70AC0u);  // VCVT.F64.F32 d0,s0
            EmitStateDouble(e, 0, fpr, true);
            EmitStateDouble(e, 0, ps1, true);
        } else {
            e.Emit(0xE0893000u);  // ADD r3,r9,r0
            e.Emit(0xE5930000u);  // LDR r0,[r3]
            e.Emit(0xE5932004u);  // LDR r2,[r3,#4]
            e.Emit(0xE6BF0F30u);
            e.Emit(0xE6BF2F32u);
            e.EmitStoreState(0, fpr + 4u);
            e.EmitStoreState(2, fpr);
        }
        if (known) return;
    } else if (single) {
        const auto narrow = [&](std::uint32_t to) {
            EmitStateDouble(e, 0, fpr, false);
            e.Emit(0xEEB70BC0u);  // VCVT.F32.F64 s0,d0
            e.Emit(0xEE100A10u | to << 12);  // VMOV to,s0
        };
        if (!known && LooksLikeFifo(ins)) {
            path.from = EmitFifoCheck(e);
            narrow(1u);
            EmitFifoStore(f, ins, static_cast<std::uint32_t>(offsetof(PPCState, fifo32_callback)));
        } else {
            EmitStoreCheck(e, known);
            path.from = e.EmitBranch(kCondCS);
            narrow(2u);
            e.Emit(0xE6BF2F32u);  // REV r2,r2
            e.Emit(0xE7892000u);  // STR r2,[r9,r0]
        }
    } else {
        EmitStoreCheck(e, known);
        path.from = e.EmitBranch(kCondCS);
        e.Emit(0xE0893000u);  // ADD r3,r9,r0
        e.EmitLoadState(0, fpr + 4u);
        e.EmitLoadState(2, fpr);
        e.Emit(0xE6BF0F30u);
        e.Emit(0xE6BF2F32u);
        e.Emit(0xE5830000u);  // STR r0,[r3]
        e.Emit(0xE5832004u);  // STR r2,[r3,#4]
    }
    path.resume = e.words.size();
    slow.push_back(path);
    FinishUpdate(f, ins, address);
}

// Pairs of plain floats in MEM1, which is what saving and restoring registers
// and matrices use. Other formats and places: the callback.
void LinkedPairedMemory(LinkedEmitter& f, const IRInstruction& ins, std::vector<SlowPath>& slow) {
    Emitter& e = f.e;
    const bool load = ins.op == IROp::LoadPairedQuantized;
    const std::uint32_t fpr = kStateFpr + ins.rd * 8u, ps1 = kStatePs1 + ins.rd * 8u;
    const int address = LinkedAddress(f, ins);
    SlowPath path;
    path.pc = ins.guest_address;
    path.value = static_cast<int>(ins.guest_word);
    path.value_constant = true;
    path.callback = static_cast<std::uint32_t>(load ? offsetof(PPCState, psq_load_callback)
                                                    : offsetof(PPCState, psq_store_callback));
    e.EmitLoadState(3, static_cast<std::uint32_t>(offsetof(PPCState, gqr)) + ins.paired_i * 4u);
    e.Emit(load ? 0xE3130807u : 0xE3130007u); // TST r3,#0x70000 / #7: float if none
    path.also_from = static_cast<std::ptrdiff_t>(e.EmitBranch(kCondNE));
    if (load) {
        e.Emit(kInMem1);
        path.from = e.EmitBranch(kCondCS);
        e.Emit(0xE0893000u);      // ADD r3,r9,r0
        e.Emit(0xE5930000u);      // LDR r0,[r3]
        if (!ins.paired_w) e.Emit(0xE5932004u); // LDR r2,[r3,#4]
        e.Emit(0xE6BF0F30u);
        if (ins.paired_w) {
            e.Emit(0xEE000A10u);  // VMOV s0,r0
            e.Emit(0xEEB70AC0u);  // VCVT.F64.F32 d0,s0
            EmitStateDouble(e, 0, fpr, true);
            e.Emit(0xE3A00000u);  // MOV r0,#0: 1.0 in the second half
            e.EmitStoreState(0, ps1);
            e.EmitLoadConstant(0, 0x3FF00000u);
            e.EmitStoreState(0, ps1 + 4u);
        } else {
            e.Emit(0xE6BF2F32u);
            e.Emit(0xEC420A10u);  // VMOV s0,s1,r0,r2
            e.Emit(0xEEB71AC0u);  // VCVT.F64.F32 d1,s0
            e.Emit(0xEEB72AE0u);  // VCVT.F64.F32 d2,s1
            EmitStateDouble(e, 1, fpr, true);
            EmitStateDouble(e, 2, ps1, true);
        }
    } else {
        EmitStoreCheck(e);
        path.from = e.EmitBranch(kCondCS);
        EmitStateDouble(e, 0, fpr, false);
        if (ins.paired_w) {
            e.Emit(0xEEB70BC0u);  // VCVT.F32.F64 s0,d0
            e.Emit(0xEE102A10u);  // VMOV r2,s0
            e.Emit(0xE6BF2F32u);
            e.Emit(0xE7892000u);  // STR r2,[r9,r0]
        } else {
            EmitStateDouble(e, 1, ps1, false);
            e.Emit(0xEEB70BC0u);  // VCVT.F32.F64 s0,d0
            e.Emit(0xEEF70BC1u);  // VCVT.F32.F64 s1,d1
            e.Emit(0xE0893000u);  // ADD r3,r9,r0
            e.Emit(0xEC520A10u);  // VMOV r0,r2,s0,s1
            e.Emit(0xE6BF0F30u);
            e.Emit(0xE6BF2F32u);
            e.Emit(0xE5830000u);  // STR r0,[r3]
            e.Emit(0xE5832004u);  // STR r2,[r3,#4]
        }
    }
    path.resume = e.words.size();
    slow.push_back(path);
    FinishUpdate(f, ins, address);
}

// The arithmetic that scalar_fp_runtime.cpp does, in the same VFP steps.
bool LinkedFloatArithmetic(LinkedEmitter& f, const IRInstruction& ins) {
    Emitter& e = f.e;
    const std::uint32_t w = ins.guest_word;
    if ((w & 1u) != 0u) return false;
    const std::uint32_t primary = w >> 26, xo10 = w >> 1 & 0x3FFu, xo = xo10 & 31u;
    const std::uint32_t fd = w >> 21 & 31u, fa = w >> 16 & 31u, fb = w >> 11 & 31u, fc = w >> 6 & 31u;
    const auto load = [&](std::uint32_t d, std::uint32_t reg) {
        e.Emit(0xED940B00u | (d << 12) | ((kStateFpr + reg * 8u) >> 2));
    };
    const auto store = [&](std::uint32_t reg) {
        e.Emit(0xED840B00u | ((kStateFpr + reg * 8u) >> 2));
    };
    const auto narrow = [&] {
        e.Emit(0xEEB70BC0u); // VCVT.F32.F64 s0,d0
        e.Emit(0xEEB70AC0u); // VCVT.F64.F32 d0,s0
    };
    if (primary == 63u && (xo10 == 0u || xo10 == 32u) && (fd & 3u) == 0u) {
        load(0, fa);
        load(1, fb);
        e.Emit(0xEEB40B41u); // VCMP.F64 d0,d1
        e.Emit(0xEEF1FA10u); // VMRS APSR,FPSCR
        f.flags = {static_cast<int>(fd >> 2), kCondMI, kCondGT, kCondVS, f.position};
        if (!f.field_needed) return true;
        const unsigned shift = 28u - (fd >> 2) * 4u;
        std::uint16_t mask = 0;
        if (!EncodeRotatedImmediate(0xFu << shift, mask)) throw "CR mask is not encodable";
        e.Emit(0xE3A00002u);                                    // MOV r0,#2
        e.Emit((std::uint32_t{kCondMI} << 28) | 0x03A00008u); // MOVMI r0,#8
        e.Emit((std::uint32_t{kCondGT} << 28) | 0x03A00004u); // MOVGT r0,#4
        e.Emit((std::uint32_t{kCondVS} << 28) | 0x03A00001u); // MOVVS r0,#1
        const std::uint8_t cr = f.Get(kCr);
        e.Emit(DataProcImm(kCondAL, 14, false, cr, cr, mask));
        e.Emit(0xE1800000u | (std::uint32_t{cr} << 16) | (std::uint32_t{cr} << 12) | (shift << 7));
        f.Put(kCr, cr);
        return true;
    }
    if (primary == 63u && xo10 == 12u && fa == 0u) { // frsp
        load(0, fb);
        narrow();
        store(fd);
        return true;
    }
    std::uint32_t operation = 0u, right = fb;
    // Reject the X-form instructions that share these low five bits.
    const bool a_form = xo == 25u ? fb == 0u : fc == 0u;
    if (!a_form || (primary != 59u && primary != 63u)) return false;
    switch (xo) {
    case 18u: operation = 0xEE800B01u; break; // VDIV.F64 d0,d0,d1
    case 20u: operation = 0xEE300B41u; break; // VSUB
    case 21u: operation = 0xEE300B01u; break; // VADD
    case 25u: operation = 0xEE200B01u; right = fc; break; // VMUL
    default: return false;
    }
    load(0, fa);
    load(1, right);
    e.Emit(operation);
    if (primary == 59u) narrow();
    store(fd);
    return true;
}

// callback(PPCState*, [address,] guest word), as the reference calls it.
void LinkedRuntimeCall(LinkedEmitter& f, const IRInstruction& ins, SharedCode callback) {
    f.CallShared(callback);
    f.e.Emit(ins.guest_address);
    f.e.Emit(ins.guest_word);
}

void LinkedBranch(LinkedEmitter& f, const IRInstruction& ins, bool linkable) {
    Emitter& e = f.e;
    const std::uint32_t next = ins.guest_address + 4u;
    const bool indirect = ins.op == IROp::BranchIndirect;
    if (indirect) { // before LR changes: bclrl goes to the old one
        const std::uint8_t from = f.Get(ins.indirect_ctr ? kCtr : kLr);
        e.Emit(0xE3C01003u | (std::uint32_t{from} << 16)); // BIC r1,from,#3
    }
    if (ins.record) {
        const std::uint8_t lr = f.Def(kLr);
        e.EmitLoadConstant(lr, next);
        f.Put(kLr, lr);
    }
    std::vector<std::size_t> not_taken;
    if (ins.op != IROp::Branch) {
        if ((ins.bo & 0x04u) == 0u) {
            const std::uint8_t ctr = f.Get(kCtr);
            e.Emit(0xE2500001u | (std::uint32_t{ctr} << 16) | (std::uint32_t{ctr} << 12)); // SUBS ctr,ctr,#1
            f.Put(kCtr, ctr);
            not_taken.push_back(e.EmitBranch((ins.bo & 0x02u) != 0u ? kCondNE : kCondEQ));
        }
        if ((ins.bo & 0x10u) == 0u) {
            const int set = (ins.bo & 0x04u) != 0u ? f.Condition(ins.bi) : -1;
            if (set >= 0) { // the comparison was the instruction before
                const auto condition = static_cast<std::uint8_t>(set);
                not_taken.push_back(e.EmitBranch((ins.bo & 0x08u) != 0u
                    ? static_cast<std::uint8_t>(condition ^ 1u) : condition));
            } else {
                const std::uint8_t cr = f.Get(kCr);
                std::uint16_t bit = 0;
                if (!EncodeRotatedImmediate(std::uint32_t{1} << (31u - ins.bi), bit)) throw "CR bit is not encodable";
                e.Emit(DataProcImm(kCondAL, 8, true, cr, 0, bit)); // TST cr,#bit
                not_taken.push_back(e.EmitBranch((ins.bo & 0x08u) != 0u ? kCondEQ : kCondNE));
            }
        }
    }
    if (!indirect) {
        f.Exit(ins.target, linkable, not_taken.empty());
    } else {
        f.JumpShared(kCondAL, linkable ? SharedCode::Indirect : SharedCode::LeaveToR1);
    }
    if (!not_taken.empty()) {
        for (std::size_t fixup : not_taken) e.SetBranchTarget(fixup, e.words.size());
        f.Exit(next, linkable, true);
    }
}

// Whether LinkedEmitter::Condition will know this bit after `ins`. Only for
// instructions whose last act in the linked generator is the comparison.
bool HoldsBit(const IRInstruction& ins, unsigned bit) {
    const std::uint8_t field = static_cast<std::uint8_t>(1u << (bit >> 2));
    if (CrFieldsOf(ins).writes != field) return false;
    if (ins.op == IROp::FloatCompareOrdered || ins.op == IROp::FloatCompareUnordered) return true;
    return (bit & 3u) != 3u && ins.op != IROp::MoveCRField && ins.op != IROp::IntegerRuntime;
}
} // namespace

CrFields CrFieldsOf(const IRInstruction& ins) noexcept {
    const std::uint32_t w = ins.guest_word;
    const auto field = [](std::uint32_t n) { return static_cast<std::uint8_t>(1u << (n & 7u)); };
    switch (ins.op) {
    case IROp::BranchConditional: case IROp::BranchIndirect:
        return {(ins.bo & 0x10u) != 0u ? std::uint8_t{0} : field(ins.bi >> 2), 0u};
    case IROp::Branch: return {};
    case IROp::CompareSignedImmediate: case IROp::CompareUnsignedImmediate:
    case IROp::CompareSignedRegister: case IROp::CompareUnsignedRegister:
        return {0u, field(ins.cr_field)};
    case IROp::FloatCompareOrdered: case IROp::FloatCompareUnordered:
        return {0u, field(w >> 23)};
    case IROp::MoveCRField: return {field(w >> 18), field(w >> 23)};
    case IROp::CRAnd: case IROp::CRAndComplement: case IROp::CREquivalent: case IROp::CRNand:
    case IROp::CRNor: case IROp::CROr: case IROp::CROrComplement: case IROp::CRXor:
        return {static_cast<std::uint8_t>(field(w >> 23) | field(w >> 18) | field(w >> 13)), 0u};
    case IROp::IntegerRuntime: {
        const std::uint32_t xo = w >> 1 & 0x3FFu;
        if (xo == 19u) return {0xFFu, 0u}; // mfcr
        if (xo == 144u) { // mtcrf: its mask has field 0 at the top
            std::uint8_t written = 0;
            for (unsigned n = 0; n < 8u; ++n)
                if ((w >> (19u - n) & 1u) != 0u) written |= field(n);
            return {0u, written};
        }
        return {}; // may write field 0; it does not count as certain
    }
    case IROp::AndImmediate:
    case IROp::Add: case IROp::SubtractFrom: case IROp::SubtractFromCarry:
    case IROp::MultiplyWord: case IROp::ShiftLeftRegister: case IROp::Negate: case IROp::And:
    case IROp::AndComplement: case IROp::Or: case IROp::Xor: case IROp::Nor: case IROp::Nand:
    case IROp::ExtendSignByte: case IROp::ExtendSignHalfword:
    case IROp::ShiftRightArithmeticImmediate: case IROp::CountLeadingZeros:
    case IROp::RotateLeftMask: case IROp::RotateLeftInsert:
        return {0u, ins.record ? std::uint8_t{1} : std::uint8_t{0}};
    case IROp::Unsupported: case IROp::SystemCall: case IROp::ReturnFromInterrupt:
    case IROp::TrapWordImmediate: case IROp::MoveToMSR:
        return {0xFFu, 0u}; // whoever comes next may look
    default: return {};
    }
}

// Whether `ins` may change this general register. `reg` is in the rd or ra
// field; stores and compares only read those.
static bool WritesRegister(const IRInstruction& ins, unsigned reg) {
    switch (ins.op) {
    case IROp::StoreWord: case IROp::StoreByte: case IROp::StoreHalfword: case IROp::StoreMultipleWord:
    case IROp::StoreFloatSingle: case IROp::StoreFloatDouble: case IROp::StorePairedQuantized:
    case IROp::LoadFloatSingle: case IROp::LoadFloatDouble: case IROp::LoadPairedQuantized:
        return ins.update && ins.ra == reg;
    case IROp::LoadWord: case IROp::LoadByte: case IROp::LoadHalfword: case IROp::LoadHalfwordAlgebraic:
        return ins.rd == reg || (ins.update && ins.ra == reg);
    case IROp::LoadMultipleWord:
        return ins.rd <= reg;
    case IROp::CompareSignedImmediate: case IROp::CompareUnsignedImmediate:
    case IROp::CompareSignedRegister: case IROp::CompareUnsignedRegister:
    case IROp::Branch: case IROp::BranchConditional: case IROp::BranchIndirect:
        return false;
    default: break;
    }
    const std::uint32_t primary = ins.guest_word >> 26;
    if (primary == 14u || primary == 15u) return ins.rd == reg; // addi, addis
    return true;
}

ARMv6KCodegenResult CompileLinkedBlock(const std::vector<IRInstruction>& block,
                                       const LinkedBlockContext& context) {
    ARMv6KCodegenResult result;
    bool has_terminator = false;
    if (!ValidateBlock(block, result, has_terminator)) return result;

    LinkedBlockContext here = context;
    // Where the bases are set up they are not known yet.
    for (const IRInstruction& ins : block) {
        const std::uint32_t rd = ins.guest_word >> 21 & 31u, ra = ins.guest_word >> 16 & 31u;
        if (rd == 2u || ra == 2u) here.small_data_r2 = WritesRegister(ins, 2u) ? 0u : here.small_data_r2;
        if (rd == 13u || ra == 13u) here.small_data_r13 = WritesRegister(ins, 13u) ? 0u : here.small_data_r13;
    }
    LinkedEmitter f;
    f.context = &here;
    Emitter& e = f.e;
    std::vector<SlowPath> slow;
    std::vector<std::size_t> reference_faults, program_exceptions;
    std::size_t hot_words = 0;
    // These may enable interrupts or raise an exception; the dispatcher looks
    // at the state after them.
    bool linkable = true;
    for (const IRInstruction& ins : block)
        if (ins.op == IROp::MoveToMSR || ins.op == IROp::SystemCall ||
            ins.op == IROp::ReturnFromInterrupt || ins.op == IROp::TrapWordImmediate ||
            (ins.op == IROp::MoveToSPR && ins.special_register == 287u))
            linkable = false;
    const auto fail = [&](const IRInstruction& ins, const std::string& error) {
        result.unsupported_addresses.push_back(ins.guest_address);
        result.error = error + " at " + HexAddress(ins.guest_address);
        return result;
    };
    try {
        bool left = false;
        // Which CR fields somebody still reads after each instruction. A branch
        // right after a comparison takes the ARM flags, so it does not count.
        std::vector<std::uint8_t> read_later(block.size());
        std::uint8_t live = here.cr_live_out;
        for (std::size_t i = block.size(); i-- != 0u;) {
            const CrFields fields = CrFieldsOf(block[i]);
            read_later[i] = live;
            if (i != 0u && fields.reads != 0u && (block[i].bo & 0x14u) == 0x04u &&
                (block[i].op == IROp::BranchConditional || block[i].op == IROp::BranchIndirect) &&
                HoldsBit(block[i - 1u], block[i].bi)) {
                const CrFields comparison = CrFieldsOf(block[--i]);
                read_later[i] = live;
                live = static_cast<std::uint8_t>((live & ~comparison.writes) | comparison.reads);
                continue;
            }
            live = static_cast<std::uint8_t>((live & ~fields.writes) | fields.reads);
        }
        for (std::size_t at = 0; at < block.size(); ++at) {
            const IRInstruction& ins = block[at];
            f.position = at;
            f.field_needed = (CrFieldsOf(ins).writes & ~read_later[at]) == 0u;
            switch (ins.op) {
            case IROp::LoadMultipleWord:
            case IROp::StoreMultipleWord:
                for (unsigned reg = ins.rd; reg < 32u; ++reg) {
                    IRInstruction scalar = ins;
                    scalar.op = ins.op == IROp::LoadMultipleWord ? IROp::LoadWord : IROp::StoreWord;
                    scalar.rd = static_cast<std::uint8_t>(reg);
                    scalar.immediate = ins.immediate + static_cast<std::int32_t>((reg - ins.rd) * 4u);
                    scalar.indexed = false;
                    scalar.update = false;
                    LinkedMemoryAccess(f, scalar, slow);
                }
                continue;
            case IROp::LoadWord: case IROp::StoreWord: case IROp::LoadByte: case IROp::StoreByte:
            case IROp::LoadHalfword: case IROp::LoadHalfwordAlgebraic: case IROp::StoreHalfword:
                LinkedMemoryAccess(f, ins, slow);
                continue;
            case IROp::LoadFloatSingle: case IROp::LoadFloatDouble:
            case IROp::StoreFloatSingle: case IROp::StoreFloatDouble:
                LinkedFloatMemory(f, ins, slow);
                continue;
            case IROp::LoadPairedQuantized: case IROp::StorePairedQuantized:
                LinkedPairedMemory(f, ins, slow);
                continue;
            case IROp::Branch: case IROp::BranchConditional: case IROp::BranchIndirect:
                if (ins.op == IROp::BranchIndirect && ins.indirect_ctr && (ins.bo & 0x04u) == 0u)
                    return fail(ins, "bcctr/bctrl cannot request CTR decrement/test because CTR supplies the target");
                LinkedBranch(f, ins, linkable);
                left = true;
                continue;
            case IROp::PairedSingleOp:
                LinkedRuntimeCall(f, ins, SharedCode::PairedCall);
                f.Forget(kCr);
                continue;
            case IROp::FloatAdd: case IROp::FloatSubtract: case IROp::FloatMultiply:
            case IROp::FloatDivide: case IROp::FloatCompareOrdered: case IROp::FloatCompareUnordered:
            case IROp::FloatRoundToSingle: case IROp::FloatConvertToIntegerWordZero:
            case IROp::MoveFromFPSCR: case IROp::MoveToFPSCRFields: case IROp::SetFPSCRBit:
            case IROp::FloatReciprocalSquareRootEstimate: case IROp::FloatReciprocalEstimate:
            case IROp::FloatSelect: case IROp::FloatFusedNegativeMultiplySubtractSingle:
            case IROp::FloatFusedMultiplyAdd:
                if (!LinkedFloatArithmetic(f, ins)) {
                    LinkedRuntimeCall(f, ins, SharedCode::ScalarCall);
                    f.Forget(kCr);
                }
                continue;
            default: break;
            }
            if (EmitInteger(f, ins)) continue;
            // Everything else: the reference lowering. It reads PPCState, which
            // is current, and may use r5-r8 or change any guest register.
            f.ForgetAll();
            std::string error;
            switch (ins.op) {
            case IROp::IntegerRuntime:
                LinkedRuntimeCall(f, ins, SharedCode::IntegerCall);
                break;
            case IROp::DataCacheBlockZero:
                EmitDataCacheBlockZero(e, ins, reference_faults);
                break;
            case IROp::TrapWordImmediate:
                EmitTrapWordImmediate(e, ins, program_exceptions);
                break;
            case IROp::RotateLeftMaskVariable:
                if (!EmitRotateLeftMaskVariable(e, ins, error)) return fail(ins, error);
                break;
            case IROp::MoveCRField:
                if (!EmitMoveCRField(e, ins, error)) return fail(ins, error);
                break;
            case IROp::CRAnd: case IROp::CRAndComplement: case IROp::CREquivalent: case IROp::CRNand:
            case IROp::CRNor: case IROp::CROr: case IROp::CROrComplement: case IROp::CRXor:
                if (!EmitCRLogical(e, ins, error)) return fail(ins, error);
                break;
            case IROp::SystemCall:
                EmitExceptionCallback(e, ins, static_cast<std::uint32_t>(offsetof(PPCState, system_call_callback)));
                f.Epilogue();
                left = true;
                break;
            case IROp::ReturnFromInterrupt:
                EmitExceptionCallback(e, ins, static_cast<std::uint32_t>(offsetof(PPCState, return_from_interrupt_callback)));
                f.Epilogue();
                left = true;
                break;
            default:
                if (ins.op == IROp::MoveToSPR && ins.special_register == 287u)
                    EmitPvrWrite(e, ins, program_exceptions);
                else if (!EmitInstruction(e, ins, error))
                    return fail(ins, error);
                break;
            }
        }
        if (!left) {
            const std::uint64_t next = static_cast<std::uint64_t>(block.back().guest_address) + 4u;
            if (next > std::numeric_limits<std::uint32_t>::max()) {
                result.error = "fallthrough PC wraps the 32-bit guest address space";
                return result;
            }
            f.Exit(static_cast<std::uint32_t>(next), linkable, true);
        }
        hot_words = e.words.size();
        // The rare part. Calls into the shared code leave their arguments in
        // the words behind the call.
        for (const LinkedEmitter::ColdExit& exit : f.cold_exits) {
            e.SetBranchTarget(exit.from, e.words.size());
            f.CallShared(exit.ran_out ? SharedCode::RanOut : SharedCode::Leave);
            e.Emit(exit.target);
        }
        for (const SlowPath& path : slow) {
            e.SetBranchTarget(path.from, e.words.size());
            if (path.also_from >= 0)
                e.SetBranchTarget(static_cast<std::size_t>(path.also_from), e.words.size());
            if (path.value_constant) e.EmitLoadConstant(2, static_cast<std::uint32_t>(path.value));
            else if (path.value >= 0) e.Emit(0xE1A02000u | static_cast<std::uint32_t>(path.value));
            if (path.result < 0 && path.before_word != 0u) e.Emit(path.before_word);
            e.EmitLoadState(12, path.callback);
            f.CallShared(SharedCode::SlowAccess);
            e.Emit(path.pc);
            if (path.result >= 0) {
                if (path.before_word != 0u) e.Emit(path.before_word);
                e.Emit(0xE1A00000u | static_cast<std::uint32_t>(path.result) << 12);
                if (path.after_word != 0u) e.Emit(path.after_word);
            }
            e.SetBranchTarget(e.EmitBranch(kCondAL), path.resume);
        }
        if (!reference_faults.empty()) {
            for (std::size_t fixup : reference_faults) e.SetBranchTarget(fixup, e.words.size());
            e.EmitLoadState(0, kStateFault);
            e.Emit(0xE3500000u);
            f.JumpShared(kCondNE, SharedCode::Epilogue);
            e.EmitLoadConstant(5, 1u); // callback missing
            e.EmitStoreState(5, kStateFault);
            f.Epilogue();
        }
        for (const LinkedEmitter::FifoFault& fault : f.fifo_faults) {
            e.SetBranchTarget(fault.from, e.words.size());
            e.EmitLoadConstant(0, fault.pc);
            e.EmitStoreState(0, kStatePc);
            f.Epilogue();
        }
        if (!program_exceptions.empty()) {
            for (std::size_t fixup : program_exceptions) e.SetBranchTarget(fixup, e.words.size());
            f.Epilogue();
        }
    } catch (const char* message) {
        result.error = message;
        return result;
    }
    FinishBlock(e, result, hot_words);
    if (result.success) {
        result.links = std::move(f.links);
        result.shared = std::move(f.shared);
    }
    return result;
}

std::vector<std::uint32_t> BuildSharedCode(std::uint32_t (&starts)[static_cast<int>(SharedCode::Count)]) {
    Emitter e;
    std::vector<std::size_t> to_epilogue;
    const auto start = [&](SharedCode piece) {
        starts[static_cast<int>(piece)] = static_cast<std::uint32_t>(e.words.size());
    };
    start(SharedCode::Indirect); // first: it runs most
    e.Emit(0xE35B0000u); // CMP r11,#0
    const std::size_t out = e.EmitBranch(kCondEQ);
    e.EmitLoadState(2, static_cast<std::uint32_t>(offsetof(PPCState, link_cache)));
    static_assert(kLinkCacheEntries == 4096u && sizeof(LinkCacheEntry) == 8u, "link cache layout");
    e.Emit(0xE1A00901u); // MOV r0,r1,LSL #18
    e.Emit(0xE08228A0u); // ADD r2,r2,r0,LSR #17 (r1 is a multiple of 4)
    e.Emit(0xE1C220D0u); // LDRD r2,r3,[r2]
    e.Emit(0xE1520001u); // CMP r2,r1
    e.Emit(0x024BB001u); // SUBEQ r11,r11,#1
    e.Emit(0x012FFF13u); // BXEQ r3
    start(SharedCode::LeaveToR1);
    e.SetBranchTarget(out, e.words.size());
    e.EmitStoreState(1, kStatePc);
    start(SharedCode::Epilogue);
    const std::size_t epilogue = e.words.size();
    e.EmitStoreState(11, kStateBudget);
    e.Emit(0xE8BD8FF8u); // POP {r3-r11,pc}
    start(SharedCode::RanOut);
    e.Emit(0xE3A0B000u); // MOV r11,#0
    start(SharedCode::Leave);
    e.Emit(0xE59E0000u); // LDR r0,[lr]
    e.EmitStoreState(0, kStatePc);
    e.EmitStoreState(11, kStateBudget);
    e.Emit(0xE8BD8FF8u);
    start(SharedCode::SlowAccess);
    e.Emit(0xE2201102u); // EOR r1,r0,#0x80000000: the address
    e.Emit(0xE58DE000u); // STR lr,[sp]: the slot of the saved r3
    e.Emit(0xE59E0000u); // LDR r0,[lr]
    e.EmitStoreState(0, kStatePc);
    e.Emit(0xE1A00004u); // MOV r0,r4
    e.Emit(kBlxR12);
    e.EmitLoadState(2, kStateFault);
    e.Emit(0xE3520000u); // CMP r2,#0
    to_epilogue.push_back(e.EmitBranch(kCondNE));
    e.Emit(0xE59DE000u); // LDR lr,[sp]
    e.Emit(0xE28EF004u); // ADD pc,lr,#4
    for (const auto& call : {std::make_pair(SharedCode::ScalarCall, offsetof(PPCState, scalar_fp_callback)),
                             std::make_pair(SharedCode::PairedCall, offsetof(PPCState, paired_single_callback)),
                             std::make_pair(SharedCode::IntegerCall, offsetof(PPCState, integer_callback))}) {
        start(call.first);
        e.Emit(0xE58DE000u);
        e.Emit(0xE59E0000u);
        e.Emit(0xE59E1004u); // LDR r1,[lr,#4]
        e.EmitStoreState(0, kStatePc);
        e.Emit(0xE1A00004u);
        e.EmitLoadState(12, static_cast<std::uint32_t>(call.second));
        e.Emit(kBlxR12);
        e.EmitLoadState(0, kStateFault);
        e.Emit(0xE3500000u);
        to_epilogue.push_back(e.EmitBranch(kCondNE));
        e.Emit(0xE59DE000u);
        e.Emit(0xE28EF008u); // ADD pc,lr,#8
    }
    for (const std::size_t fixup : to_epilogue) e.SetBranchTarget(fixup, epilogue);
    std::string error;
    if (!e.Finalize(error)) return {};
    return std::move(e.words);
}
} // namespace double_rock::ppc
