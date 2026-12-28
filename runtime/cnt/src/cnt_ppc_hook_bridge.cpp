#include "double_rock/cnt_ppc_hook_bridge.hpp"

namespace double_rock {
namespace cnt {

const CntEntryTable kMm9CntEntries = {{
    Mm9CntEntry::Init, Mm9CntEntry::InitHandle, Mm9CntEntry::CloseHandle,
    Mm9CntEntry::OpenDir, Mm9CntEntry::ReadDir, Mm9CntEntry::CloseDir,
    Mm9CntEntry::Open, Mm9CntEntry::Read, Mm9CntEntry::GetLength,
    Mm9CntEntry::Close, Mm9CntEntry::InitHandleTitle}};
const CntEntryTable kMm10CntEntries = {{
    0x801D75D0u, 0x801D7F00u, 0x801D7F10u, 0x801D8470u, 0x801D8500u, 0x801D8550u,
    0x801D7F80u, 0x801D82C0u, 0x801D83E0u, 0x801D8410u, 0x801D7760u}};

CntPpcHookBridge::CntPpcHookBridge(GuestCntApi& api) noexcept
    : api_(api), hooks_(nullptr), registered_count_(0u), guest_call_count_(0u) {
    const GuestCntCall calls[11] = {
        GuestCntCall::Init,
        GuestCntCall::InitHandle,
        GuestCntCall::CloseHandle,
        GuestCntCall::OpenDir,
        GuestCntCall::ReadDir,
        GuestCntCall::CloseDir,
        GuestCntCall::Open,
        GuestCntCall::ReadSequential,
        GuestCntCall::GetLength,
        GuestCntCall::Close,
        GuestCntCall::InitHandleTitle
    };
    for (std::size_t i = 0; i < 11u; ++i) {
        bindings_[i].owner = this;
        bindings_[i].call = calls[i];
        addresses_[i] = 0u;
    }
}

CntPpcHookBridge::~CntPpcHookBridge() {
    Unregister();
}

bool CntPpcHookBridge::Register(ppc::GuestFunctionHookTable& hooks,
                                const CntEntryTable& entries,
                                std::string& error) {
    if (hooks_ != nullptr) {
        error = "CNT hooks are already registered";
        return false;
    }
    for (std::size_t i = 0; i < 11u; ++i) {
        addresses_[i] = entries.entry[i];
        if (!hooks.Register(addresses_[i], &CntPpcHookBridge::Dispatch,
                            &bindings_[i], error)) {
            for (std::size_t j = 0; j < registered_count_; ++j)
                hooks.Unregister(addresses_[j]);
            registered_count_ = 0u;
            return false;
        }
        ++registered_count_;
    }
    hooks_ = &hooks;
    error.clear();
    return true;
}

void CntPpcHookBridge::Unregister() noexcept {
    if (hooks_ != nullptr) {
        for (std::size_t i = 0; i < registered_count_; ++i)
            hooks_->Unregister(addresses_[i]);
    }
    hooks_ = nullptr;
    registered_count_ = 0u;
}

bool CntPpcHookBridge::Dispatch(ppc::PPCState& state, void* context,
                                std::string& error) {
    Binding* binding = static_cast<Binding*>(context);
    if (binding == nullptr || binding->owner == nullptr) {
        error = "CNT PPC hook binding is unavailable";
        return false;
    }
    ++binding->owner->guest_call_count_;
    if (state.lr == 0u || (state.lr & 3u) != 0u) {
        error = "CNT PPC hook received a null or unaligned guest link register";
        return false;
    }

    std::string guest_error;
    if (!binding->owner->api_.dispatch(binding->call, state.gpr, guest_error)) {
        error = guest_error.empty() ? "CNT guest API dispatch rejected the call" : guest_error;
        return false;
    }

    // Guest-visible CNT failures are returned in r3 and must resume guest code;
    // retain the diagnostic for host logging without turning them into a PPC
    // dispatcher failure.
    binding->owner->last_guest_error_ = guest_error;
    state.pc = state.lr;
    error.clear();
    return true;
}

} // namespace cnt
} // namespace double_rock
