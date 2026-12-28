#pragma once

#include "double_rock/armv6k_codegen.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace double_rock { namespace ppc {

// A guest function hook replaces execution of a known PPC function entry.
// The callback receives the live architectural state and must update state.pc
// exactly as the guest function would before returning to the dispatcher.
// For ordinary PPC EABI calls this is usually state.lr; no return convention is
// imposed here because some hooks may model non-returning guest functions.
using GuestFunctionHookCallback = bool (*)(PPCState& state, void* context,
                                           std::string& error);

enum class GuestFunctionHookStatus : std::uint8_t {
    NoHook,
    Executed,
    Failed
};

class GuestFunctionHookTable {
public:
    bool Register(std::uint32_t guest_entry,
                  GuestFunctionHookCallback callback,
                  void* context,
                  std::string& error);
    // DR-152: this hook may decline a call: it returns false without an error
    // and with state.pc unchanged, and the guest's own code runs instead.
    bool RegisterOptional(std::uint32_t guest_entry,
                          GuestFunctionHookCallback callback,
                          void* context,
                          std::string& error);
    bool Unregister(std::uint32_t guest_entry) noexcept;
    bool Contains(std::uint32_t guest_entry) const noexcept;
    GuestFunctionHookStatus Dispatch(PPCState& state,
                                     std::string& error) const;
    std::size_t Size() const noexcept { return hooks_.size(); }
    std::uint32_t Entry(std::size_t index) const { return hooks_.at(index).guest_entry; }
    // DR-151: false only when no hook can be registered at this PC.
    bool MayHook(std::uint32_t pc) const noexcept { return slots_[Slot(pc)] != 0u; }

private:
    struct Hook {
        std::uint32_t guest_entry;
        GuestFunctionHookCallback callback;
        void* context;
        bool optional;
    };
    std::vector<Hook> hooks_;
    // DR-150: hook index + 1 by PC, so a lookup never walks the whole list.
    // kShared marks a slot that several hooks map to.
    static constexpr std::size_t kSlots = 1024u;
    static constexpr std::uint8_t kShared = 0xFFu;
    static std::size_t Slot(std::uint32_t pc) noexcept { return (pc >> 2) & (kSlots - 1u); }
    void AddSlot(std::size_t index) noexcept;
    std::uint8_t slots_[kSlots]{};
};

const char* GuestFunctionHookStatusName(GuestFunctionHookStatus status) noexcept;

}} // namespace double_rock::ppc
