#pragma once

#include "double_rock/ppc_ir.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace double_rock::ppc {

// 32-bit target ABI shared by generated ARM-state blocks and the runtime.
// Guest memory is sparse; generated loads/stores call the function pointers
// installed in these final fields. All pointer fields are 32-bit target
// addresses, even when host-side tests build this structure on a 64-bit host.
struct PPCState {
    std::uint32_t gpr[32]{};
    std::uint32_t pc{};
    std::uint32_t cr{};
    std::uint32_t xer{};
    std::uint32_t lr{};
    std::uint32_t ctr{};
    std::uint32_t memory_context{};
    std::uint32_t load32_callback{};
    std::uint32_t store32_callback{};
    std::uint32_t memory_fault{};
    std::uint32_t load8_callback{};
    std::uint32_t load16_callback{};
    std::uint32_t store8_callback{};
    std::uint32_t store16_callback{};
    std::uint32_t load_f32_to_fpr_callback{};
    std::uint32_t load_f64_to_fpr_callback{};
    std::uint32_t store_f32_from_fpr_callback{};
    std::uint32_t store_f64_from_fpr_callback{};
    std::uint64_t fpr[32]{}; // PPC FPRs stored as raw IEEE-754 binary64 bit patterns.
    std::uint32_t msr{}; // Modeled PowerPC machine-state register (raw guest bits).
    std::uint32_t scalar_fp_callback{}; // void callback(PPCState*, guest_instruction_word)
    // Stage 14: Gekko quantization registers and paired-single state.
    std::uint32_t gqr[8]{};                // GQR0-GQR7 (SPR 912-919)
    std::uint32_t hid0{};                  // SPR 1008, stored only
    std::uint32_t hid2{};                  // SPR 920, stored only (PSE/LSQE bits are not enforced)
    std::uint32_t psq_load_callback{};     // void cb(PPCState*, guest_address, guest_instruction_word)
    std::uint32_t psq_store_callback{};    // void cb(PPCState*, guest_address, guest_instruction_word)
    std::uint32_t paired_single_callback{};// void cb(PPCState*, guest_instruction_word)
    std::uint32_t paired_reserved{};       // keeps ps1 8-byte aligned on every ABI
    std::uint64_t ps1[32]{};               // second paired-single lane, raw binary64 bits
    // Stage 15: segment-register storage and generic integer helper callback.
    std::uint32_t segment_registers[16]{}; // SR0-SR15; flat-memory translation is not implemented.
    std::uint32_t integer_callback{};      // void callback(PPCState*, guest_instruction_word)
    // Stage 16: time-base state and compact storage for the other observed SPRs.
    // The dispatcher/runtime must advance timebase; translated mftb reads this value.
    std::uint64_t timebase{};              // low 32 bits at +0, high 32 bits at +4 on ARMv6K
    std::uint32_t generic_spr_storage[kGenericSpecialRegisterStorageCount]{};
    // Stage 17: scalar floating-point status/control and a checked dcbz bridge.
    std::uint32_t fpscr{};               // 32-bit Gekko FPSCR in architectural bit order
    std::uint32_t dcbz_callback{};       // void callback(PPCState*, guest_effective_address)
    // Stage 18: exception/interrupt architectural state and checked callbacks.
    std::uint32_t srr0{};                // SPR 26: exception return address
    std::uint32_t srr1{};                // SPR 27: saved machine state
    std::uint32_t exception_pending{};  // nonzero while an exception awaits HLE handling
    std::uint32_t exception_kind{};     // PPCExceptionKind numeric value
    std::uint32_t exception_vector{};  // effective vector address selected from MSR[IP]
    std::uint32_t exception_fault{};   // PPCExceptionFault numeric value
    std::uint32_t system_call_callback{}; // void cb(PPCState*, guest_instruction_address)
    std::uint32_t return_from_interrupt_callback{}; // void cb(PPCState*, guest_instruction_address)
    std::uint32_t program_exception_callback{}; // void cb(PPCState*, faulting_guest_instruction_address)
    // Diagnostic only: effective guest address for the most recent memory fault.
    // Appended to preserve every offset consumed by existing generated ARM code.
    std::uint32_t memory_fault_address{};
    // Version 2.0, for linked blocks. link_budget: blocks that may still run
    // before the dispatcher must be asked again. mem1: the host's
    // FlatMem1::ram, never null for linked blocks. link_cache:
    // LinkCacheEntry[kLinkCacheEntries].
    std::uint32_t link_budget{};
    std::uint32_t mem1{};
    std::uint32_t link_cache{};
    // Version 6.0, for linked blocks: nonzero cb(PPCState*, value) is a fault.
    // Stores to the graphics FIFO, which cannot be anything else.
    std::uint32_t fifo8_callback{};
    std::uint32_t fifo16_callback{};
    std::uint32_t fifo32_callback{};
};

struct alignas(8) LinkCacheEntry {
    std::uint32_t guest_pc{0xFFFFFFFFu};
    std::uint32_t code_address{};
};
constexpr std::uint32_t kLinkCacheEntries = 4096u;
// Linked blocks have no entry sequence of their own (version 12): the dispatcher
// enters all of them through RunLinkedBlock, other blocks jump to their start.

// Approximate Broadway time-base progression for deterministic AOT execution.
// The Wii time base runs at one tick per 12 Broadway CPU cycles (729 MHz / 12
// = 60.75 MHz). We use one modeled cycle per guest PPC instruction and keep a
// fractional remainder across blocks. This is sufficient for OSGetTick-based
// startup delays; device/vblank timing remains a separate runtime subsystem.
constexpr std::uint32_t kGuestTimebaseInstructionsPerTick = 12u;
inline void AdvanceGuestTimebase(PPCState& state,
                                 std::uint32_t guest_instruction_count,
                                 std::uint32_t& instruction_remainder) noexcept {
    const std::uint64_t accumulated =
        static_cast<std::uint64_t>(instruction_remainder) +
        static_cast<std::uint64_t>(guest_instruction_count);
    state.timebase += accumulated / kGuestTimebaseInstructionsPerTick;
    instruction_remainder = static_cast<std::uint32_t>(
        accumulated % kGuestTimebaseInstructionsPerTick);
}

// A place in a linked block that jumps to another block's linked entry.
struct BlockLink {
    std::uint32_t word_index{};
    std::uint32_t guest_target{};
};

// Pieces of code that all linked blocks of an image share.
enum class SharedCode : std::uint8_t {
    RanOut,     // called: link_budget is used up; the word after the call is the next pc
    Leave,      // called: the same, but the budget is kept
    LeaveToR1,  // next pc in r1
    Indirect,   // next pc in r1, through link_cache
    Epilogue,   // pc is stored already
    SlowAccess, // called: memory callback r12 for address r0 ^ 0x80000000, value r2; pc follows
    ScalarCall, PairedCall, IntegerCall, // called: guest pc and instruction word follow
    Count
};
struct SharedReference {
    std::uint32_t word_index{};
    SharedCode to{};
};
// The code all references go to, and where each piece starts, in words.
std::vector<std::uint32_t> BuildSharedCode(std::uint32_t (&starts)[static_cast<int>(SharedCode::Count)]);

// A branch between the common and the rare part of a block, in words.
struct SplitBranch {
    std::uint32_t from{}, to{};
};

struct ARMv6KCodegenResult {
    // CompileLinkedBlock only. The first `hot_words` words are what normally
    // runs; the rest may be placed anywhere, and split_branches, links and
    // shared are then given their distances.
    std::vector<BlockLink> links;
    std::vector<SharedReference> shared;
    std::vector<SplitBranch> split_branches;
    std::uint32_t hot_words{};
    bool success{};
    std::vector<std::uint32_t> arm_words;
    std::vector<std::uint8_t> little_endian_bytes;
    std::vector<std::uint32_t> unsupported_addresses;
    std::string error;
};

// Emit one contiguous PPC basic block as an ARMv6K ARM-state function:
// void translated_block(PPCState* state). Direct and conditional PPC branches
// update state.pc and return to the dispatcher. lwz/lwzu/stw/stwu use the
// memory callbacks in PPCState; the callbacks must be bound before execution.
ARMv6KCodegenResult CompileBasicBlock(const std::vector<IRInstruction>& block);

// Version 2.0: the same block with the same architectural result, made to be
// short. Guest registers stay in host registers within the block (every write
// still goes to PPCState at once), RAM is reached through DirectLines inline,
// and known successors are jumped to directly while link_budget lasts, so the
// number of blocks run per dispatcher call does not change. CompileBasicBlock
// is the reference it is compared with.
// cr_live_out: bit n is clear if nothing reads CR field n after this block
// before it is written again. The block then need not leave it correct.
struct LinkedBlockContext {
    std::uint8_t cr_live_out{0xFFu};
    // Guest start of the block whose common part is placed right behind this
    // one, or an odd number.
    std::uint32_t placed_next{1u};
    // Whether a guest address starts a block that may be jumped to directly.
    std::function<bool(std::uint32_t)> can_link;
    // r2 and r13 point into the small data areas for the whole run of a game.
    // 0: not known.
    std::uint32_t small_data_r2{}, small_data_r13{};
};
ARMv6KCodegenResult CompileLinkedBlock(const std::vector<IRInstruction>& block,
                                       const LinkedBlockContext& context);

// Version 6.0: the CR fields (bit n: field n) an instruction may read, and
// those it certainly writes completely.
struct CrFields {
    std::uint8_t reads{};
    std::uint8_t writes{};
};
CrFields CrFieldsOf(const IRInstruction& ins) noexcept;

} // namespace double_rock::ppc
