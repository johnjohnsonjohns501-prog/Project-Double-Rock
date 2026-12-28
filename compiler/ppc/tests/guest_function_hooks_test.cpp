#include "double_rock/guest_function_hooks.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

using namespace double_rock::ppc;
namespace {
int failures = 0;
void Check(bool ok, const char* label) {
    if (!ok) { ++failures; std::cerr << "[FAIL] " << label << '\n'; }
    else std::cout << "[PASS] " << label << '\n';
}
struct Context { unsigned calls; std::uint32_t result; };
bool ReturnFromGuestFunction(PPCState& state, void* opaque, std::string&) {
    Context* context = static_cast<Context*>(opaque);
    if (context == nullptr) return false;
    ++context->calls;
    state.gpr[3] = context->result;
    state.pc = state.lr;
    return true;
}
bool FailGuestFunction(PPCState&, void*, std::string& error) {
    error = "test hook failure";
    return false;
}
bool FailWithoutMessage(PPCState&, void*, std::string&) { return false; }
bool DoesNotResume(PPCState&, void*, std::string&) { return true; }
bool ResumesUnaligned(PPCState& state, void*, std::string&) {
    state.pc = 0x80005002u;
    return true;
}
}

int main() {
    GuestFunctionHookTable hooks;
    std::string error;
    Context context{0u, 0x12345678u};

    Check(!hooks.Register(0u, ReturnFromGuestFunction, &context, error),
          "rejects a null guest entry address");
    Check(!hooks.Register(0x80001002u, ReturnFromGuestFunction, &context, error),
          "rejects an unaligned guest entry address");
    Check(!hooks.Register(0x80001000u, nullptr, &context, error),
          "rejects a null callback");
    Check(hooks.Register(0x80001000u, ReturnFromGuestFunction, &context, error),
          "registers a verified guest function entry");
    Check(hooks.Contains(0x80001000u) && hooks.Size() == 1u,
          "registered entry is discoverable");
    Check(!hooks.Register(0x80001000u, ReturnFromGuestFunction, &context, error),
          "rejects duplicate hook registration without replacing the callback");

    PPCState state{};
    state.pc = 0x80001004u;
    Check(hooks.Dispatch(state, error) == GuestFunctionHookStatus::NoHook && error.empty(),
          "does not intercept a nonmatching guest PC");
    state.pc = 0x80001000u;
    state.lr = 0x80002000u;
    Check(hooks.Dispatch(state, error) == GuestFunctionHookStatus::Executed,
          "executes a matching guest function callback");
    Check(context.calls == 1u && state.gpr[3] == 0x12345678u &&
          state.pc == 0x80002000u,
          "callback can return a guest result and resume at LR");

    Check(hooks.Register(0x80003000u, FailGuestFunction, nullptr, error),
          "registers a failing guest hook for error-path coverage");
    state.pc = 0x80003000u;
    Check(hooks.Dispatch(state, error) == GuestFunctionHookStatus::Failed &&
          error == "test hook failure",
          "propagates a hook-specific failure message");
    Check(hooks.Register(0x80004000u, FailWithoutMessage, nullptr, error),
          "registers a hook with an empty failure message");
    state.pc = 0x80004000u;
    Check(hooks.Dispatch(state, error) == GuestFunctionHookStatus::Failed && !error.empty(),
          "supplies a diagnostic when a failed hook has no message");
    Check(hooks.Register(0x80005000u, DoesNotResume, nullptr, error),
          "registers a hook that fails to update the guest PC");
    state.pc = 0x80005000u;
    Check(hooks.Dispatch(state, error) == GuestFunctionHookStatus::Failed &&
          error.find("new aligned guest PC") != std::string::npos,
          "rejects a hook that leaves the guest PC unchanged");
    Check(hooks.Register(0x80006000u, ResumesUnaligned, nullptr, error),
          "registers a hook with an invalid resume address");
    state.pc = 0x80006000u;
    Check(hooks.Dispatch(state, error) == GuestFunctionHookStatus::Failed &&
          error.find("new aligned guest PC") != std::string::npos,
          "rejects an unaligned guest resume address");

    Check(hooks.Unregister(0x80003000u) && !hooks.Contains(0x80003000u),
          "unregisters a guest function hook");
    Check(!hooks.Unregister(0x80003000u),
          "reports when an unknown hook is unregistered");
    Check(std::string(GuestFunctionHookStatusName(GuestFunctionHookStatus::Executed)) == "Executed",
          "exposes stable hook status names");

    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return EXIT_FAILURE;
    }
    std::cout << "Guest function hook tests passed\n";
    return EXIT_SUCCESS;
}
