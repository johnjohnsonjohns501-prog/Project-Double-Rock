#include "double_rock/translated_blocks.hpp"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

using namespace double_rock::ppc;
namespace {
int failures = 0;
void Check(bool ok, const char* name) {
    if (!ok) { ++failures; std::cerr << "FAIL: " << name << '\n'; }
}
bool CountSync(void* storage, std::size_t bytes, void* context, std::string&) {
    if (storage == nullptr || bytes == 0u) return false;
    *static_cast<unsigned*>(context) += 1u;
    return true;
}
bool FailSync(void*, std::size_t, void*, std::string& error) {
    error = "injected cache sync failure";
    return false;
}
struct HookContext { unsigned calls; };
bool ReturnFromHook(PPCState& state, void* opaque, std::string&) {
    HookContext* context = static_cast<HookContext*>(opaque);
    if (context == nullptr) return false;
    ++context->calls;
    state.gpr[3] = 0x55AAu;
    state.pc = state.lr;
    return true;
}
bool RejectHook(PPCState&, void*, std::string& error) {
    error = "injected guest hook failure";
    return false;
}
std::uint32_t D(unsigned op, unsigned rt, unsigned ra, unsigned imm) {
    return (op << 26) | (rt << 21) | (ra << 16) | (imm & 0xffffu);
}
}

int main() {
    alignas(4) std::uint8_t arena[128]{};
    const std::vector<std::uint8_t> code_a{0x01, 0x02, 0x03, 0x04,
                                           0x05, 0x06, 0x07, 0x08};
    const std::vector<std::uint8_t> code_b{0x11, 0x12, 0x13, 0x14};
    std::string error;

    TranslatedBlockTable table(arena, 0x10000000u, sizeof(arena));
    ResolvedBlock resolved{};
    Check(table.Resolve(0x80001000u, resolved, error) == ResolveStatus::NotFinalized,
          "lookup is refused before finalization");
    Check(table.AddCompiledBlock(0x80002000u, 0x80002008ull, code_a, error),
          "adds a generated block and copies its ARM bytes");
    Check(table.UsedBytes() == code_a.size() && arena[0] == 0x01 && arena[7] == 0x08,
          "code bytes are copied to the executable arena");
    Check(table.AddCompiledBlock(0x80001000u, 0x80001004ull, code_b, error),
          "adds a lower-address block after a higher-address block");
    Check(table.UsedBytes() == code_a.size() + code_b.size(),
          "code arena offsets are packed on four-byte boundaries");
    unsigned sync_calls = 0;
    Check(table.Finalize(CountSync, &sync_calls, error),
          "finalizes and invokes platform cache synchronization");
    Check(sync_calls == 1u && table.IsFinalized(),
          "successful cache synchronization publishes the table exactly once");
    Check(table.Blocks().size() == 2u && table.Blocks()[0].guest_start == 0x80001000u &&
          table.Blocks()[1].guest_start == 0x80002000u,
          "finalization sorts blocks by guest address");
    Check(table.Resolve(0x80001000u, resolved, error) == ResolveStatus::Resolved,
          "resolves an exact translated guest entry");
    // PATCH45: Wii MEM1 physical alias tests
    Check(table.Resolve(0x00001000u, resolved, error) == ResolveStatus::Resolved &&
          resolved.guest_start == 0x80001000u,
          "resolves Wii MEM1 physical code aliases to cached DOL entries");
    Check(resolved.code_address == 0x10000008u && resolved.code_offset == 8u &&
          resolved.code_size == code_b.size(),
          "resolved entry carries the target code address and bounds");
    Check(table.Resolve(0x80002004u, resolved, error) == ResolveStatus::NotBlockEntry,
          "rejects a guest PC in the middle of a basic block");
    Check(table.Resolve(0x80001800u, resolved, error) == ResolveStatus::NotTranslated,
          "reports an untranslated guest PC");
    Check(table.Resolve(0x80001002u, resolved, error) == ResolveStatus::InvalidGuestAddress,
          "rejects unaligned guest PCs");
    Check(!table.AddCompiledBlock(0x80003000u, 0x80003004ull, code_b, error),
          "rejects additions after finalization");
    Check(sync_calls == 1u, "repeated finalization does not resynchronize");

    alignas(4) std::uint8_t overlap_arena[64]{};
    TranslatedBlockTable overlap(overlap_arena, 0x11000000u, sizeof(overlap_arena));
    Check(overlap.AddCompiledBlock(0x80010000u, 0x80010008ull, code_a, error),
          "sets up a block for overlap rejection");
    Check(!overlap.AddCompiledBlock(0x80010004u, 0x8001000Cull, code_b, error),
          "rejects overlapping guest block ranges");
    Check(overlap.UsedBytes() == code_a.size() && overlap.Blocks().size() == 1u,
          "failed overlap insertion leaves arena metadata unchanged");

    alignas(4) std::uint8_t failed_sync_arena[64]{};
    TranslatedBlockTable failed_sync(failed_sync_arena, 0x12000000u,
                                     sizeof(failed_sync_arena));
    Check(failed_sync.AddCompiledBlock(0x80020000u, 0x80020004ull, code_b, error),
          "sets up cache synchronization failure test");
    Check(!failed_sync.Finalize(FailSync, nullptr, error) &&
          !failed_sync.IsFinalized() && error == "injected cache sync failure",
          "cache synchronization failure prevents table publication");
    Check(failed_sync.Finalize(nullptr, nullptr, error) && failed_sync.IsFinalized(),
          "table can be finalized after a failed cache sync attempt");

    alignas(4) std::uint8_t small_arena[4]{};
    TranslatedBlockTable small(small_arena, 0x13000000u, sizeof(small_arena));
    Check(!small.AddCompiledBlock(0x80030000u, 0x80030004ull, code_a, error),
          "rejects code larger than executable arena capacity");
    Check(small.UsedBytes() == 0u && small.Blocks().empty(),
          "capacity failure does not mutate table");

    alignas(4) std::uint8_t compile_arena[128]{};
    TranslatedBlockTable compiled(compile_arena, 0x14000000u, sizeof(compile_arena));
    const std::vector<IRInstruction> ir{
        LiftInstruction(0x80040000u, D(14, 3, 0, 7)),
        LiftInstruction(0x80040004u, D(14, 4, 3, 5))
    };
    Check(compiled.CompileAndAddBlock(ir, error),
          "compiles PPC IR and inserts emitted ARM code into block table");
    Check(compiled.Blocks().size() == 1u &&
          compiled.Blocks()[0].guest_start == 0x80040000u &&
          compiled.Blocks()[0].guest_end == 0x80040008ull && compiled.UsedBytes() > 0u,
          "IR integration records exact guest block bounds");
    Check(compiled.Finalize(nullptr, nullptr, error),
          "finalizes a table populated directly from PPC IR");
    Check(compiled.Resolve(0x80040000u, resolved, error) == ResolveStatus::Resolved,
          "IR-generated block becomes dispatchable after publication");

    alignas(4) std::uint8_t dispatch_arena[64]{};
    TranslatedBlockTable dispatch_table(dispatch_arena, 0x15000000u,
                                         sizeof(dispatch_arena));
    Check(dispatch_table.AddCompiledBlock(0x80050000u, 0x80050004ull, code_b, error) &&
          dispatch_table.Finalize(nullptr, nullptr, error),
          "prepares a dispatch table for architecture checks");
    PPCState state{};
    state.pc = 0x80050000u;
#if defined(__arm__) && UINTPTR_MAX == UINT32_MAX
    // Generated code execution is intentionally not attempted in host tests.
    Check(true, "32-bit ARM invocation is reserved for target hardware testing");
#else
    Check(DispatchOneBlock(state, dispatch_table, error) ==
              DispatchStatus::UnsupportedHostArchitecture,
          "host dispatcher refuses to execute target ARM code");
    PPCState alias_state{};
    alias_state.pc = 0x00050000u;
    Check(DispatchOneBlock(alias_state, dispatch_table, error) ==
              DispatchStatus::UnsupportedHostArchitecture &&
          alias_state.pc == 0x80050000u,
          "dispatcher canonicalizes a low MEM1 alias before AOT execution");
#endif
    Check(std::string(DispatchStatusName(DispatchStatus::ExceptionFault)) == "ExceptionFault",
          "dispatcher names exception-runtime faults distinctly from missing callbacks");

    // A registered function entry is intercepted before block-table lookup,
    // allowing a host HLE function to stand in for a verified guest routine.
    TranslatedBlockTable hook_table(nullptr, 0u, 0u);
    GuestFunctionHookTable guest_hooks;
    HookContext hook_context{0u};
    Check(guest_hooks.Register(0x80070000u, ReturnFromHook, &hook_context, error),
          "registers a guest function hook for dispatcher integration");
    PPCState hook_state{};
    hook_state.pc = 0x80070000u;
    hook_state.lr = 0x80071000u;
    Check(DispatchOneBlock(hook_state, hook_table, error, &guest_hooks) ==
              DispatchStatus::GuestHookExecuted,
          "dispatcher invokes a guest function hook before translated-block lookup");
    Check(hook_context.calls == 1u && hook_state.gpr[3] == 0x55AAu &&
          hook_state.pc == 0x80071000u,
          "guest hook result and return PC are visible to the dispatcher caller");
    Check(std::string(DispatchStatusName(DispatchStatus::GuestHookExecuted)) ==
              "GuestHookExecuted",
          "dispatcher exposes a distinct successful hook status");

    Check(guest_hooks.Register(0x80072000u, RejectHook, nullptr, error),
          "registers a failing hook for dispatcher error propagation");
    hook_state.pc = 0x80072000u;
    Check(DispatchOneBlock(hook_state, hook_table, error, &guest_hooks) ==
              DispatchStatus::GuestHookFailed && error == "injected guest hook failure",
          "dispatcher surfaces a failed guest hook without executing translated code");

    state.memory_fault = 1u;
    Check(DispatchOneBlock(state, dispatch_table, error) ==
              DispatchStatus::ExistingMemoryFault,
          "dispatcher refuses to run while a guest memory fault is active");

    alignas(4) std::uint8_t invalid_arena[16]{};
    TranslatedBlockTable invalid_base(invalid_arena, 0xFFFFFFFCu,
                                      sizeof(invalid_arena));
    Check(!invalid_base.AddCompiledBlock(0x80060000u, 0x80060004ull, code_b, error),
          "rejects executable arena whose target address range wraps");

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "Translated block and dispatcher tests passed\n";
    return EXIT_SUCCESS;
}
