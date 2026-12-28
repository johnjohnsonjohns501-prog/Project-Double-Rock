#include "double_rock/ppc_ir.hpp"
#include <limits>
#include <array>

namespace double_rock::ppc {
namespace {
std::int32_t SignExtend(std::uint32_t value, unsigned bits) noexcept {
    const std::uint32_t mask = (std::uint32_t{1} << bits) - 1u;
    value &= mask;
    const std::uint32_t sign = std::uint32_t{1} << (bits - 1);
    return (value & sign) ? static_cast<std::int32_t>(static_cast<std::int64_t>(value) - (std::int64_t{1} << bits)) : static_cast<std::int32_t>(value);
}
std::uint8_t RT(std::uint32_t w) noexcept { return (w >> 21) & 31u; }
std::uint8_t RA(std::uint32_t w) noexcept { return (w >> 16) & 31u; }
std::uint8_t RB(std::uint32_t w) noexcept { return (w >> 11) & 31u; }
std::uint16_t XO(std::uint32_t w) noexcept { return (w >> 1) & 0x3ffu; }

// Gekko paired-single arithmetic/move subset executed by the paired runtime.
// Rc=1 forms need FPSCR->CR1 recording, which is not modeled, so they stay
// unsupported. Reserved register fields must be zero.
bool IsSupportedPairedSingleWord(std::uint32_t w) noexcept {
    if ((w & 1u) != 0u) return false;
    const std::uint32_t fa = (w >> 16) & 31u, fb = (w >> 11) & 31u, fc = (w >> 6) & 31u;
    const std::uint32_t xo5 = (w >> 1) & 31u;
    const std::uint16_t xo10 = XO(w);
    // ps_cmpu0/cmpo0/cmpu1/cmpo1 crfD,FRA,FRB; reserved bits and Rc are zero.
    if (xo10 == 0u || xo10 == 32u || xo10 == 64u || xo10 == 96u) {
        return ((w >> 21) & 3u) == 0u;
    }
    if (xo5 == 8u || xo5 == 16u) { // X-form: the whole 10-bit XO must match
        switch (XO(w)) {
        case 40: case 72: case 136: case 264: return fa == 0u; // ps_neg/mr/nabs/abs
        case 528: case 560: case 592: case 624: return true;   // ps_merge00/01/10/11
        default: return false;
        }
    }
    switch (xo5) { // A-form
    case 18: case 20: case 21: return fc == 0u;            // ps_div/sub/add
    case 12: case 13: case 25: return fb == 0u;            // ps_muls0/muls1/mul
    case 10: case 11: case 14: case 15: case 23:           // sum0/sum1/madds0/madds1/sel
    case 28: case 29: case 30: case 31: return true;       // msub/madd/nmsub/nmadd
    default: return false;
    }
}
}

namespace {
constexpr std::array<std::uint16_t, kGenericSpecialRegisterStorageCount> kGenericSpecialRegisters{{
    18, 19, 22, 25, 26, 27,
    272, 273, 274, 275, 282, 287,
    528, 529, 530, 531, 532, 533, 534, 535,
    536, 537, 538, 539, 540, 541, 542, 543,
    560, 561, 562, 563, 564, 565, 566, 567,
    568, 569, 570, 571, 572, 573, 574, 575,
    921, 922, 923,
    936, 937, 938, 939, 940, 941, 942,
    952, 953, 954, 955, 956, 957, 958,
    1009, 1010, 1011, 1013, 1017, 1019
}};
}

std::int16_t GenericSpecialRegisterStorageIndex(std::uint16_t spr) noexcept {
    for (std::size_t i = 0; i < kGenericSpecialRegisters.size(); ++i) {
        if (kGenericSpecialRegisters[i] == spr) return static_cast<std::int16_t>(i);
    }
    return -1;
}

bool IsModeledSpecialRegister(std::uint16_t spr) noexcept {
    return spr == 1u || spr == 8u || spr == 9u ||
           (spr >= 912u && spr <= 920u) || spr == 1008u ||
           spr == 284u || spr == 285u ||
           GenericSpecialRegisterStorageIndex(spr) >= 0;
}

IRInstruction LiftInstruction(std::uint32_t a, std::uint32_t w) noexcept {
    IRInstruction i{}; i.guest_address=a; i.guest_word=w;
    const auto op=static_cast<std::uint8_t>(w>>26);
    i.rd=RT(w); i.ra=RA(w); i.rb=RB(w);
    const auto uimm=static_cast<std::uint16_t>(w);
    switch(op) {
    case 56: case 57: // psq_l / psq_lu RT,d(RA),W,I (D-form, 12-bit displacement)
    case 60: case 61: // psq_st / psq_stu
        i.op = (op == 56 || op == 57) ? IROp::LoadPairedQuantized : IROp::StorePairedQuantized;
        i.paired_w = (w & 0x8000u) != 0u;
        i.paired_i = static_cast<std::uint8_t>((w >> 12) & 7u);
        i.immediate = SignExtend(w & 0xfffu, 12);
        i.update = (op == 57 || op == 61);
        break;
    case 4: { // Gekko paired-single primary opcode
        const auto xo6 = static_cast<std::uint8_t>((w >> 1) & 63u);
        if (xo6 == 6u || xo6 == 7u || xo6 == 38u || xo6 == 39u) {
            // psq_lx/psq_stx/psq_lux/psq_stux FRT,RA,RB,W,I (bit 31 must be zero)
            if ((w & 1u) == 0u) {
                i.op = (xo6 == 6u || xo6 == 38u) ? IROp::LoadPairedQuantized : IROp::StorePairedQuantized;
                i.indexed = true;
                i.update = (xo6 == 38u || xo6 == 39u);
                i.paired_w = (w & 0x400u) != 0u;
                i.paired_i = static_cast<std::uint8_t>((w >> 7) & 7u);
            }
        } else if (IsSupportedPairedSingleWord(w)) {
            i.op = IROp::PairedSingleOp;
        }
        break;
    }
    case 3: // twi TO,RA,SI: trap-type program interrupt when a selected compare matches
        i.op=IROp::TrapWordImmediate;
        i.trap_option=RT(w);
        i.immediate=SignExtend(uimm,16);
        break;
    case 10: // cmpli
        i.op=IROp::CompareUnsignedImmediate;
        i.cr_field=static_cast<std::uint8_t>((w>>23)&7u);
        i.compare_64bit=(w&0x00200000u)!=0;
        i.immediate=static_cast<std::int32_t>(uimm);
        break;
    case 11: // cmpi
        i.op=IROp::CompareSignedImmediate;
        i.cr_field=static_cast<std::uint8_t>((w>>23)&7u);
        i.compare_64bit=(w&0x00200000u)!=0;
        i.immediate=SignExtend(uimm,16);
        break;
    case 20: // rlwimi rA,rS,SH,MB,ME
        i.op=IROp::RotateLeftInsert;
        i.rd=RA(w);
        i.ra=RT(w);
        i.shift=static_cast<std::uint8_t>((w>>11)&31u);
        i.mask_begin=static_cast<std::uint8_t>((w>>6)&31u);
        i.mask_end=static_cast<std::uint8_t>((w>>1)&31u);
        i.record=(w&1u)!=0;
        break;
    case 21: // rlwinm rA,rS,SH,MB,ME
        i.op=IROp::RotateLeftMask;
        i.rd=RA(w);
        i.ra=RT(w);
        i.shift=static_cast<std::uint8_t>((w>>11)&31u);
        i.mask_begin=static_cast<std::uint8_t>((w>>6)&31u);
        i.mask_end=static_cast<std::uint8_t>((w>>1)&31u);
        i.record=(w&1u)!=0;
        break;
    case 23: // rlwnm rA,rS,rB,MB,ME
        i.op=IROp::RotateLeftMaskVariable;
        i.rd=RA(w);
        i.ra=RT(w);
        i.rb=RB(w);
        i.mask_begin=static_cast<std::uint8_t>((w>>6)&31u);
        i.mask_end=static_cast<std::uint8_t>((w>>1)&31u);
        i.record=(w&1u)!=0;
        break;
    case 8: // subfic RT,RA,SIMM: RT = SIMM - RA, XER.CA updated by lowering
        i.op=IROp::SubtractFromCarryImmediate; i.immediate=SignExtend(uimm,16); break;
    case 12: case 13: // addic/addic.
        i.op=IROp::AddImmediateCarry;
        i.immediate=SignExtend(uimm,16);
        i.record=(op==13);
        break;
    case 14: i.op=IROp::AddImmediate; i.immediate=SignExtend(uimm,16); break;
    case 15: i.op=IROp::AddImmediateShifted; i.immediate=SignExtend(uimm,16); break;
    case 7: i.op=IROp::MultiplyImmediate; i.immediate=SignExtend(uimm,16); break;
    case 24: i.op=IROp::OrImmediate; i.rd=RA(w); i.ra=RT(w); i.immediate=uimm; break;
    case 25: i.op=IROp::OrImmediate; i.rd=RA(w); i.ra=RT(w); i.immediate=static_cast<std::int32_t>(static_cast<std::uint32_t>(uimm)<<16); break;
    case 26: i.op=IROp::XorImmediate; i.rd=RA(w); i.ra=RT(w); i.immediate=uimm; break;
    case 27: i.op=IROp::XorImmediate; i.rd=RA(w); i.ra=RT(w); i.immediate=static_cast<std::int32_t>(static_cast<std::uint32_t>(uimm)<<16); break;
    case 28: i.op=IROp::AndImmediate; i.rd=RA(w); i.ra=RT(w); i.immediate=uimm; i.record=true; break;
    case 29: i.op=IROp::AndImmediate; i.rd=RA(w); i.ra=RT(w); i.immediate=static_cast<std::int32_t>(static_cast<std::uint32_t>(uimm)<<16); i.record=true; break;
    case 48: case 49: // lfs/lfsu
        i.op=IROp::LoadFloatSingle; i.immediate=SignExtend(uimm,16); i.update=(op==49); break;
    case 50: case 51: // lfd/lfdu
        i.op=IROp::LoadFloatDouble; i.immediate=SignExtend(uimm,16); i.update=(op==51); break;
    case 52: case 53: // stfs/stfsu
        i.op=IROp::StoreFloatSingle; i.immediate=SignExtend(uimm,16); i.update=(op==53); break;
    case 54: case 55: // stfd/stfdu
        i.op=IROp::StoreFloatDouble; i.immediate=SignExtend(uimm,16); i.update=(op==55); break;
    case 32: case 33: i.op=IROp::LoadWord; i.immediate=SignExtend(uimm,16); i.update=(op==33); break;
    case 34: case 35: i.op=IROp::LoadByte; i.immediate=SignExtend(uimm,16); i.update=(op==35); break;
    case 36: case 37: i.op=IROp::StoreWord; i.immediate=SignExtend(uimm,16); i.update=(op==37); break;
    case 38: case 39: i.op=IROp::StoreByte; i.immediate=SignExtend(uimm,16); i.update=(op==39); break;
    case 40: case 41: i.op=IROp::LoadHalfword; i.immediate=SignExtend(uimm,16); i.update=(op==41); break;
    case 42: case 43: i.op=IROp::LoadHalfwordAlgebraic; i.immediate=SignExtend(uimm,16); i.update=(op==43); break;
    case 44: case 45: i.op=IROp::StoreHalfword; i.immediate=SignExtend(uimm,16); i.update=(op==45); break;
    case 46: i.op=IROp::LoadMultipleWord; i.immediate=SignExtend(uimm,16); break;
    case 47: i.op=IROp::StoreMultipleWord; i.immediate=SignExtend(uimm,16); break;
    case 18: { i.op=IROp::Branch; const auto d=SignExtend(w&0x03fffffcu,26); i.absolute=(w&2u)!=0; i.target=(i.absolute?0u:a)+static_cast<std::uint32_t>(d); i.record=(w&1u)!=0; break; }
    case 16: { i.op=IROp::BranchConditional; const auto d=SignExtend(w&0xfffcu,16); i.bo=static_cast<std::uint8_t>((w>>21)&31u); i.bi=static_cast<std::uint8_t>((w>>16)&31u); i.absolute=(w&2u)!=0; i.target=(i.absolute?0u:a)+static_cast<std::uint32_t>(d); i.record=(w&1u)!=0; break; }
    case 17: i.op=IROp::SystemCall; break;
    case 19: {
        const auto xo = XO(w);
        if (xo == 16u || xo == 528u) {
            i.op = IROp::BranchIndirect;
            i.bo = static_cast<std::uint8_t>((w >> 21) & 31u);
            i.bi = static_cast<std::uint8_t>((w >> 16) & 31u);
            i.record = (w & 1u) != 0;
            i.indirect_ctr = xo == 528u;
        } else if (xo == 50u) { // rfi: privileged return-from-interrupt instruction
            if (RT(w) == 0u && RA(w) == 0u && RB(w) == 0u && (w & 1u) == 0u)
                i.op = IROp::ReturnFromInterrupt;
        } else if (xo == 150u) { // isync: instruction-stream barrier in a static, single-threaded translation
            i.op = IROp::Nop;
        } else if (xo == 0u) { // mcrf BF,BFA
            i.op = IROp::MoveCRField;
            i.cr_field = static_cast<std::uint8_t>((w >> 23) & 7u);
            i.ra = static_cast<std::uint8_t>((w >> 18) & 7u); // source CR field
        } else {
            switch (xo) { // CR logical instructions, BT,BA,BB
            case 257: i.op=IROp::CRAnd; break;
            case 129: i.op=IROp::CRAndComplement; break;
            case 289: i.op=IROp::CREquivalent; break;
            case 225: i.op=IROp::CRNand; break;
            case 33:  i.op=IROp::CRNor; break;
            case 449: i.op=IROp::CROr; break;
            case 417: i.op=IROp::CROrComplement; break;
            case 193: i.op=IROp::CRXor; break;
            default: break;
            }
            if (i.op != IROp::Unsupported) {
                i.rd = RT(w); // BT
                i.ra = RA(w); // BA
                i.rb = RB(w); // BB
            }
        }
        break;
    }
    case 59: // Scalar single-precision A-form arithmetic (Rc=0 subset).
    case 63: { // Scalar double-precision A/X-form arithmetic and unary X-form ops.
        const auto xo = XO(w);
        const auto xo5 = static_cast<std::uint8_t>((w >> 1) & 31u);
        // Rc=1 copies FPSCR[0:3] into CR1. FPSCR record semantics are not
        // modeled, so only the Rc=0 encodings are accepted here.
        if (op == 63u && (w & 1u) == 0u && xo == 583u &&
            RA(w) == 0u && RB(w) == 0u) {
            // mffs FRT: FPSCR is returned in FPR bits 32:63.
            i.op = IROp::MoveFromFPSCR;
            i.rd = RT(w);
        } else if (op == 63u && (w & 1u) == 0u && xo == 711u &&
                   ((w >> 16) & 1u) == 0u) {
            // Gekko's 32-bit mtfsf path: L is ignored and W must select
            // the low-order word (FPR bits 32:63) used by the 32-bit FPSCR.
            i.op = IROp::MoveToFPSCRFields;
        } else if (op == 63u && (w & 1u) == 0u && xo == 38u &&
                   RA(w) == 0u && RB(w) == 0u) {
            // mtfsb1 BT. Gekko does not permit explicit writes to FEX/VX;
            // the runtime preserves those summary bits.
            i.op = IROp::SetFPSCRBit;
        } else if (op == 63u && (w & 1u) == 0u && xo == 26u && RA(w) == 0u) {
            // frsqrte FRT,FRB (estimate; FPSCR exception flags are not modeled).
            i.op = IROp::FloatReciprocalSquareRootEstimate;
            i.rd = RT(w);
            i.rb = RB(w);
        } else if (op == 59u && (w & 1u) == 0u && xo == 24u && RA(w) == 0u) {
            // fres FRT,FRB: Gekko single-precision reciprocal estimate.
            i.op = IROp::FloatReciprocalEstimate;
            i.rd = RT(w);
            i.rb = RB(w);
        } else if (op == 63u && (w & 1u) == 0u && xo5 == 23u) {
            // fsel FRT,FRA,FRB,FRC; raw instruction is dispatched to scalar-FP helper.
            i.op = IROp::FloatSelect;
            i.rd = RT(w);
            i.ra = RA(w);
            i.rb = RB(w);
        } else if (op == 63u && (w & 1u) == 0u &&
            (xo == 0u || xo == 32u) && ((w >> 21) & 3u) == 0u) {
            // fcmpu/fcmpo BF,FRA,FRB. The two reserved bits after BF must be zero.
            i.op = xo == 0u ? IROp::FloatCompareUnordered : IROp::FloatCompareOrdered;
            i.cr_field = static_cast<std::uint8_t>((w >> 23) & 7u);
            i.ra = RA(w);
            i.rb = RB(w);
        } else if (op == 63u && (w & 1u) == 0u &&
                   (xo == 12u || xo == 15u) && RA(w) == 0u) {
            // frsp/fctiwz FRT,FRB. FRA is reserved and must be zero.
            i.op = xo == 12u ? IROp::FloatRoundToSingle : IROp::FloatConvertToIntegerWordZero;
            i.rd = RT(w);
            i.rb = RB(w);
        } else if ((w & 1u) == 0u) {
            switch (xo5) {
            case 18: i.op=IROp::FloatDivide; break;
            case 20: i.op=IROp::FloatSubtract; break;
            case 21: i.op=IROp::FloatAdd; break;
            case 25: i.op=IROp::FloatMultiply; break;
            case 29: if (op == 63u) i.op=IROp::FloatFusedMultiplyAdd; break; // fmadd, used by MM10
            case 30: if (op == 59u) i.op=IROp::FloatFusedNegativeMultiplySubtractSingle; break; // fnmsubs
            default: break;
            }
            if (i.op != IROp::Unsupported) {
                i.rd = RT(w);  // FRT
                i.ra = RA(w);  // FRA
                if (xo5 == 25u) {
                    // fmul/fmuls is FRT,FRA,FRC; FRB is reserved and must be zero.
                    if (RB(w) != 0u) i.op = IROp::Unsupported;
                    else i.rb = static_cast<std::uint8_t>((w >> 6) & 31u);
                } else {
                    i.rb = RB(w); // FRB
                }
            }
            // Unary double-precision X-form operations have a reserved FRA.
            if (op == 63u && RA(w) == 0u) {
                switch (xo) {
                case 72:  i.op=IROp::MoveFloat; break;     // fmr FRT,FRB
                case 40:  i.op=IROp::NegateFloat; break;   // fneg FRT,FRB
                case 264: i.op=IROp::AbsoluteFloat; break; // fabs FRT,FRB
                default: break;
                }
                if (i.op == IROp::MoveFloat || i.op == IROp::NegateFloat ||
                    i.op == IROp::AbsoluteFloat) {
                    i.rd = RT(w);
                    i.rb = RB(w);
                }
            }
        }
        break;
    }
    case 31: {
        const std::uint32_t xo = XO(w);
        const std::uint32_t xo9 = xo & 0x1ffu;
        // OE-form integer arithmetic instructions. OE is carried in bit 21,
        // so both the base XO and XO+512 encodings are accepted.
        if (xo9 == 10u || xo9 == 138u || xo9 == 459u || xo9 == 491u ||
            (xo9 == 202u && RB(w) == 0u) || (xo9 == 200u && RB(w) == 0u)) {
            i.op = IROp::IntegerRuntime;
            break;
        }
        // Additional X-form integer and system instructions dispatched by the
        // tested runtime helper. These forms have no separate OE field.
        if (xo == 19u && RA(w) == 0u && RB(w) == 0u && (w & 1u) == 0u) {
            i.op = IROp::IntegerRuntime; // mfcr
            break;
        }
        if (xo == 144u && (w & 0x801u) == 0u) {
            i.op = IROp::IntegerRuntime; // mtcrf
            break;
        }
        if ((xo == 210u || xo == 595u) && RA(w) < 16u && RB(w) == 0u && (w & 1u) == 0u) {
            i.op = IROp::IntegerRuntime; // mtsr/mfsr (stored; no segment translation)
            break;
        }
        if (xo == 75u || xo == 412u || xo == 536u || xo == 792u) {
            i.op = IROp::IntegerRuntime; // mulhw, orc, srw, sraw
            break;
        }
        switch(xo) {
        case 0: // cmp
            i.op=IROp::CompareSignedRegister;
            i.cr_field=static_cast<std::uint8_t>((w>>23)&7u);
            i.compare_64bit=(w&0x00200000u)!=0;
            break;
        case 32: // cmpl
            i.op=IROp::CompareUnsignedRegister;
            i.cr_field=static_cast<std::uint8_t>((w>>23)&7u);
            i.compare_64bit=(w&0x00200000u)!=0;
            break;
        case 1014: // dcbz RA,RB: zero the aligned 32-byte Gekko data-cache block
            if (RT(w) == 0u && (w & 1u) == 0u) {
                i.op = IROp::DataCacheBlockZero;
                i.indexed = true;
            }
            break;
        case 54:  // dcbst RA,RB: cache-maintenance hint, guest memory is callback-backed
        case 86:  // dcbf RA,RB
        case 246: // dcbtst RA,RB: prefetch hint
        case 278: // dcbt RA,RB: prefetch hint
        case 598: // sync
        case 854: // eieio
        case 566: // tlbsync (no guest TLB in this flat-memory prototype)
            i.op = IROp::Nop;
            break;
        case 83: // mfmsr RT
            if (RA(w)==0u && RB(w)==0u && (w&1u)==0u) i.op=IROp::MoveFromMSR;
            break;
        case 146: // mtmsr RS
            if (RA(w)==0u && RB(w)==0u && (w&1u)==0u) i.op=IROp::MoveToMSR;
            break;
        case 26: // cntlzw RA,RS (RB must be zero)
            if (RB(w) == 0u) {
                i.op = IROp::CountLeadingZeros;
                i.rd = RA(w); // destination RA
                i.ra = RT(w); // source RS
                i.record = (w & 1u) != 0;
            }
            break;
        case 339: // mfspr RT,SPR
        case 467: { // mtspr SPR,RS
            // XFX-form SPR bits are split and reversed in the instruction word.
            const std::uint16_t spr = static_cast<std::uint16_t>(
                ((w >> 16) & 0x1fu) | (((w >> 11) & 0x1fu) << 5));
            // Only explicitly modeled SPRs are accepted. PVR (287) is
            // modeled separately: supervisor-mode writes are ignored by the
            // 750/Broadway, while problem-state writes raise a program exception.
            if ((w & 1u) == 0u && IsModeledSpecialRegister(spr)) {
                i.special_register = spr;
                i.op = XO(w) == 339u ? IROp::MoveFromSPR : IROp::MoveToSPR;
            }
            break;
        }
        case 371: { // mftb RT,TBR (TBR 268=TBL, 269=TBU)
            const std::uint16_t tbr = static_cast<std::uint16_t>(
                ((w >> 16) & 0x1fu) | (((w >> 11) & 0x1fu) << 5));
            if ((w & 1u) == 0u && (tbr == 268u || tbr == 269u)) {
                i.op = IROp::MoveFromTimeBase;
                i.special_register = tbr;
            }
            break;
        }
        case 470: // dcbi: no guest cache exists in the flat host-memory model.
        case 982: // icbi: generated code is immutable; no guest I-cache to invalidate.
            if ((w & 1u) == 0u && RT(w) == 0u) i.op = IROp::Nop;
            break;
        case 8: // subfc RT,RA,RB: RT = RB - RA, XER.CA updated by lowering
            i.op=IROp::SubtractFromCarry; i.record=(w&1u)!=0; break;
        case 11: // mulhwu RT,RA,RB
            i.op=IROp::MultiplyHighUnsigned; i.record=(w&1u)!=0; break;
        case 24: // slw RA,RS,RB
            i.op=IROp::ShiftLeftRegister; i.rd=RA(w); i.ra=RT(w); i.record=(w&1u)!=0; break;
        case 60: // andc RA,RS,RB
            i.op=IROp::AndComplement; i.rd=RA(w); i.ra=RT(w); i.record=(w&1u)!=0; break;
        case 104: // neg RT,RA (RB must be zero)
            if (RB(w)==0u) { i.op=IROp::Negate; i.rd=RT(w); i.ra=RA(w); i.record=(w&1u)!=0; }
            break;
        case 136: // subfe RT,RA,RB
            i.op=IROp::SubtractFromExtended; i.record=(w&1u)!=0; break;
        case 124: // nor RA,RS,RB (including the not alias)
            i.op=IROp::Nor; i.rd=RA(w); i.ra=RT(w); i.record=(w&1u)!=0; break;
        case 476: // nand RA,RS,RB, used by MM10
            i.op=IROp::Nand; i.rd=RA(w); i.ra=RT(w); i.record=(w&1u)!=0; break;
        case 824: // srawi RA,RS,SH
            i.op=IROp::ShiftRightArithmeticImmediate;
            i.rd=RA(w); i.ra=RT(w); i.shift=RB(w); i.record=(w&1u)!=0; break;
        case 922: // extsh RA,RS
            if (RB(w)==0u) { i.op=IROp::ExtendSignHalfword; i.rd=RA(w); i.ra=RT(w); i.record=(w&1u)!=0; }
            break;
        case 954: // extsb RA,RS
            if (RB(w)==0u) { i.op=IROp::ExtendSignByte; i.rd=RA(w); i.ra=RT(w); i.record=(w&1u)!=0; }
            break;
        case 266: i.op=IROp::Add; i.record=(w&1u)!=0; break; // addx
        case 40: i.op=IROp::SubtractFrom; i.record=(w&1u)!=0; break; // subfx
        case 235: i.op=IROp::MultiplyWord; i.record=(w&1u)!=0; break; // mullw
        case 28: i.op=IROp::And; i.rd=RA(w); i.ra=RT(w); i.record=(w&1u)!=0; break; // and / and.
        case 444: i.op=IROp::Or; i.rd=RA(w); i.ra=RT(w); i.record=(w&1u)!=0; break;
        case 316: i.op=IROp::Xor; i.rd=RA(w); i.ra=RT(w); i.record=(w&1u)!=0; break;
        case 534: i.op=IROp::LoadWord; i.update=false; i.indexed=true; i.byte_reverse=true; break; // lwbrx
        case 662: i.op=IROp::StoreWord; i.update=false; i.indexed=true; i.byte_reverse=true; break; // stwbrx
        case 790: i.op=IROp::LoadHalfword; i.update=false; i.indexed=true; i.byte_reverse=true; break; // lhbrx
        case 918: i.op=IROp::StoreHalfword; i.update=false; i.indexed=true; i.byte_reverse=true; break; // sthbrx
        case 535: i.op=IROp::LoadFloatSingle; i.update=false; i.indexed=true; break; // lfsx
        case 567: i.op=IROp::LoadFloatSingle; i.update=true; i.indexed=true; break; // lfsux
        case 599: i.op=IROp::LoadFloatDouble; i.update=false; i.indexed=true; break; // lfdx
        case 631: i.op=IROp::LoadFloatDouble; i.update=true; i.indexed=true; break; // lfdux
        case 663: i.op=IROp::StoreFloatSingle; i.update=false; i.indexed=true; break; // stfsx
        case 695: i.op=IROp::StoreFloatSingle; i.update=true; i.indexed=true; break; // stfsux
        case 727: i.op=IROp::StoreFloatDouble; i.update=false; i.indexed=true; break; // stfdx
        case 759: i.op=IROp::StoreFloatDouble; i.update=true; i.indexed=true; break; // stfdux
        case 23: i.op=IROp::LoadWord; i.update=false; i.indexed=true; break; // lwzx
        case 55: i.op=IROp::LoadWord; i.update=true; i.indexed=true; break; // lwzux
        case 87: i.op=IROp::LoadByte; i.update=false; i.indexed=true; break; // lbzx
        case 119: i.op=IROp::LoadByte; i.update=true; i.indexed=true; break; // lbzux
        case 151: i.op=IROp::StoreWord; i.update=false; i.indexed=true; break; // stwx
        case 183: i.op=IROp::StoreWord; i.update=true; i.indexed=true; break; // stwux
        case 215: i.op=IROp::StoreByte; i.update=false; i.indexed=true; break; // stbx
        case 247: i.op=IROp::StoreByte; i.update=true; i.indexed=true; break; // stbux
        case 279: i.op=IROp::LoadHalfword; i.update=false; i.indexed=true; break; // lhzx
        case 311: i.op=IROp::LoadHalfword; i.update=true; i.indexed=true; break; // lhzux
        case 407: i.op=IROp::StoreHalfword; i.update=false; i.indexed=true; break; // sthx
        case 439: i.op=IROp::StoreHalfword; i.update=true; i.indexed=true; break; // sthux
        case 343: i.op=IROp::LoadHalfwordAlgebraic; i.update=false; i.indexed=true; break; // lhax
        default: break;
        }
        break;
    }
    default: break;
    }
    return i;
}

LiftReport LiftWords(std::uint32_t base,const std::vector<std::uint32_t>& words) {
    LiftReport r; r.instructions.reserve(words.size());
    for(std::size_t n=0;n<words.size();++n) {
        const std::uint64_t addr=static_cast<std::uint64_t>(base)+n*4u;
        if(addr>std::numeric_limits<std::uint32_t>::max()) break;
        auto ins=LiftInstruction(static_cast<std::uint32_t>(addr),words[n]);
        if(ins.op==IROp::Unsupported) r.unsupported_addresses.push_back(ins.guest_address);
        r.instructions.push_back(ins);
    }
    return r;
}
const char* IROpName(IROp op) noexcept {
#define N(x) case IROp::x: return #x
    switch(op) { N(Unsupported); N(Nop); N(LoadImmediate); N(AddImmediate); N(AddImmediateShifted); N(AddImmediateCarry); N(MultiplyImmediate); N(OrImmediate); N(XorImmediate); N(AndImmediate); N(LoadWord); N(StoreWord); N(LoadByte); N(StoreByte); N(LoadHalfword); N(LoadHalfwordAlgebraic); N(StoreHalfword); N(LoadMultipleWord); N(StoreMultipleWord); N(Add); N(SubtractFrom); N(SubtractFromExtended); N(SubtractFromCarry); N(SubtractFromCarryImmediate); N(MultiplyWord); N(MultiplyHighUnsigned); N(ShiftLeftRegister); N(Negate); N(And); N(AndComplement); N(Or); N(Xor); N(Nor); N(Nand); N(ExtendSignByte); N(ExtendSignHalfword); N(ShiftRightArithmeticImmediate); N(CompareSignedImmediate); N(CompareUnsignedImmediate); N(CompareSignedRegister); N(TrapWordImmediate); N(CompareUnsignedRegister); N(RotateLeftMask); N(RotateLeftMaskVariable); N(RotateLeftInsert); N(MoveCRField); N(CRAnd); N(CRAndComplement); N(CREquivalent); N(CRNand); N(CRNor); N(CROr); N(CROrComplement); N(CRXor); N(MoveFromSPR); N(MoveToSPR); N(MoveFromTimeBase); N(MoveFromMSR); N(MoveToMSR); N(CountLeadingZeros); N(IntegerRuntime); N(MoveFloat); N(NegateFloat); N(AbsoluteFloat); N(FloatAdd); N(FloatSubtract); N(FloatMultiply); N(FloatDivide); N(FloatCompareOrdered); N(FloatCompareUnordered); N(FloatRoundToSingle); N(FloatConvertToIntegerWordZero); N(MoveFromFPSCR); N(MoveToFPSCRFields); N(SetFPSCRBit); N(FloatReciprocalSquareRootEstimate); N(FloatReciprocalEstimate); N(FloatSelect); N(FloatFusedNegativeMultiplySubtractSingle); N(FloatFusedMultiplyAdd); N(LoadFloatSingle); N(LoadFloatDouble); N(StoreFloatSingle); N(StoreFloatDouble); N(LoadPairedQuantized); N(StorePairedQuantized); N(PairedSingleOp); N(DataCacheBlockZero); N(Branch); N(BranchConditional); N(BranchIndirect); N(SystemCall); N(ReturnFromInterrupt); }
#undef N
    return "Unsupported";
}
} // namespace double_rock::ppc
