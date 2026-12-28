#ifndef DOUBLE_ROCK_CNT_PPC_HOOK_BRIDGE_HPP
#define DOUBLE_ROCK_CNT_PPC_HOOK_BRIDGE_HPP

#include "double_rock/cnt_guest_api.hpp"
#include "double_rock/guest_function_hooks.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace double_rock {
namespace cnt {

// Function-entry addresses verified against the MM9 WR9E DOL and its
// matching decomp function map. These are title-specific and must not be
// reused for MM10 without an independent binary audit.
namespace Mm9CntEntry {
static const std::uint32_t Init = 0x801E1EB0u;
static const std::uint32_t InitHandle = 0x801E263Cu;
static const std::uint32_t CloseHandle = 0x801E2648u;
static const std::uint32_t OpenDir = 0x801E2958u;
static const std::uint32_t ReadDir = 0x801E29ECu;
static const std::uint32_t CloseDir = 0x801E2A38u;
static const std::uint32_t Open = 0x801E26B4u;
static const std::uint32_t Read = 0x801E27ACu;
static const std::uint32_t GetLength = 0x801E28C4u;
static const std::uint32_t Close = 0x801E28F8u;
static const std::uint32_t InitHandleTitle = 0x801E201Cu;
} // namespace Mm9CntEntry

// In the order Init, InitHandle, CloseHandle, OpenDir, ReadDir, CloseDir, Open,
// Read, GetLength, Close, InitHandleTitle.
struct CntEntryTable { std::uint32_t entry[11]; };
extern const CntEntryTable kMm9CntEntries;
// DR-152: audited against MM10's own DOL: the same library, each function
// matched instruction by instruction and through its callers.
extern const CntEntryTable kMm10CntEntries;

// Registers the MM9 CNT functions as PPC HLE hooks. The GuestCntApi and hook
// table must outlive this bridge and all dispatches using the registrations.
class CntPpcHookBridge {
public:
    explicit CntPpcHookBridge(GuestCntApi& api) noexcept;
    ~CntPpcHookBridge();

    CntPpcHookBridge(const CntPpcHookBridge&) = delete;
    CntPpcHookBridge& operator=(const CntPpcHookBridge&) = delete;

    bool RegisterMm9(ppc::GuestFunctionHookTable& hooks, std::string& error) {
        return Register(hooks, kMm9CntEntries, error);
    }
    bool Register(ppc::GuestFunctionHookTable& hooks, const CntEntryTable& entries,
                  std::string& error);
    void Unregister() noexcept;

    bool registered() const noexcept { return hooks_ != nullptr; }
    std::size_t registered_count() const noexcept { return registered_count_; }
    std::uint64_t guest_call_count() const noexcept { return guest_call_count_; }
    const std::string& last_guest_error() const noexcept { return last_guest_error_; }

private:
    struct Binding {
        CntPpcHookBridge* owner;
        GuestCntCall call;
    };

    static bool Dispatch(ppc::PPCState& state, void* context, std::string& error);

    GuestCntApi& api_;
    ppc::GuestFunctionHookTable* hooks_;
    Binding bindings_[11];
    std::uint32_t addresses_[11];
    std::size_t registered_count_;
    std::uint64_t guest_call_count_;
    std::string last_guest_error_;
};

} // namespace cnt
} // namespace double_rock

#endif
