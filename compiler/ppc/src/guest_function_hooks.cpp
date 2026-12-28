#include "double_rock/guest_function_hooks.hpp"

#include <algorithm>
#include <iterator>
#include <sstream>

namespace double_rock { namespace ppc {
namespace {
std::string AddressText(std::uint32_t address) {
    std::ostringstream stream;
    stream << "0x" << std::hex << std::uppercase << address;
    return stream.str();
}
}

bool GuestFunctionHookTable::Register(std::uint32_t guest_entry,
                                      GuestFunctionHookCallback callback,
                                      void* context,
                                      std::string& error) {
    if (guest_entry == 0u || (guest_entry & 3u) != 0u) {
        error = "guest function hook entry must be nonzero and 4-byte aligned";
        return false;
    }
    if (callback == nullptr) {
        error = "guest function hook callback is null";
        return false;
    }
    if (Contains(guest_entry)) {
        error = "guest function hook already exists at " + AddressText(guest_entry);
        return false;
    }
    hooks_.push_back(Hook{guest_entry, callback, context, false});
    AddSlot(hooks_.size() - 1u);
    error.clear();
    return true;
}

bool GuestFunctionHookTable::RegisterOptional(std::uint32_t guest_entry,
                                              GuestFunctionHookCallback callback,
                                              void* context,
                                              std::string& error) {
    if (!Register(guest_entry, callback, context, error)) return false;
    hooks_.back().optional = true;
    return true;
}

void GuestFunctionHookTable::AddSlot(std::size_t index) noexcept {
    std::uint8_t& slot = slots_[Slot(hooks_[index].guest_entry)];
    slot = slot == 0u && index + 1u < kShared
        ? static_cast<std::uint8_t>(index + 1u) : kShared;
}

bool GuestFunctionHookTable::Unregister(std::uint32_t guest_entry) noexcept {
    const auto it = std::find_if(hooks_.begin(), hooks_.end(),
        [guest_entry](const Hook& hook) { return hook.guest_entry == guest_entry; });
    if (it == hooks_.end()) return false;
    hooks_.erase(it);
    std::fill(std::begin(slots_), std::end(slots_), std::uint8_t{0u});
    for (std::size_t i = 0u; i < hooks_.size(); ++i) AddSlot(i);
    return true;
}

bool GuestFunctionHookTable::Contains(std::uint32_t guest_entry) const noexcept {
    return std::find_if(hooks_.begin(), hooks_.end(),
        [guest_entry](const Hook& hook) { return hook.guest_entry == guest_entry; }) != hooks_.end();
}

GuestFunctionHookStatus GuestFunctionHookTable::Dispatch(PPCState& state,
                                                          std::string& error) const {
    const std::uint8_t slot = slots_[Slot(state.pc)];
    if (slot == 0u) {
        error.clear();
        return GuestFunctionHookStatus::NoHook;
    }
    const auto it = slot != kShared ? hooks_.begin() + (slot - 1)
        : std::find_if(hooks_.begin(), hooks_.end(),
              [&state](const Hook& hook) { return hook.guest_entry == state.pc; });
    if (it == hooks_.end() || it->guest_entry != state.pc) {
        error.clear();
        return GuestFunctionHookStatus::NoHook;
    }
    const std::uint32_t entry = state.pc;
    error.clear();
    if (!it->callback(state, it->context, error)) {
        if (it->optional && error.empty() && state.pc == entry)
            return GuestFunctionHookStatus::NoHook;
        if (error.empty())
            error = "guest function hook failed at " + AddressText(entry);
        return GuestFunctionHookStatus::Failed;
    }
    if (state.pc == entry || (state.pc & 3u) != 0u) {
        error = "guest function hook at " + AddressText(entry) +
                " did not provide a new aligned guest PC";
        return GuestFunctionHookStatus::Failed;
    }
    error.clear();
    return GuestFunctionHookStatus::Executed;
}

const char* GuestFunctionHookStatusName(GuestFunctionHookStatus status) noexcept {
    switch (status) {
    case GuestFunctionHookStatus::NoHook: return "NoHook";
    case GuestFunctionHookStatus::Executed: return "Executed";
    case GuestFunctionHookStatus::Failed: return "Failed";
    }
    return "Unknown";
}

}} // namespace double_rock::ppc
