#pragma once

#include "double_rock/armv6k_codegen.hpp"

#include <cstdint>
#include <string>

namespace double_rock::ppc {

enum class PPCExceptionKind : std::uint32_t {
    None = 0,
    SystemCall = 1,
    Program = 2,
    ExternalInterrupt = 3
};

enum class PPCExceptionFault : std::uint32_t {
    None = 0,
    CallbackUnavailable = 1,
    InstructionAddressOverflow = 2
};

// Models the Gekko/750-class architectural state transition for an sc
// instruction. SRR0 receives the following instruction address; SRR1 receives
// the pre-exception MSR; PC receives the 0xC00 vector selected by MSR[IP].
void EnterSystemCallException(PPCState& state,
                              std::uint32_t instruction_address) noexcept;

// Enter the Gekko/750-class Program exception vector for a faulting instruction.
void EnterProgramException(PPCState& state,
                           std::uint32_t instruction_address) noexcept;

// Enter the Gekko/750-class External Interrupt vector (0x500). `resume_pc` is
// the address of the first instruction that has NOT executed; it is saved in
// SRR0 so a later rfi resumes exactly there. The caller is responsible for
// checking MSR[EE] (see ExternalInterruptsEnabled) and that no other
// exception is already pending; this function does not check either.
void EnterExternalInterrupt(PPCState& state,
                            std::uint32_t resume_pc) noexcept;

// True when MSR[EE] is set, i.e. an asserted external interrupt may be taken.
bool ExternalInterruptsEnabled(const PPCState& state) noexcept;

// Models rfi. In supervisor state it restores MSR from SRR1 and PC from SRR0.
// If invoked in problem state, it raises a program exception at 0x700 instead.
void ExecuteReturnFromInterrupt(PPCState& state,
                                std::uint32_t instruction_address) noexcept;

// HLE system-call handlers call this after servicing the pending syscall.
// It clears only the pending exception metadata and resumes at resume_pc.
// Acknowledge an exception so the dispatcher can execute the guest vector
// currently in state.pc. The saved SRR state, exception kind, and vector remain.
bool AcknowledgePendingException(PPCState& state) noexcept;

bool CompletePendingSystemCall(PPCState& state,
                               std::uint32_t resume_pc) noexcept;

// Callback pointers in PPCState are 32-bit target addresses. Binding is
// atomic and intentionally refuses pointer truncation on 64-bit hosts.
bool BindPPCExceptionCallbacks(PPCState& state, std::string& error) noexcept;

} // namespace double_rock::ppc
