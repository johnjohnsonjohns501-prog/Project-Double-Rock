#include "double_rock/exception_runtime.hpp"

#include <cstdint>
#include <limits>

namespace double_rock::ppc {
namespace {
constexpr std::uint32_t kMsrIle = 0x00010000u; // MSR[15]
constexpr std::uint32_t kMsrEe  = 0x00008000u; // MSR[16]
constexpr std::uint32_t kMsrPr  = 0x00004000u; // MSR[17]
constexpr std::uint32_t kMsrMe  = 0x00001000u; // MSR[19]
constexpr std::uint32_t kMsrIp  = 0x00000040u; // MSR[25]
constexpr std::uint32_t kMsrLe  = 0x00000001u; // MSR[31]
constexpr std::uint32_t kExceptionPreservedMsr = kMsrIle | kMsrMe | kMsrIp;
constexpr std::uint32_t kSystemCallVector = 0x00000C00u;
constexpr std::uint32_t kProgramVector = 0x00000700u;
constexpr std::uint32_t kExternalInterruptVector = 0x00000500u;
constexpr std::uint32_t kHighVectorBase = 0xFFF00000u;

std::uint32_t ExceptionMsr(std::uint32_t old_msr) noexcept
{
    // 750CL/Gekko exception MSR table: ILE, ME and IP are preserved;
    // LE is loaded from ILE. POW, EE, PR, FP, FE0, SE, BE, FE1, IR, DR,
    // PM and RI are cleared on entry.
    const std::uint32_t preserved = old_msr & kExceptionPreservedMsr;
    return preserved | ((old_msr & kMsrIle) != 0u ? kMsrLe : 0u);
}

std::uint32_t ExceptionVectorBase(std::uint32_t old_msr) noexcept
{
    return (old_msr & kMsrIp) != 0u ? kHighVectorBase : 0u;
}

extern "C" void double_rock_ppc_program_exception_callback(
    PPCState* state, std::uint32_t instruction_address) noexcept
{
    if (state != nullptr) EnterProgramException(*state, instruction_address);
}

extern "C" void double_rock_ppc_system_call_callback(
    PPCState* state, std::uint32_t instruction_address) noexcept
{
    if (state != nullptr) EnterSystemCallException(*state, instruction_address);
}

extern "C" void double_rock_ppc_rfi_callback(
    PPCState* state, std::uint32_t instruction_address) noexcept
{
    if (state != nullptr) ExecuteReturnFromInterrupt(*state, instruction_address);
}

} // namespace

void EnterProgramException(PPCState& state,
                           std::uint32_t instruction_address) noexcept
{
    const std::uint32_t old_msr = state.msr;
    state.srr0 = instruction_address;
    state.srr1 = old_msr;
    state.msr = ExceptionMsr(old_msr);
    state.exception_vector = ExceptionVectorBase(old_msr) | kProgramVector;
    state.pc = state.exception_vector;
    state.exception_kind = static_cast<std::uint32_t>(PPCExceptionKind::Program);
    state.exception_pending = 1u;
    state.exception_fault = static_cast<std::uint32_t>(PPCExceptionFault::None);
}

void EnterExternalInterrupt(PPCState& state,
                            std::uint32_t resume_pc) noexcept
{
    const std::uint32_t old_msr = state.msr;
    state.srr0 = resume_pc;
    state.srr1 = old_msr;
    state.msr = ExceptionMsr(old_msr); // clears EE, so no nested external IRQ
    state.exception_vector = ExceptionVectorBase(old_msr) | kExternalInterruptVector;
    state.pc = state.exception_vector;
    state.exception_kind = static_cast<std::uint32_t>(PPCExceptionKind::ExternalInterrupt);
    state.exception_pending = 1u;
    state.exception_fault = static_cast<std::uint32_t>(PPCExceptionFault::None);
}

bool ExternalInterruptsEnabled(const PPCState& state) noexcept
{
    return (state.msr & kMsrEe) != 0u;
}

void EnterSystemCallException(PPCState& state,
                              std::uint32_t instruction_address) noexcept
{
    if (instruction_address > std::numeric_limits<std::uint32_t>::max() - 4u) {
        state.exception_fault = static_cast<std::uint32_t>(
            PPCExceptionFault::InstructionAddressOverflow);
        return;
    }
    const std::uint32_t old_msr = state.msr;
    state.srr0 = instruction_address + 4u;
    state.srr1 = old_msr;
    state.msr = ExceptionMsr(old_msr);
    state.exception_vector = ExceptionVectorBase(old_msr) | kSystemCallVector;
    state.pc = state.exception_vector;
    state.exception_kind = static_cast<std::uint32_t>(PPCExceptionKind::SystemCall);
    state.exception_pending = 1u;
    state.exception_fault = static_cast<std::uint32_t>(PPCExceptionFault::None);
}

void ExecuteReturnFromInterrupt(PPCState& state,
                                std::uint32_t instruction_address) noexcept
{
    if ((state.msr & kMsrPr) != 0u) {
        // rfi is privileged. A problem-state attempt takes a Program exception;
        // the exception syndrome subfields in SRR1 are left to a later refinement.
        EnterProgramException(state, instruction_address);
        return;
    }
    state.msr = state.srr1;
    state.pc = state.srr0;
    state.exception_pending = 0u;
    state.exception_kind = static_cast<std::uint32_t>(PPCExceptionKind::None);
    state.exception_vector = 0u;
    state.exception_fault = static_cast<std::uint32_t>(PPCExceptionFault::None);
}

bool AcknowledgePendingException(PPCState& state) noexcept
{
    if (state.exception_pending == 0u) return false;
    state.exception_pending = 0u;
    state.exception_fault = static_cast<std::uint32_t>(PPCExceptionFault::None);
    return true;
}

bool CompletePendingSystemCall(PPCState& state,
                               std::uint32_t resume_pc) noexcept
{
    if (state.exception_pending == 0u ||
        state.exception_kind != static_cast<std::uint32_t>(PPCExceptionKind::SystemCall))
        return false;
    if ((resume_pc & 3u) != 0u) return false;
    state.pc = resume_pc;
    state.exception_pending = 0u;
    state.exception_kind = static_cast<std::uint32_t>(PPCExceptionKind::None);
    state.exception_vector = 0u;
    state.exception_fault = static_cast<std::uint32_t>(PPCExceptionFault::None);
    return true;
}

bool BindPPCExceptionCallbacks(PPCState& state, std::string& error) noexcept
{
    error.clear();
    using Callback = void (*)(PPCState*, std::uint32_t);
    constexpr std::uintptr_t kMax = std::numeric_limits<std::uint32_t>::max();
    const auto syscall_address = reinterpret_cast<std::uintptr_t>(
        static_cast<Callback>(&double_rock_ppc_system_call_callback));
    const auto rfi_address = reinterpret_cast<std::uintptr_t>(
        static_cast<Callback>(&double_rock_ppc_rfi_callback));
    const auto program_address = reinterpret_cast<std::uintptr_t>(
        static_cast<Callback>(&double_rock_ppc_program_exception_callback));
    if (sizeof(void*) != sizeof(std::uint32_t) ||
        sizeof(Callback) != sizeof(std::uint32_t) ||
        syscall_address > kMax || rfi_address > kMax || program_address > kMax) {
        error = "PowerPC exception callbacks require a 32-bit New 3DS process; refusing pointer truncation";
        return false;
    }
    state.system_call_callback = static_cast<std::uint32_t>(syscall_address);
    state.return_from_interrupt_callback = static_cast<std::uint32_t>(rfi_address);
    state.program_exception_callback = static_cast<std::uint32_t>(program_address);
    state.exception_fault = static_cast<std::uint32_t>(PPCExceptionFault::None);
    return true;
}

} // namespace double_rock::ppc
