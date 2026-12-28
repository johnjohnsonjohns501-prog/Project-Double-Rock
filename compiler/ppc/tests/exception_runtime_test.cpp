#include "double_rock/exception_runtime.hpp"

#include <cstdint>
#include <iostream>
#include <string>

namespace {
int failures = 0;
void Check(bool condition, const char* name)
{
    if (condition) std::cout << "[PASS] " << name << '\n';
    else { std::cerr << "[FAIL] " << name << '\n'; ++failures; }
}
}

int main()
{
    using namespace double_rock::ppc;

    PPCState low{};
    low.msr = 0x0001DFBFull; // ILE=1, ME=1, IP=0, all ordinary enable bits set.
    EnterSystemCallException(low, 0x80001000u);
    Check(low.srr0 == 0x80001004u, "sc saves the next guest instruction in SRR0");
    Check(low.srr1 == 0x0001DFBFull, "sc saves the pre-exception MSR in SRR1");
    Check(low.msr == 0x00011001u, "sc preserves ILE/ME and derives LE from ILE while masking exception bits");
    Check(low.pc == 0x00000C00u && low.exception_vector == 0x00000C00u,
          "sc selects the low system-call vector when MSR[IP] is clear");
    Check(low.exception_pending == 1u &&
          low.exception_kind == static_cast<std::uint32_t>(PPCExceptionKind::SystemCall),
          "sc exposes a pending system-call exception to the HLE dispatcher");

    PPCState high{};
    high.msr = 0x00000040u | 0x00000001u; // IP and LE.
    EnterSystemCallException(high, 0x80002000u);
    Check(high.pc == 0xFFF00C00u && high.srr0 == 0x80002004u,
          "sc selects the high system-call vector when MSR[IP] is set");

    PPCState vector_dispatch{};
    vector_dispatch.msr = 0x00004000u; // Problem state is cleared on exception entry.
    EnterSystemCallException(vector_dispatch, 0x80001800u);
    const std::uint32_t saved_vector = vector_dispatch.exception_vector;
    const std::uint32_t saved_srr0 = vector_dispatch.srr0;
    Check(AcknowledgePendingException(vector_dispatch),
          "exception dispatcher can acknowledge a pending exception before entering its guest vector");
    Check(vector_dispatch.pc == saved_vector && vector_dispatch.srr0 == saved_srr0 &&
          vector_dispatch.exception_kind == static_cast<std::uint32_t>(PPCExceptionKind::SystemCall) &&
          vector_dispatch.exception_pending == 0u,
          "acknowledging an exception preserves vector PC, SRR state, and exception kind");
    Check(!AcknowledgePendingException(vector_dispatch),
          "an already acknowledged exception cannot be acknowledged twice");

    Check(CompletePendingSystemCall(low, 0x80001004u),
          "HLE can complete a pending system call at its saved return address");
    Check(low.pc == 0x80001004u && low.exception_pending == 0u &&
          low.exception_kind == static_cast<std::uint32_t>(PPCExceptionKind::None),
          "completing a system call clears pending exception metadata");
    EnterSystemCallException(low, 0x80001000u);
    Check(!CompletePendingSystemCall(low, 0x80001002u) && low.exception_pending == 1u,
          "HLE cannot resume at an unaligned guest instruction address");

    PPCState returned{};
    returned.msr = 0x00001000u; // supervisor state
    returned.srr0 = 0x80003000u;
    returned.srr1 = 0x00010001u;
    returned.exception_pending = 1u;
    returned.exception_kind = static_cast<std::uint32_t>(PPCExceptionKind::SystemCall);
    returned.exception_vector = 0x00000C00u;
    ExecuteReturnFromInterrupt(returned, 0x80002FFCu);
    Check(returned.pc == 0x80003000u && returned.msr == 0x00010001u,
          "rfi restores the saved guest PC and MSR");
    Check(returned.exception_pending == 0u &&
          returned.exception_kind == static_cast<std::uint32_t>(PPCExceptionKind::None) &&
          returned.exception_vector == 0u,
          "successful rfi clears pending exception state");

    PPCState privileged{};
    privileged.msr = 0x00004040u; // problem state and high exception-vector prefix
    ExecuteReturnFromInterrupt(privileged, 0x80004000u);
    Check(privileged.srr0 == 0x80004000u && privileged.srr1 == 0x00004040u,
          "problem-state rfi raises a program exception at the faulting instruction");
    Check(privileged.pc == 0xFFF00700u && privileged.exception_pending == 1u &&
          privileged.exception_kind == static_cast<std::uint32_t>(PPCExceptionKind::Program),
          "privileged rfi attempt selects the high program-exception vector");

    PPCState program_exception{};
    program_exception.msr = 0x00014040u; // ILE=1, IP=1, problem state.
    EnterProgramException(program_exception, 0x8017679Cu);
    Check(program_exception.srr0 == 0x8017679Cu &&
          program_exception.srr1 == 0x00014040u &&
          program_exception.pc == 0xFFF00700u &&
          program_exception.msr == 0x00010041u,
          "explicit Program exception saves faulting PC/MSR and selects high vector");

    PPCState overflow{};
    overflow.srr0 = 0x12345678u;
    EnterSystemCallException(overflow, 0xFFFFFFFCu);
    Check(overflow.srr0 == 0x12345678u &&
          overflow.exception_fault == static_cast<std::uint32_t>(PPCExceptionFault::InstructionAddressOverflow),
          "sc refuses a return address that wraps the guest address space");

    // External interrupt (vector 0x500) entry.
    PPCState ext{};
    ext.msr = 0x0001D03Bu | 0x8000u; // ILE, EE, ME, IR/DR, RI ... EE set
    Check(ExternalInterruptsEnabled(ext), "MSR[EE] set reports external interrupts enabled");
    const std::uint32_t ext_old_msr = ext.msr;
    EnterExternalInterrupt(ext, 0x800F803Cu);
    Check(ext.srr0 == 0x800F803Cu, "external interrupt saves the not-yet-executed PC in SRR0");
    Check(ext.srr1 == ext_old_msr, "external interrupt saves the pre-exception MSR in SRR1");
    Check(ext.pc == 0x00000500u && ext.exception_vector == 0x00000500u,
          "external interrupt selects the low 0x500 vector when MSR[IP] is clear");
    Check(!ExternalInterruptsEnabled(ext), "external interrupt entry clears MSR[EE] (no nesting)");
    Check((ext.msr & 0x00004000u) == 0u, "external interrupt entry clears MSR[PR]");
    Check(ext.exception_pending == 1u &&
          ext.exception_kind == static_cast<std::uint32_t>(PPCExceptionKind::ExternalInterrupt),
          "external interrupt is exposed as a pending ExternalInterrupt exception");
    ExecuteReturnFromInterrupt(ext, 0x00000500u);
    Check(ext.pc == 0x800F803Cu && ext.msr == ext_old_msr && ExternalInterruptsEnabled(ext),
          "rfi after an external interrupt resumes at SRR0 with EE restored");

    PPCState ext_high{};
    ext_high.msr = 0x8000u | 0x40u;
    EnterExternalInterrupt(ext_high, 0x80001000u);
    Check(ext_high.pc == 0xFFF00500u, "external interrupt uses the high vector when MSR[IP] is set");

    PPCState ee_clear{};
    ee_clear.msr = 0x00001000u;
    Check(!ExternalInterruptsEnabled(ee_clear), "MSR[EE] clear reports external interrupts masked");

    PPCState bind_state{};
    bind_state.system_call_callback = 0x11111111u;
    bind_state.return_from_interrupt_callback = 0x22222222u;
    bind_state.program_exception_callback = 0x33333333u;
    std::string error;
    const bool bound = BindPPCExceptionCallbacks(bind_state, error);
    if (sizeof(void*) != sizeof(std::uint32_t)) {
        Check(!bound && bind_state.system_call_callback == 0x11111111u &&
              bind_state.return_from_interrupt_callback == 0x22222222u &&
              bind_state.program_exception_callback == 0x33333333u,
              "64-bit host refuses callback pointer truncation without changing PPCState");
    } else {
        Check(bound && bind_state.system_call_callback != 0u &&
              bind_state.return_from_interrupt_callback != 0u &&
              bind_state.program_exception_callback != 0u,
              "32-bit target binds all exception callbacks");
    }

    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "PPC exception runtime tests passed\n";
    return 0;
}
