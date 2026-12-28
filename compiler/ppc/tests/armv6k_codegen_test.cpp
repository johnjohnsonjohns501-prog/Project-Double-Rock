#include "double_rock/armv6k_codegen.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

using namespace double_rock::ppc;
namespace {
int failures = 0;
void Check(bool ok, const char* name) {
    if (!ok) { ++failures; std::cerr << "FAIL: " << name << '\n'; }
}
std::uint32_t D(unsigned op, unsigned rt, unsigned ra, unsigned imm) {
    return (op << 26) | (rt << 21) | (ra << 16) | (imm & 0xffffu);
}
std::uint32_t X(unsigned rt, unsigned ra, unsigned rb, unsigned xo, bool rc = false) {
    return (31u << 26) | (rt << 21) | (ra << 16) | (rb << 11) | (xo << 1) | (rc ? 1u : 0u);
}
const IRInstruction Lift(std::uint32_t addr, std::uint32_t word) {
    return LiftInstruction(addr, word);
}
}

int main() {
    // addi r3,0,7 ; add r4,r3,r3 ; subf r5,r3,r4 ; ori r6,r5,0x1234
    const std::vector<IRInstruction> block = {
        Lift(0x80001000u, D(14, 3, 0, 7)),
        Lift(0x80001004u, X(4, 3, 3, 266)),
        Lift(0x80001008u, X(5, 3, 4, 40)),
        Lift(0x8000100Cu, D(24, 5, 6, 0x1234))
    };
    const ARMv6KCodegenResult result = CompileBasicBlock(block);
    Check(result.success, "compile supported straight-line block");
    Check(result.error.empty(), "successful result has no error");
    Check(result.arm_words.size() >= 2 + 4, "code contains prologue, body, and epilogue");
    Check(!result.little_endian_bytes.empty() && result.little_endian_bytes.size() == result.arm_words.size() * 4u,
          "code bytes are little-endian serialization of ARM words");
    Check(!result.arm_words.empty() && result.arm_words[0] == 0xE92D41F0u, "AAPCS prologue saves r4-r8 and lr with call alignment");
    Check(result.arm_words.size() >= 2 && result.arm_words[1] == 0xE1A04000u, "state pointer moved into r4");
    bool ori_reads_rs = false, ori_writes_ra = false, subf_order = false;
    for (std::uint32_t word : result.arm_words) {
        ori_reads_rs |= word == 0xE5945014u;  // source GPR5
        ori_writes_ra |= word == 0xE5845018u; // destination GPR6
        subf_order |= word == 0xE0465005u;    // r5 = r6 - r5
    }
    Check(ori_reads_rs && ori_writes_ra && subf_order,
          "logical RA/RS mapping and reverse-subtract operand order are preserved");

    // Stage 2.4 integer families: reverse subtract with carry, word multiplies,
    // and PPC's six-bit variable left-shift count.
    const auto subfic = CompileBasicBlock({Lift(0x80001020u, D(8, 3, 4, 0x1234u))});
    bool subfic_subs = false, subfic_xer = false, subfic_result = false;
    std::size_t subfic_xer_pos = subfic.arm_words.size();
    std::size_t subfic_result_pos = subfic.arm_words.size();
    for (std::size_t i = 0; i < subfic.arm_words.size(); ++i) {
        const std::uint32_t word = subfic.arm_words[i];
        subfic_subs |= word == 0xE0566005u; // SUBS r6,r6,r5 = SIMM - RA
        if (word == 0xE5848088u) { subfic_xer = true; subfic_xer_pos = i; }
        if (word == 0xE584600Cu) { subfic_result = true; subfic_result_pos = i; }
    }
    Check(subfic.success && subfic_subs && subfic_xer && subfic_result &&
          subfic_result_pos < subfic_xer_pos,
          "subfic stores SIMM-RA before the XER.CA helper reuses r6");

    const auto subfc = CompileBasicBlock({Lift(0x80001024u, X(3, 4, 5, 8, true))});
    bool subfc_subs = false, subfc_xer = false, subfc_cr0 = false;
    std::size_t subfc_result_pos = subfc.arm_words.size();
    std::size_t subfc_xer_pos = subfc.arm_words.size();
    std::size_t subfc_cr0_pos = subfc.arm_words.size();
    std::size_t subfc_preserve_pos = subfc.arm_words.size();
    for (std::size_t i = 0; i < subfc.arm_words.size(); ++i) {
        const std::uint32_t word = subfc.arm_words[i];
        subfc_subs |= word == 0xE0566005u; // SUBS r6,r6,r5 = RB - RA
        if (word == 0xE584600Cu) subfc_result_pos = i;
        if (word == 0xE5848088u) { subfc_xer = true; subfc_xer_pos = i; }
        if (word == 0xE5845084u) { subfc_cr0 = true; subfc_cr0_pos = i; }
        if (word == 0xE1A05006u) subfc_preserve_pos = i;
    }
    Check(subfc.success && subfc_subs && subfc_xer && subfc_cr0 &&
          subfc_result_pos < subfc_xer_pos &&
          subfc_preserve_pos < subfc_xer_pos && subfc_xer_pos < subfc_cr0_pos,
          "subfc preserves its result, updates XER.CA, then records CR0");

    const auto mullw = CompileBasicBlock({Lift(0x80001028u, X(3, 4, 5, 235, true))});
    bool mullw_mul = false, mullw_cr0 = false;
    for (std::uint32_t word : mullw.arm_words) {
        mullw_mul |= word == 0xE0050695u; // MUL r5,r5,r6; low word is architectural result
        mullw_cr0 |= word == 0xE5845084u;
    }
    Check(mullw.success && mullw_mul && mullw_cr0,
          "mullw emits low-word multiply and optional CR0 recording");

    // DR-143: mulli reads GPR0 when RA is zero (no literal-zero rule).
    const auto mulli_r0 = CompileBasicBlock({Lift(0x80001028u, 0x1C000003u)}); // mulli r0,r0,3
    const auto addi_r0 = CompileBasicBlock({Lift(0x80001028u, 0x38000003u)});  // li r0,3
    const auto loads_gpr0 = [](const std::vector<std::uint32_t>& words) {
        return std::find(words.begin(), words.end(), 0xE5945000u) != words.end(); // LDR r5,[r4]
    };
    Check(mulli_r0.success && loads_gpr0(mulli_r0.arm_words),
          "mulli with RA=0 multiplies GPR0, not literal zero");
    Check(addi_r0.success && !loads_gpr0(addi_r0.arm_words),
          "addi with RA=0 still uses literal zero");

    const auto mulhwu = CompileBasicBlock({Lift(0x8000102Cu, X(3, 4, 5, 11))});
    bool mulhwu_umull = false, mulhwu_store = false;
    for (std::uint32_t word : mulhwu.arm_words) {
        mulhwu_umull |= word == 0xE0887596u; // UMULL r7,r8,r5,r6; no destination/input overlap
        mulhwu_store |= word == 0xE584500Cu;
        mulhwu_store |= word == 0xE1A05008u; // move high product into result temp
    }
    Check(mulhwu.success && mulhwu_umull && mulhwu_store,
          "mulhwu emits unsigned long multiply and stores the high word");

    const auto slw = CompileBasicBlock({Lift(0x80001030u, X(3, 4, 5, 24, true))});
    bool slw_count_mask = false, slw_variable_lsl = false, slw_cr0 = false;
    for (std::uint32_t word : slw.arm_words) {
        slw_count_mask |= word == 0xE206603Fu; // RB & 63
        slw_variable_lsl |= word == 0xE1A05615u; // MOV r5,r5,LSL r6
        slw_cr0 |= word == 0xE5845084u;
    }
    Check(slw.success && slw_count_mask && slw_variable_lsl && slw_cr0,
          "slw masks to six shift-count bits and produces zero for counts 32-63");
    Check(result.arm_words.back() == 0xE8BD81F0u,
          "final code ends with the translated-block return sequence");

    // mtspr 287,r15 writes the read-only PVR. Supervisor mode ignores the
    // write; problem state takes a Program exception through its callback.
    const auto pvr_write = CompileBasicBlock({Lift(0x80001040u, 0x7DFF43A6u)});
    bool pvr_loads_program_callback = false;
    bool pvr_calls_callback = false;
    bool pvr_checks_problem_state = false;
    for (std::uint32_t word : pvr_write.arm_words) {
        pvr_loads_program_callback |= word == 0xE594C48Cu; // LDR ip,[r4,#1164]
        pvr_calls_callback |= word == 0xE12FFF3Cu; // BLX ip
        pvr_checks_problem_state |= word == 0xE3550000u; // CMP r5,#0 after masking MSR[PR]
    }
    Check(pvr_write.success && pvr_loads_program_callback && pvr_calls_callback &&
          pvr_checks_problem_state,
          "mtspr PVR compiles with supervisor no-op and problem-state Program-exception paths");

    // Record form: andi. r7,r8,0xf00 updates CR0 from result and XER[SO].
    const auto record = CompileBasicBlock({Lift(0x80002000u, D(28, 8, 7, 0x0f00))});
    Check(record.success, "record-form logical immediate compiles");
    bool has_xer_load = false, has_cr_store = false;
    for (std::uint32_t word : record.arm_words) {
        has_xer_load |= word == 0xE5945088u;
        has_cr_store |= word == 0xE5845084u;
    }
    bool has_lsr31 = false;
    for (std::uint32_t word : record.arm_words)
        has_lsr31 |= word == 0xE1A05FA5u;
    Check(has_xer_load && has_cr_store && has_lsr31,
          "record form extracts XER[SO] with LSR and writes CR0");

    // Non-encodable constants are synthesized inline so long blocks never
    // depend on an out-of-range end-of-block ARM literal pool.
    const auto constants = CompileBasicBlock({
        Lift(0x80003000u, D(14, 1, 0, 0x1234)),
        Lift(0x80003004u, D(14, 2, 0, 0x5678)),
        Lift(0x80003008u, D(14, 3, 0, 0x1234))
    });
    Check(constants.success, "non-encodable constants compile through inline immediates");
    bool contains_literal_ldr = false;
    unsigned immediate_data_ops = 0;
    for (std::uint32_t word : constants.arm_words) {
        contains_literal_ldr |= (word & 0xFFFF0000u) == 0xE59F0000u;
        const bool is_data_processing_immediate = (word & 0x0E000000u) == 0x02000000u;
        if (is_data_processing_immediate) ++immediate_data_ops;
    }
    Check(!contains_literal_ldr, "constant materialization emits no PC-relative literal LDR");
    Check(immediate_data_ops >= 6, "multi-byte constants are assembled from ARM rotated immediates");

    // An oversized basic block must still compile; no single trailing literal
    // pool can drift beyond ARM's 4095-byte PC-relative LDR reach.
    std::vector<IRInstruction> long_block;
    long_block.reserve(1400);
    for (unsigned n = 0; n < 1400; ++n) {
        long_block.push_back(Lift(0x80004000u + n * 4u, D(14, 1, 0, static_cast<std::uint16_t>(0x1234u + n))));
    }
    const auto long_constants = CompileBasicBlock(long_block);
    Check(long_constants.success, "large block avoids ARM literal-pool range failures");

    const std::uint32_t fmr_word = (63u << 26) | (2u << 21) | (1u << 11) | (72u << 1);
    const std::uint32_t fneg_word = (63u << 26) | (2u << 21) | (1u << 11) | (40u << 1);
    const std::uint32_t fabs_word = (63u << 26) | (2u << 21) | (1u << 11) | (264u << 1);
    const auto fmr = CompileBasicBlock({Lift(0x80003800u, fmr_word)});
    const auto fneg = CompileBasicBlock({Lift(0x80003804u, fneg_word)});
    const auto fabs = CompileBasicBlock({Lift(0x80003808u, fabs_word)});
    Check(fmr.success && fneg.success && fabs.success, "fmr/fneg/fabs lower as raw binary64 FPR operations");
    bool fmr_load_low = false, fmr_load_high = false;
    bool fmr_store_low = false, fmr_store_high = false;
    bool fneg_toggles_sign = false, fabs_clears_sign = false;
    for (std::uint32_t word : fmr.arm_words) {
        fmr_load_low |= word == 0xE59450D0u;  // LDR r5,[state,#FPR1 low]
        fmr_load_high |= word == 0xE59460D4u; // LDR r6,[state,#FPR1 high]
        fmr_store_low |= word == 0xE58450D8u; // STR r5,[state,#FPR2 low]
        fmr_store_high |= word == 0xE58460DCu;// STR r6,[state,#FPR2 high]
    }
    for (std::uint32_t word : fneg.arm_words)
        fneg_toggles_sign |= word == 0xE2266102u; // EOR r6,r6,#0x80000000
    for (std::uint32_t word : fabs.arm_words)
        fabs_clears_sign |= word == 0xE3C66102u; // BIC r6,r6,#0x80000000
    Check(fmr_load_low && fmr_load_high && fmr_store_low && fmr_store_high,
          "fmr copies the full 64-bit FPR state");
    Check(fneg_toggles_sign, "fneg toggles only the IEEE-754 sign bit");
    Check(fabs_clears_sign, "fabs clears only the IEEE-754 sign bit");
    const std::uint32_t fadds_word = (59u << 26) | (2u << 21) | (3u << 16) | (4u << 11) | (21u << 1);
    const std::uint32_t fmuls_word = (59u << 26) | (2u << 21) | (3u << 16) | (6u << 6) | (25u << 1);
    const auto fadds = CompileBasicBlock({Lift(0x8000380Cu, fadds_word)});
    const auto fmuls = CompileBasicBlock({Lift(0x80003810u, fmuls_word)});
    bool scalar_fp_callback_load = false, scalar_fp_blx = false, scalar_fp_fault_check = false;
    for (std::uint32_t word : fadds.arm_words) {
        scalar_fp_callback_load |= word == 0xE594C1CCu; // LDR ip,[state,#460]
        scalar_fp_blx |= word == 0xE12FFF3Cu;
        scalar_fp_fault_check |= word == 0xE59400A0u;
    }
    Check(fadds.success && fmuls.success && scalar_fp_callback_load && scalar_fp_blx && scalar_fp_fault_check,
          "scalar FP arithmetic emits callback dispatch and fault checking");

    const auto fcmpo = CompileBasicBlock({Lift(0x80003814u, (63u << 26) | (2u << 23) | (3u << 16) | (4u << 11) | (32u << 1))});
    const auto frsp = CompileBasicBlock({Lift(0x80003818u, (63u << 26) | (5u << 21) | (6u << 11) | (12u << 1))});
    const auto fctiwz = CompileBasicBlock({Lift(0x8000381Cu, (63u << 26) | (7u << 21) | (8u << 11) | (15u << 1))});
    Check(fcmpo.success && frsp.success && fctiwz.success,
          "fcmpo, frsp and fctiwz lower through the scalar FP callback");

    const auto load = CompileBasicBlock({Lift(0x80004000u, D(32, 3, 4, 0))});
    Check(load.success, "lwz lowers through the guest-memory callback ABI");
    bool load_callback = false, load_fault_check = false;
    for (std::uint32_t word : load.arm_words) {
        load_callback |= word == 0xE594C098u; // LDR ip,[r4,#load32_callback]
        load_fault_check |= word == 0xE59400A0u; // LDR r0,[r4,#memory_fault]
    }
    bool load_r3_store = false;
    for (std::uint32_t word : load.arm_words) load_r3_store |= word == 0xE584600Cu;
    Check(load_callback && load_fault_check && load_r3_store,
          "lwz emits helper dispatch, fault check, and destination writeback");

    const auto indexed_load = CompileBasicBlock({Lift(0x80004080u, X(3, 4, 5, 23))});
    bool indexed_base = false, indexed_offset = false;
    for (std::uint32_t word : indexed_load.arm_words) {
        indexed_base |= word == 0xE5945010u; // LDR r5,[r4,#GPR4]
        indexed_offset |= word == 0xE5946014u; // LDR r6,[r4,#GPR5]
    }
    Check(indexed_load.success && indexed_base && indexed_offset,
          "lwzx computes guest effective address from RA plus RB");

    const auto indexed_store = CompileBasicBlock({Lift(0x80004084u, X(3, 4, 5, 151))});
    bool indexed_store_callback = false, indexed_store_value = false;
    for (std::uint32_t word : indexed_store.arm_words) {
        indexed_store_callback |= word == 0xE594C09Cu;
        indexed_store_value |= word == 0xE594600Cu; // value from GPR3
    }
    Check(indexed_store.success && indexed_store_callback && indexed_store_value,
          "stwx passes indexed effective address and source value to guest memory");

    const auto indexed_load_update = CompileBasicBlock({Lift(0x80004088u, X(3, 4, 5, 55))});
    bool indexed_load_update_ra = false;
    for (std::uint32_t word : indexed_load_update.arm_words)
        indexed_load_update_ra |= word == 0xE5847010u;
    Check(indexed_load_update.success && indexed_load_update_ra,
          "lwzux writes effective address back to RA after successful load");

    const auto indexed_store_update = CompileBasicBlock({Lift(0x8000408Cu, X(7, 4, 5, 183))});
    bool indexed_store_update_ra = false;
    for (std::uint32_t word : indexed_store_update.arm_words)
        indexed_store_update_ra |= word == 0xE5847010u;
    Check(indexed_store_update.success && indexed_store_update_ra,
          "stwux writes effective address back to RA after successful store");

    const auto lbz = CompileBasicBlock({Lift(0x80004110u, D(34, 3, 4, 1))});
    const auto lhz = CompileBasicBlock({Lift(0x80004114u, D(40, 3, 4, 2))});
    const auto stb = CompileBasicBlock({Lift(0x80004118u, D(38, 3, 4, 1))});
    const auto sth = CompileBasicBlock({Lift(0x8000411Cu, D(44, 3, 4, 2))});
    bool lbz_callback = false, lhz_callback = false, stb_callback = false, sth_callback = false;
    for (std::uint32_t word : lbz.arm_words) lbz_callback |= word == 0xE594C0A4u; // load8 at offset 164
    for (std::uint32_t word : lhz.arm_words) lhz_callback |= word == 0xE594C0A8u; // load16 at offset 168
    for (std::uint32_t word : stb.arm_words) stb_callback |= word == 0xE594C0ACu; // store8 at offset 172
    for (std::uint32_t word : sth.arm_words) sth_callback |= word == 0xE594C0B0u; // store16 at offset 176
    Check(lbz.success && lhz.success && stb.success && sth.success &&
          lbz_callback && lhz_callback && stb_callback && sth_callback,
          "byte and halfword accesses select their width-specific memory callbacks");
    const auto lwbrx = CompileBasicBlock({Lift(0x80004128u, X(3, 4, 5, 534))});
    const auto lhbrx = CompileBasicBlock({Lift(0x8000412Cu, X(3, 4, 5, 790))});
    const auto stwbrx = CompileBasicBlock({Lift(0x80004130u, X(3, 4, 5, 662))});
    const auto sthbrx = CompileBasicBlock({Lift(0x80004134u, X(3, 4, 5, 918))});
    const auto has_word_rev = [](const ARMv6KCodegenResult& r) {
        return std::find(r.arm_words.begin(), r.arm_words.end(), 0xE6BF6F36u) != r.arm_words.end();
    };
    const auto has_half_rev = [](const ARMv6KCodegenResult& r) {
        return std::find(r.arm_words.begin(), r.arm_words.end(), 0xE6BF6FB6u) != r.arm_words.end();
    };
    Check(lwbrx.success && lhbrx.success && stwbrx.success && sthbrx.success &&
          has_word_rev(lwbrx) && has_half_rev(lhbrx) && has_word_rev(stwbrx) && has_half_rev(sthbrx),
          "byte-reverse word and halfword operations emit ARMv6 REV/REV16 around memory callbacks");

    const auto bad_byte_update = CompileBasicBlock({Lift(0x80004120u, D(35, 3, 0, 4))});
    const auto bad_half_alias = CompileBasicBlock({Lift(0x80004124u, D(41, 4, 4, 4))});
    Check(!bad_byte_update.success && !bad_byte_update.unsupported_addresses.empty() &&
          !bad_half_alias.success && !bad_half_alias.unsupported_addresses.empty(),
          "byte and halfword update forms reject RA=0 and load-destination aliasing");

    const auto store_update = CompileBasicBlock({Lift(0x80004100u, D(37, 7, 4, 12))});
    Check(store_update.success, "stwu lowers through the guest-memory callback ABI");
    bool store_callback = false, update_ra = false, effective_address_saved = false;
    for (std::uint32_t word : store_update.arm_words) {
        store_callback |= word == 0xE594C09Cu; // LDR ip,[r4,#store32_callback]
        update_ra |= word == 0xE5847010u; // STR r7,[r4,#gpr[4]]
        effective_address_saved |= word == 0xE1A07005u; // MOV r7,r5
    }
    Check(store_callback && update_ra && effective_address_saved,
          "stwu preserves effective address across callback and updates RA afterward");

    // Compare instructions populate the requested CR field and preserve XER[SO].
    const auto twi = CompileBasicBlock({Lift(0x800047F0u, D(3, 31, 0, 0))});
    bool twi_compare = false;
    bool twi_lt = false, twi_gt = false, twi_eq = false, twi_lo = false, twi_hi = false;
    for (std::uint32_t word : twi.arm_words) {
        twi_compare |= word == 0xE1550006u; // CMP r5,r6 (Rd must be zero)
        if ((word & 0x0F000000u) == 0x0A000000u) {
            const std::uint32_t condition = word >> 28;
            twi_lt |= condition == 0xBu;
            twi_gt |= condition == 0xCu;
            twi_eq |= condition == 0x0u;
            twi_lo |= condition == 0x3u;
            twi_hi |= condition == 0x8u;
        }
    }
    Check(twi.success && twi_compare && twi_lt && twi_gt && twi_eq && twi_lo && twi_hi,
          "twi lowers all signed and unsigned trap conditions to a program-exception path");

    const auto cmpi = CompileBasicBlock({Lift(0x80004800u, D(11, 2, 3, 0xfffe))});
    bool cmpi_xer = false, cmpi_cr = false, cmpi_signed_lt = false, cmpi_signed_gt = false;
    for (std::uint32_t word : cmpi.arm_words) {
        cmpi_xer |= word == 0xE5945088u;
        cmpi_cr |= word == 0xE5845084u;
        cmpi_signed_lt |= word == 0xB3A06008u;
        cmpi_signed_gt |= word == 0xC3A06004u;
    }
    Check(cmpi.success && cmpi_xer && cmpi_cr && cmpi_signed_lt && cmpi_signed_gt,
          "cmpi emits signed conditions and writes CR0 with XER summary-overflow");

    const auto cmpli_cr1 = CompileBasicBlock({Lift(0x80004810u, D(10, 4, 4, 0x8000))});
    bool cmpli_unsigned_lt = false, cmpli_unsigned_gt = false, cmpli_shift24 = false;
    for (std::uint32_t word : cmpli_cr1.arm_words) {
        cmpli_unsigned_lt |= word == 0x33A06008u;
        cmpli_unsigned_gt |= word == 0x83A06004u;
        cmpli_shift24 |= word == (0xE1A06006u | (24u << 7));
    }
    Check(cmpli_cr1.success && cmpli_unsigned_lt && cmpli_unsigned_gt && cmpli_shift24,
          "cmpli uses unsigned ARM conditions and writes the selected CR1 nibble");

    const auto cmp_register = CompileBasicBlock({Lift(0x80004820u, X(0, 4, 5, 0))});
    Check(cmp_register.success, "register cmp lowers to an ARM register comparison");
    const auto cmpl_register = CompileBasicBlock({Lift(0x80004830u, X(0, 4, 5, 32))});
    Check(cmpl_register.success, "register cmpl lowers to an unsigned ARM comparison");
    const auto cmp64 = CompileBasicBlock({Lift(0x80004840u, D(11, 2, 3, 1) | (1u << 21))});
    Check(!cmp64.success && !cmp64.unsupported_addresses.empty(),
          "64-bit compare is explicitly rejected by the 32-bit backend");

    const std::uint32_t rlwinm_word = (21u << 26) | (6u << 21) | (7u << 16) |
                                      (4u << 11) | (8u << 6) | (23u << 1) | 1u;
    const auto rotate_mask = CompileBasicBlock({Lift(0x80004900u, rlwinm_word)});
    bool rotate_emitted = false, mask_and_emitted = false, rotate_reads_rs = false;
    bool rotate_record_xer = false, rotate_record_cr = false;
    for (std::uint32_t word : rotate_mask.arm_words) {
        rotate_emitted |= word == 0xE1A05E65u; // ROR #28 == PPC rotate-left #4
        mask_and_emitted |= word == 0xE0055006u; // AND r5,r5,r6
        rotate_reads_rs |= word == 0xE5945018u; // GPR6 is the source register
        rotate_record_xer |= word == 0xE5945088u;
        rotate_record_cr |= word == 0xE5845084u;
    }
    Check(rotate_mask.success && rotate_emitted && mask_and_emitted && rotate_reads_rs &&
          rotate_record_xer && rotate_record_cr,
          "rlwinm rotates, applies a wrapped-width mask, and updates CR0 when Rc is set");

    const std::uint32_t rlwimi_word = (20u << 26) | (6u << 21) | (7u << 16) |
                                      (4u << 11) | (8u << 6) | (23u << 1) | 1u;
    const auto rotate_insert = CompileBasicBlock({Lift(0x80004980u, rlwimi_word)});
    bool insert_reads_old_ra = false, insert_bic = false, insert_orr = false;
    bool insert_writes_ra = false, insert_records_cr0 = false;
    for (std::uint32_t word : rotate_insert.arm_words) {
        insert_reads_old_ra |= word == 0xE594701Cu; // old destination GPR7
        insert_bic |= word == 0xE1C77006u; // BIC r7,r7,r6
        insert_orr |= word == 0xE1855007u; // ORR r5,r5,r7
        insert_writes_ra |= word == 0xE584501Cu;
        insert_records_cr0 |= word == 0xE5845084u;
    }
    Check(rotate_insert.success && insert_reads_old_ra && insert_bic && insert_orr &&
          insert_writes_ra && insert_records_cr0,
          "rlwimi preserves destination bits outside the mask and inserts rotated source bits");

    // rlwnm uses the low five bits of RB, then rotates and applies the wrapped mask.
    const std::uint32_t rlwnm_word = (23u << 26) | (6u << 21) | (7u << 16) |
                                     (8u << 11) | (3u << 6) | (19u << 1);
    const auto rotate_variable = CompileBasicBlock({Lift(0x80004A00u, rlwnm_word)});
    bool variable_shift_loaded = false, variable_count_masked = false;
    bool variable_negated = false, variable_ror = false;
    for (std::uint32_t word : rotate_variable.arm_words) {
        variable_shift_loaded |= word == 0xE5947020u; // GPR8, RB
        variable_count_masked |= word == 0xE207701Fu; // AND r7,r7,#31
        variable_negated |= word == 0xE2677000u; // RSB r7,r7,#0
        variable_ror |= word == 0xE1A05775u; // MOV r5,r5,ROR r7
    }
    Check(rotate_variable.success && variable_shift_loaded && variable_count_masked &&
          variable_negated && variable_ror,
          "rlwnm masks the shift count to five bits and emits a register-controlled rotate");

    // All CR logical operations must preserve unrelated CR bits and write the BT-selected bit.
    const auto xl = [](unsigned bt, unsigned ba, unsigned bb, unsigned xo) {
        return (19u << 26) | (bt << 21) | (ba << 16) | (bb << 11) | (xo << 1);
    };
    const std::vector<std::pair<unsigned, const char*>> cr_ops = {
        {257u, "crand"}, {129u, "crandc"}, {289u, "creqv"}, {225u, "crnand"},
        {33u, "crnor"}, {449u, "cror"}, {417u, "crorc"}, {193u, "crxor"}
    };
    bool all_cr_ops_compile = true;
    bool cr_load_seen = false, cr_store_seen = false, cr_destination_mask_seen = false;
    for (const auto& item : cr_ops) {
        const auto cr = CompileBasicBlock({Lift(0x80004B00u, xl(31, 0, 17, item.first))});
        all_cr_ops_compile &= cr.success;
        for (std::uint32_t word : cr.arm_words) {
            cr_load_seen |= word == 0xE5945084u; // LDR r5,[state,#CR]
            cr_store_seen |= word == 0xE5845084u; // STR r5,[state,#CR]
            cr_destination_mask_seen |= word == 0xE3A08001u; // MOV r8,#1 for BT=31
        }
    }
    Check(all_cr_ops_compile && cr_load_seen && cr_store_seen && cr_destination_mask_seen,
          "all eight CR logical operations compile and update only their destination bit");

    const auto mcrf = CompileBasicBlock({Lift(0x80004B40u, (19u << 26) | (3u << 23) | (5u << 18))});
    bool mcrf_cr_read = false, mcrf_cr_write = false, mcrf_nibble_mask = false;
    for (std::uint32_t word : mcrf.arm_words) {
        mcrf_cr_read |= word == 0xE5945084u;
        mcrf_cr_write |= word == 0xE5845084u;
        mcrf_nibble_mask |= word == 0xE206600Fu; // AND r6,r6,#15
    }
    Check(mcrf.success && mcrf_cr_read && mcrf_cr_write && mcrf_nibble_mask,
          "mcrf copies one CR nibble without disturbing other fields");

    const auto branch = CompileBasicBlock({Lift(0x80005000u, (18u << 26) | 0x100u)});
    Check(branch.success, "unconditional PPC branch lowers to a dispatcher PC update");
    bool branch_pc_stored = false;
    for (std::uint32_t word : branch.arm_words) {
        branch_pc_stored |= word == 0xE5845080u;
    }
    Check(branch_pc_stored, "branch writes PPCState.pc before returning to dispatcher");

    const auto conditional = CompileBasicBlock({Lift(0x80005100u, D(16, 12, 2, 0x20u))});
    Check(conditional.success, "conditional PPC branch lowers to CR-tested dispatch");
    unsigned arm_conditional_branches = 0;
    for (std::uint32_t word : conditional.arm_words)
        if ((word & 0x0F000000u) == 0x0A000000u && (word >> 28) != 0xEu)
            ++arm_conditional_branches;
    Check(arm_conditional_branches >= 1,
          "conditional branch emits a conditional ARM branch for CR predicate failure");
    bool all_branch_targets_valid = true;
    for (std::size_t i = 0; i < conditional.arm_words.size(); ++i) {
        const std::uint32_t word = conditional.arm_words[i];
        if ((word & 0x0E000000u) != 0x0A000000u) continue;
        std::int32_t displacement = static_cast<std::int32_t>(word & 0x00FFFFFFu);
        if ((displacement & 0x00800000) != 0) displacement |= static_cast<std::int32_t>(0xFF000000u);
        const std::int64_t target = static_cast<std::int64_t>(i) + 2 + displacement;
        all_branch_targets_valid &= target >= 0 &&
            target < static_cast<std::int64_t>(conditional.arm_words.size());
    }
    Check(all_branch_targets_valid, "conditional ARM branch fixups resolve inside emitted code");

    const auto ctr_branch = CompileBasicBlock({Lift(0x80005200u, D(16, 16, 0, 0x10u))});
    bool ctr_decremented = false;
    for (std::uint32_t word : ctr_branch.arm_words)
        ctr_decremented |= word == 0xE5845090u; // STR r5,[r4,#CTR]
    Check(ctr_branch.success && ctr_decremented,
          "bc implements CTR decrement when BO requests the CTR test");

    const auto branch_link = CompileBasicBlock({Lift(0x80005300u, (18u << 26) | 0x100u | 1u)});
    bool link_register_stored = false;
    for (std::uint32_t word : branch_link.arm_words)
        link_register_stored |= word == 0xE584508Cu; // STR r5,[r4,#LR]
    Check(branch_link.success && link_register_stored,
          "linked branch updates LR to the guest return address");

    const auto mflr = CompileBasicBlock({Lift(0x80005370u, 0x7c0802a6u)});
    bool mflr_reads_lr = false, mflr_writes_gpr0 = false;
    for (std::uint32_t word : mflr.arm_words) {
        mflr_reads_lr |= word == 0xE594508Cu; // LDR r5,[r4,#LR]
        mflr_writes_gpr0 |= word == 0xE5845000u; // STR r5,[r4,#GPR0]
    }
    Check(mflr.success && mflr_reads_lr && mflr_writes_gpr0,
          "mflr lowers through the guest LR field");

    const auto mtctr = CompileBasicBlock({Lift(0x80005374u, 0x7d8903a6u)});
    bool mtctr_reads_gpr12 = false, mtctr_writes_ctr = false;
    for (std::uint32_t word : mtctr.arm_words) {
        mtctr_reads_gpr12 |= word == 0xE5945030u; // LDR r5,[r4,#GPR12]
        mtctr_writes_ctr |= word == 0xE5845090u; // STR r5,[r4,#CTR]
    }
    Check(mtctr.success && mtctr_reads_gpr12 && mtctr_writes_ctr,
          "mtctr lowers through the guest CTR field");

    const auto cntlzw = CompileBasicBlock({Lift(0x80005378u, (31u<<26)|(3u<<21)|(4u<<16)|(26u<<1))});
    bool clz_emitted = false;
    for (std::uint32_t word : cntlzw.arm_words) clz_emitted |= word == 0xE16F5F15u;
    Check(cntlzw.success && clz_emitted,
          "cntlzw lowers to the ARMv6K CLZ instruction");

    const auto mfmsr = CompileBasicBlock({Lift(0x8000537Cu, 0x7c0000a6u)});
    const auto msr_offset = static_cast<std::uint32_t>(offsetof(PPCState, msr));
    bool mfmsr_reads_state = false;
    for (std::uint32_t word : mfmsr.arm_words)
        mfmsr_reads_state |= word == (0xE5940000u | (5u << 12) | msr_offset);
    Check(mfmsr.success && mfmsr_reads_state, "mfmsr reads the modeled PPC MSR state");

    const auto mtmsr = CompileBasicBlock({Lift(0x80005380u, 0x7c000124u)});
    bool mtmsr_writes_state = false;
    for (std::uint32_t word : mtmsr.arm_words)
        mtmsr_writes_state |= word == (0xE5840000u | (5u << 12) | msr_offset);
    Check(mtmsr.success && mtmsr_writes_state, "mtmsr writes the modeled PPC MSR state");

    const auto nor = CompileBasicBlock({Lift(0x80005384u, X(6, 0, 6, 124))});
    bool nor_emitted = false;
    for (std::uint32_t word : nor.arm_words) nor_emitted |= word == 0xE1E05005u;
    Check(nor.success && nor_emitted, "nor lowers to ARM ORR followed by MVN");

    const auto andc = CompileBasicBlock({Lift(0x80005388u, X(5, 4, 6, 60))});
    bool andc_bic = false;
    for (std::uint32_t word : andc.arm_words) andc_bic |= word == 0xE1C55006u;
    Check(andc.success && andc_bic, "andc lowers to ARM BIC");

    const auto neg = CompileBasicBlock({Lift(0x8000538Cu, X(5, 4, 0, 104, true))});
    bool neg_rsb = false;
    for (std::uint32_t word : neg.arm_words) neg_rsb |= word == 0xE2655000u;
    Check(neg.success && neg_rsb, "neg lowers to ARM reverse-subtract from zero");

    const auto subfe = CompileBasicBlock({Lift(0x80005390u, X(5, 4, 6, 136))});
    bool subfe_sbc = false;
    for (std::uint32_t word : subfe.arm_words) subfe_sbc |= word == 0xE0D66005u;
    Check(subfe.success && subfe_sbc, "subfe lowers to ARM SBC using XER.CA");

    const auto extsh = CompileBasicBlock({Lift(0x80005390u, X(7, 3, 0, 922))});
    bool extsh_shifts = false;
    for (std::uint32_t word : extsh.arm_words)
        if (word == 0xE1A05805u) extsh_shifts = true;
    Check(extsh.success && extsh_shifts, "extsh lowers through ARM sign-extension shifts");

    const auto addic = CompileBasicBlock({Lift(0x80005394u, D(13, 3, 4, 0xffff))});
    bool addic_sets_carry = false;
    for (std::uint32_t word : addic.arm_words) addic_sets_carry |= word == 0xE0955006u;
    Check(addic.success && addic_sets_carry, "addic. lowers to flag-setting ARM addition");

    // addic does not have addi's RA=0-as-literal-zero rule. This is the
    // exact form used by MM9's fill loop: addic. r0,r0,-1.
    const auto addic_r0 = CompileBasicBlock({Lift(0x80006564u, D(13, 0, 0, 0xffffu))});
    bool addic_reads_gpr0 = false, addic_writes_gpr0 = false, addic_r0_sets_flags = false;
    for (std::uint32_t word : addic_r0.arm_words) {
        addic_reads_gpr0 |= word == 0xE5945000u;  // LDR r5,[state,#GPR0]
        addic_writes_gpr0 |= word == 0xE5845000u; // STR r5,[state,#GPR0]
        addic_r0_sets_flags |= word == 0xE0955006u; // ADDS r5,r5,r6
    }
    Check(addic_r0.success && addic_reads_gpr0 && addic_writes_gpr0 && addic_r0_sets_flags,
          "addic. r0,r0,-1 reads and writes guest GPR0 instead of replacing it with -1");

    const auto srawi = CompileBasicBlock({Lift(0x80005398u, X(7, 3, 4, 824, true))});
    bool srawi_updates_xer = false;
    for (std::uint32_t word : srawi.arm_words)
        srawi_updates_xer |= word == (0xE5840000u | (6u << 12) | static_cast<std::uint32_t>(offsetof(PPCState, xer)));
    Check(srawi.success && srawi_updates_xer, "srawi computes arithmetic shift and updates XER.CA");

    const auto lha = CompileBasicBlock({Lift(0x8000539Cu, D(42, 3, 4, 12))});
    bool lha_uses_halfword_callback = false, lha_sign_extends = false;
    for (std::uint32_t word : lha.arm_words) {
        lha_uses_halfword_callback |= word == 0xE594C0A8u;
        lha_sign_extends |= word == 0xE1A06846u;
    }
    Check(lha.success && lha_uses_halfword_callback && lha_sign_extends,
          "lha uses the halfword callback and sign-extends the loaded value");

    const auto lmw = CompileBasicBlock({Lift(0x800053A0u, D(46, 30, 1, 0))});
    unsigned lmw_calls = 0;
    for (std::uint32_t word : lmw.arm_words) if (word == 0xE12FFF3Cu) ++lmw_calls;
    Check(lmw.success && lmw_calls == 2u, "lmw expands into ordered word loads through guest callbacks");

    const auto stmw = CompileBasicBlock({Lift(0x800053A4u, D(47, 30, 1, 0))});
    unsigned stmw_calls = 0;
    for (std::uint32_t word : stmw.arm_words) if (word == 0xE12FFF3Cu) ++stmw_calls;
    Check(stmw.success && stmw_calls == 2u, "stmw expands into ordered word stores through guest callbacks");

    const auto blr = CompileBasicBlock({Lift(0x80005380u, 0x4e800020u)});
    bool blr_loads_lr = false, blr_stores_pc = false;
    for (std::uint32_t word : blr.arm_words) {
        blr_loads_lr |= word == 0xE594708Cu; // LDR r7,[r4,#LR]
        blr_stores_pc |= word == 0xE5847080u; // STR r7,[r4,#PC]
    }
    Check(blr.success && blr_loads_lr && blr_stores_pc,
          "blr loads LR, aligns the target, and returns to the dispatcher");

    const auto bctr = CompileBasicBlock({Lift(0x80005384u, 0x4e800420u)});
    bool bctr_loads_ctr = false;
    for (std::uint32_t word : bctr.arm_words)
        bctr_loads_ctr |= word == 0xE5947090u; // LDR r7,[r4,#CTR]
    Check(bctr.success && bctr_loads_ctr,
          "bctr resolves its dynamic target from CTR");

    const auto bctrl = CompileBasicBlock({Lift(0x80005388u, 0x4e800421u)});
    bool bctrl_writes_lr = false;
    for (std::uint32_t word : bctrl.arm_words)
        bctrl_writes_lr |= word == 0xE584508Cu;
    Check(bctrl.success && bctrl_writes_lr,
          "bctrl captures CTR before setting the guest return address in LR");

    const auto invalid_bcctr = CompileBasicBlock({Lift(0x8000538Cu, 0x4c000420u | (16u << 21))});
    Check(!invalid_bcctr.success && invalid_bcctr.error.find("bcctr") != std::string::npos,
          "bcctr rejects BO encodings that request CTR decrement");

    const auto lfs = CompileBasicBlock({Lift(0x80005390u, D(48, 14, 5, 12))});
    bool lfs_callback = false;
    for (std::uint32_t word : lfs.arm_words) lfs_callback |= word == 0xE594C0B4u;
    Check(lfs.success && lfs_callback, "lfs dispatches through the binary32-to-FPR runtime callback");

    const auto lfd = CompileBasicBlock({Lift(0x80005394u, D(50, 15, 6, 16))});
    bool lfd_callback = false;
    for (std::uint32_t word : lfd.arm_words) lfd_callback |= word == 0xE594C0B8u;
    Check(lfd.success && lfd_callback, "lfd dispatches through the binary64-to-FPR runtime callback");

    const auto stfs = CompileBasicBlock({Lift(0x80005398u, D(52, 17, 7, 20))});
    bool stfs_callback = false;
    for (std::uint32_t word : stfs.arm_words) stfs_callback |= word == 0xE594C0BCu;
    Check(stfs.success && stfs_callback, "stfs dispatches through the FPR-to-binary32 runtime callback");

    const auto stfd = CompileBasicBlock({Lift(0x8000539Cu, D(54, 18, 8, 24))});
    bool stfd_callback = false;
    for (std::uint32_t word : stfd.arm_words) stfd_callback |= word == 0xE594C0C0u;
    Check(stfd.success && stfd_callback, "stfd dispatches through the FPR-to-binary64 runtime callback");

    const auto lfsu = CompileBasicBlock({Lift(0x800053A0u, D(49, 14, 5, 12))});
    bool lfsu_updates_ra = false;
    for (std::uint32_t word : lfsu.arm_words) lfsu_updates_ra |= word == 0xE5847014u;
    Check(lfsu.success && lfsu_updates_ra, "lfsu updates RA only on successful callback");

    const auto invalid_lfsu = CompileBasicBlock({Lift(0x800053A4u, D(49, 14, 0, 12))});
    Check(!invalid_lfsu.success && !invalid_lfsu.unsupported_addresses.empty(),
          "lfsu with RA=0 is rejected as an invalid PPC encoding");

    const auto bad_update = CompileBasicBlock({Lift(0x80005400u, D(33, 3, 0, 4))});
    Check(!bad_update.success && !bad_update.unsupported_addresses.empty(),
          "lwzu with RA=0 is rejected as an invalid PPC encoding");
    const auto alias_update = CompileBasicBlock({Lift(0x80005404u, D(33, 4, 4, 4))});
    Check(!alias_update.success && !alias_update.unsupported_addresses.empty(),
          "lwzu with RT=RA is rejected as an invalid PPC encoding");

    {
        auto PsqD = [](unsigned op, unsigned fr, unsigned ra, bool w, unsigned gi, unsigned d) {
            return (op << 26) | (fr << 21) | (ra << 16) | (w ? 0x8000u : 0u) | (gi << 12) | (d & 0xfffu);
        };
        auto HasWord = [](const ARMv6KCodegenResult& r, std::uint32_t w) {
            for (std::uint32_t x : r.arm_words) if (x == w) return true;
            return false;
        };
        const auto psq_l = CompileBasicBlock({Lift(0x80008000u, PsqD(56, 31, 1, false, 0, 0x58))});
        Check(psq_l.success && HasWord(psq_l, 0xE594C1F8u) && HasWord(psq_l, 0xE12FFF3Cu),
              "psq_l dispatches through the psq load callback (state+504)");
        const auto psq_st = CompileBasicBlock({Lift(0x80008004u, PsqD(60, 31, 1, true, 3, 0x58))});
        Check(psq_st.success && HasWord(psq_st, 0xE594C1FCu), "psq_st dispatches through the psq store callback (state+508)");
        const auto psq_lu = CompileBasicBlock({Lift(0x80008008u, PsqD(57, 2, 5, false, 0, 8))});
        Check(psq_lu.success, "psq_lu compiles");
        bool lu_updates_ra = false;
        for (std::uint32_t x : psq_lu.arm_words) lu_updates_ra |= x == (0xE5847000u | (5u * 4u));
        Check(lu_updates_ra, "psq_lu updates RA (r5) only after the callback succeeds");
        const auto bad_lu = CompileBasicBlock({Lift(0x8000800Cu, PsqD(57, 2, 0, false, 0, 8))});
        Check(!bad_lu.success && !bad_lu.unsupported_addresses.empty(), "psq_lu with RA=0 is rejected");
        const auto ps_mr = CompileBasicBlock({Lift(0x80008010u, 0x10200090u)});
        Check(ps_mr.success && HasWord(ps_mr, 0xE594C200u), "paired-single ops dispatch through state+512");
        auto Spr = [](unsigned rt, unsigned spr, unsigned xo) {
            return (31u << 26) | (rt << 21) | ((spr & 31u) << 16) | (((spr >> 5) & 31u) << 11) | (xo << 1);
        };
        const auto mtgqr = CompileBasicBlock({Lift(0x80008014u, Spr(3, 913, 467))});
        bool stores_gqr1 = false;
        for (std::uint32_t x : mtgqr.arm_words) stores_gqr1 |= (x & 0xFFFF0000u) == 0xE5840000u && (x & 0xFFFu) == 468u;
        Check(mtgqr.success && stores_gqr1, "mtspr GQR1 stores into PPCState.gqr[1] (offset 468)");
        const auto mfgqr = CompileBasicBlock({Lift(0x80008018u, Spr(3, 919, 339))});
        bool loads_gqr7 = false;
        for (std::uint32_t x : mfgqr.arm_words) loads_gqr7 |= (x & 0xFFFF0000u) == 0xE5940000u && (x & 0xFFFu) == 492u;
        Check(mfgqr.success && loads_gqr7, "mfspr GQR7 loads PPCState.gqr[7] (offset 492)");
        const auto hid2 = CompileBasicBlock({Lift(0x8000801Cu, Spr(3, 920, 339)), Lift(0x80008020u, Spr(3, 1008, 467))});
        Check(hid2.success, "HID2 and HID0 accesses compile");
        const auto bat = CompileBasicBlock({Lift(0x80008024u, Spr(3, 528, 467))});
        const auto bat_slot = GenericSpecialRegisterStorageIndex(528);
        const std::uint32_t bat_offset = static_cast<std::uint32_t>(offsetof(PPCState, generic_spr_storage)) +
                                         4u * static_cast<std::uint32_t>(bat_slot);
        bool stores_bat = false;
        for (std::uint32_t x : bat.arm_words)
            stores_bat |= x == (0xE5840000u | (5u << 12) | bat_offset);
        Check(bat.success && bat_slot >= 0 && stores_bat,
              "mtspr IBAT0U stores into the compact generic SPR bank");
        const auto mfspr_dabr = CompileBasicBlock({Lift(0x80008028u, Spr(7, 1013, 339))});
        const auto dabr_slot = GenericSpecialRegisterStorageIndex(1013);
        const std::uint32_t dabr_offset = static_cast<std::uint32_t>(offsetof(PPCState, generic_spr_storage)) +
                                          4u * static_cast<std::uint32_t>(dabr_slot);
        bool loads_dabr = false;
        for (std::uint32_t x : mfspr_dabr.arm_words)
            loads_dabr |= x == (0xE5940000u | (5u << 12) | dabr_offset);
        Check(mfspr_dabr.success && dabr_slot >= 0 && loads_dabr,
              "mfspr DABR loads from the compact generic SPR bank");
        const auto mftbl = CompileBasicBlock({Lift(0x8000802Cu, Spr(6, 268, 371))});
        const std::uint32_t tbl_offset = static_cast<std::uint32_t>(offsetof(PPCState, timebase));
        bool loads_tbl = false;
        for (std::uint32_t x : mftbl.arm_words)
            loads_tbl |= x == (0xE5940000u | (5u << 12) | tbl_offset);
        Check(mftbl.success && loads_tbl, "mftb TBL reads the low word of PPCState.timebase");
        const auto mttbu = CompileBasicBlock({Lift(0x80008030u, Spr(6, 285, 467))});
        bool stores_tbu = false;
        for (std::uint32_t x : mttbu.arm_words)
            stores_tbu |= x == (0xE5840000u | (5u << 12) | (tbl_offset + 4u));
        Check(mttbu.success && stores_tbu, "mtspr TBU writes the high word of PPCState.timebase");
        IRInstruction forced = Lift(0x80008034u, Spr(3, 521, 339));
        forced.op = IROp::MoveFromSPR; forced.special_register = 521;
        Check(!CompileBasicBlock({forced}).success, "hand-built IR with an unmodeled SPR is rejected");
    }

    {
        const auto lhax = CompileBasicBlock({Lift(0x8000802Cu, X(3, 4, 5, 343))});
        Check(lhax.success, "lhax indexed sign-extending load lowers through the halfword memory callback");
        const auto integer = CompileBasicBlock({Lift(0x80008030u, X(3, 4, 5, 491))});
        bool integer_callback = false;
        for (std::uint32_t word : integer.arm_words) integer_callback |= word == 0xE594C348u;
        Check(integer.success && integer_callback &&
              std::find(integer.arm_words.begin(), integer.arm_words.end(), 0xE12FFF3Cu) != integer.arm_words.end(),
              "integer arithmetic dispatches through the Stage 15 callback (state+840)");
    }

    {
        const std::uint32_t fp_words[] = {0xFFE0048Eu, 0xFDFEFD8Eu, 0xFFA0004Cu,
                                          0xFCA02034u, 0xECC6093Cu,
                                          ((59u << 26) | (5u << 21) | (4u << 11) | (24u << 1)), ((63u << 26) | (6u << 21) | (1u << 16) | (2u << 11) | (3u << 6) | (23u << 1))};
        bool all_fp_dispatch = true;
        for (std::uint32_t word : fp_words) {
            const auto compiled = CompileBasicBlock({Lift(0x80008040u, word)});
            const bool has_callback = std::find(compiled.arm_words.begin(), compiled.arm_words.end(),
                                                0xE594C1CCu) != compiled.arm_words.end();
            const bool has_call = std::find(compiled.arm_words.begin(), compiled.arm_words.end(),
                                            0xE12FFF3Cu) != compiled.arm_words.end();
            all_fp_dispatch = all_fp_dispatch && compiled.success && has_callback && has_call;
        }
        Check(all_fp_dispatch, "Stage 17 FPSCR and scalar FP operations dispatch through the checked scalar callback");
        const std::uint32_t ps_cmpu1_word = (4u << 26) | (3u << 23) | (1u << 16) | (2u << 11) | (64u << 1);
        const auto ps_cmpu1 = CompileBasicBlock({Lift(0x80008048u, ps_cmpu1_word)});
        const bool has_ps_callback = std::find(ps_cmpu1.arm_words.begin(), ps_cmpu1.arm_words.end(),
                                                0xE594C200u) != ps_cmpu1.arm_words.end();
        Check(ps_cmpu1.success && has_ps_callback,
              "ps_cmpu1 dispatches through the checked paired-single callback");
        const auto dcbz = CompileBasicBlock({Lift(0x80008044u, 0x7C001FECu)});
        const bool has_dcbz_callback = std::find(dcbz.arm_words.begin(), dcbz.arm_words.end(),
                                                 0xE594C468u) != dcbz.arm_words.end();
        const bool has_dcbz_call = std::find(dcbz.arm_words.begin(), dcbz.arm_words.end(),
                                             0xE12FFF3Cu) != dcbz.arm_words.end();
        Check(dcbz.success && has_dcbz_callback && has_dcbz_call,
              "dcbz lowers through its dedicated checked GuestMemory callback (state+1128)");
    }

    {
        const auto syscall = CompileBasicBlock({Lift(0x80009000u, 0x44000002u)});
        const bool syscall_callback_load = std::find(
            syscall.arm_words.begin(), syscall.arm_words.end(), 0xE594C484u) != syscall.arm_words.end();
        const bool syscall_call = std::find(
            syscall.arm_words.begin(), syscall.arm_words.end(), 0xE12FFF3Cu) != syscall.arm_words.end();
        const bool syscall_fault_store = std::find(
            syscall.arm_words.begin(), syscall.arm_words.end(), 0xE5845480u) != syscall.arm_words.end();
        Check(syscall.success && syscall_callback_load && syscall_call && syscall_fault_store,
              "sc dispatches through the checked system-call callback (state+1156)");

        const auto rfi = CompileBasicBlock({Lift(0x80009004u, 0x4C000064u)});
        const bool rfi_callback_load = std::find(
            rfi.arm_words.begin(), rfi.arm_words.end(), 0xE594C488u) != rfi.arm_words.end();
        const bool rfi_call = std::find(
            rfi.arm_words.begin(), rfi.arm_words.end(), 0xE12FFF3Cu) != rfi.arm_words.end();
        Check(rfi.success && rfi_callback_load && rfi_call,
              "rfi dispatches through the checked return-from-interrupt callback (state+1160)");
        Check(!CompileBasicBlock({Lift(0x80009008u, 0x4C000064u),
                                  Lift(0x8000900Cu, D(14, 3, 0, 1))}).success,
              "rfi must terminate its basic block");
    }

    const auto gap = CompileBasicBlock({Lift(0x80006000u, D(14, 1, 0, 1)),
                                        Lift(0x80006008u, D(14, 2, 0, 2))});
    Check(!gap.success && gap.error.find("contiguous") != std::string::npos,
          "non-contiguous instruction sequence rejected");

    const auto empty = CompileBasicBlock({});
    Check(!empty.success && empty.error.find("empty") != std::string::npos,
          "empty block rejected");

    IRInstruction invalid_register = Lift(0x80007000u, D(14, 1, 0, 1));
    invalid_register.rd = 32;
    const auto invalid = CompileBasicBlock({invalid_register});
    Check(!invalid.success && invalid.unsupported_addresses.size() == 1,
          "out-of-range guest register index rejected");

    if (failures) {
        std::cerr << failures << " test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "ARMv6K codegen checks passed\n";
    return EXIT_SUCCESS;
}
