#include "double_rock/translated_blocks.hpp"
#include "double_rock/exception_runtime.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <limits>
#include <sstream>

namespace double_rock::ppc {
namespace {
constexpr std::uint64_t kGuestAddressLimit = std::uint64_t{1} << 32;

bool IsAligned4(const void* pointer) noexcept {
    return (reinterpret_cast<std::uintptr_t>(pointer) & 3u) == 0u;
}

bool RangesOverlap(std::uint32_t a_start, std::uint64_t a_end,
                   std::uint32_t b_start, std::uint64_t b_end) noexcept {
    return static_cast<std::uint64_t>(a_start) < b_end &&
           static_cast<std::uint64_t>(b_start) < a_end;
}

std::string AddressText(std::uint32_t address) {
    std::ostringstream stream;
    stream << "0x" << std::hex << std::uppercase << address;
    return stream.str();
}
} // namespace

TranslatedBlockTable::TranslatedBlockTable(std::uint8_t* executable_storage,
                                           std::uint32_t executable_base,
                                           std::size_t capacity) noexcept
    : storage_(executable_storage), writable_storage_(executable_storage),
      executable_base_(executable_base), capacity_(capacity) {}

TranslatedBlockTable::TranslatedBlockTable(
    const std::uint8_t* executable_storage, std::uint32_t executable_base,
    std::size_t capacity, PrecompiledStorageTag) noexcept
    : storage_(executable_storage), executable_base_(executable_base),
      capacity_(capacity) {}

bool TranslatedBlockTable::AddCompiledBlock(
    std::uint32_t guest_start, std::uint64_t guest_end,
    const std::vector<std::uint8_t>& arm_code, std::string& error) {
    if (finalized_) {
        error = "cannot add a translated block after finalization";
        return false;
    }
    if (storage_ == nullptr || writable_storage_ == nullptr || capacity_ == 0u) {
        error = "writable executable storage is null or has zero capacity";
        return false;
    }
    if (!IsAligned4(storage_) || (executable_base_ & 3u) != 0u) {
        error = "executable storage and target base must be 4-byte aligned";
        return false;
    }
    if (static_cast<std::uint64_t>(executable_base_) + capacity_ > kGuestAddressLimit) {
        error = "executable arena exceeds the 32-bit target address space";
        return false;
    }
    if ((guest_start & 3u) != 0u || guest_end > kGuestAddressLimit ||
        guest_end <= guest_start || ((guest_end - guest_start) & 3u) != 0u) {
        error = "guest block range must be aligned, nonempty, and inside 32-bit memory";
        return false;
    }
    if (arm_code.empty() || (arm_code.size() & 3u) != 0u ||
        arm_code.size() > std::numeric_limits<std::uint32_t>::max()) {
        error = "generated ARM code must be nonempty and a whole number of instructions";
        return false;
    }
    for (const TranslatedBlock& block : blocks_) {
        if (RangesOverlap(guest_start, guest_end, block.guest_start, block.guest_end)) {
            error = "guest block overlaps an existing translated block at " +
                    AddressText(block.guest_start);
            return false;
        }
    }
    const std::size_t aligned_offset = (used_bytes_ + 3u) & ~std::size_t{3u};
    if (aligned_offset > capacity_ || arm_code.size() > capacity_ - aligned_offset) {
        error = "translated ARM code does not fit in the executable arena";
        return false;
    }
    const std::uint64_t target_end = static_cast<std::uint64_t>(executable_base_) +
                                    aligned_offset + arm_code.size();
    if (target_end > kGuestAddressLimit) {
        error = "translated ARM block address overflows the target address space";
        return false;
    }

    // All validation precedes the copy and metadata insertion.
    if (aligned_offset > used_bytes_)
        std::memset(writable_storage_ + used_bytes_, 0, aligned_offset - used_bytes_);
    std::memcpy(writable_storage_ + aligned_offset, arm_code.data(), arm_code.size());
    TranslatedBlock block{};
    block.guest_start = guest_start;
    block.guest_end = guest_end;
    block.code_offset = static_cast<std::uint32_t>(aligned_offset);
    block.code_size = static_cast<std::uint32_t>(arm_code.size());
    blocks_.push_back(block);
    if (block.guest_end > max_guest_end_) max_guest_end_ = block.guest_end;
    used_bytes_ = aligned_offset + arm_code.size();
    error.clear();
    return true;
}

bool TranslatedBlockTable::AddPrecompiledBlock(
    const PrecompiledBlockDescriptor& descriptor, std::string& error) {
    if (finalized_) {
        error = "cannot add a precompiled block after finalization";
        return false;
    }
    if (storage_ == nullptr || capacity_ == 0u) {
        error = "precompiled executable storage is null or has zero capacity";
        return false;
    }
    if (!IsAligned4(storage_) || (executable_base_ & 3u) != 0u) {
        error = "precompiled executable storage and target base must be 4-byte aligned";
        return false;
    }
    if (static_cast<std::uint64_t>(executable_base_) + capacity_ > kGuestAddressLimit) {
        error = "precompiled executable section exceeds the 32-bit target address space";
        return false;
    }
    if ((descriptor.guest_start & 3u) != 0u ||
        descriptor.guest_end > kGuestAddressLimit ||
        descriptor.guest_end <= descriptor.guest_start ||
        ((descriptor.guest_end - descriptor.guest_start) & 3u) != 0u) {
        error = "precompiled guest block range is invalid or unaligned";
        return false;
    }
    if ((descriptor.code_offset & 3u) != 0u || descriptor.code_size == 0u ||
        (descriptor.code_size & 3u) != 0u) {
        error = "precompiled code range must be nonempty and 4-byte aligned";
        return false;
    }
    const std::uint64_t code_end =
        static_cast<std::uint64_t>(descriptor.code_offset) + descriptor.code_size;
    if (code_end > capacity_ ||
        static_cast<std::uint64_t>(executable_base_) + code_end > kGuestAddressLimit) {
        error = "precompiled code range exceeds the linked executable section";
        return false;
    }
    // Code past every registered byte cannot overlap: AOT metadata arrives in that order.
    // Its guest addresses need not rise (the blocks used most come first), so in a large
    // table Finalize compares them, once they are sorted; this stays linear.
    constexpr std::size_t kSmallTable = 1024u;
    const bool appends = descriptor.code_offset >= used_bytes_ &&
                         (descriptor.guest_start >= max_guest_end_ || blocks_.size() >= kSmallTable);
    for (const TranslatedBlock& block : blocks_) {
        if (appends) break;
        if (RangesOverlap(descriptor.guest_start, descriptor.guest_end,
                          block.guest_start, block.guest_end)) {
            error = "precompiled guest block overlaps an existing block at " +
                    AddressText(block.guest_start);
            return false;
        }
        const std::uint64_t existing_end =
            static_cast<std::uint64_t>(block.code_offset) + block.code_size;
        if (static_cast<std::uint64_t>(descriptor.code_offset) < existing_end &&
            static_cast<std::uint64_t>(block.code_offset) < code_end) {
            error = "precompiled code ranges overlap";
            return false;
        }
    }
    TranslatedBlock block{};
    block.guest_start = descriptor.guest_start;
    block.guest_end = descriptor.guest_end;
    block.code_offset = descriptor.code_offset;
    block.code_size = descriptor.code_size;
    blocks_.push_back(block);
    if (block.guest_end > max_guest_end_) max_guest_end_ = block.guest_end;
    if (code_end > used_bytes_)
        used_bytes_ = static_cast<std::size_t>(code_end);
    error.clear();
    return true;
}

bool TranslatedBlockTable::CompileAndAddBlock(
    const std::vector<IRInstruction>& ir, std::string& error) {
    if (ir.empty()) {
        error = "cannot add an empty PPC IR block";
        return false;
    }
    const ARMv6KCodegenResult compiled = CompileBasicBlock(ir);
    if (!compiled.success) {
        error = "PPC block compilation failed: " + compiled.error;
        return false;
    }
    const std::uint64_t guest_end =
        static_cast<std::uint64_t>(ir.back().guest_address) + 4u;
    return AddCompiledBlock(ir.front().guest_address, guest_end,
                            compiled.little_endian_bytes, error);
}

bool TranslatedBlockTable::Finalize(InstructionCacheSync sync, void* context,
                                    std::string& error) {
    if (finalized_) {
        error.clear();
        return true;
    }
    if (storage_ == nullptr || blocks_.empty() || used_bytes_ == 0u) {
        error = "cannot finalize an empty translated block table";
        return false;
    }
#if defined(__arm__) || defined(__aarch64__)
    if (reinterpret_cast<std::uintptr_t>(storage_) != executable_base_) {
        error = "target executable base does not match the mapped storage address";
        return false;
    }
#endif
    std::sort(blocks_.begin(), blocks_.end(),
              [](const TranslatedBlock& left, const TranslatedBlock& right) {
                  return left.guest_start < right.guest_start;
              });
    for (std::size_t i = 1u; i < blocks_.size(); ++i)
        if (blocks_[i - 1u].guest_end > blocks_[i].guest_start) {
            error = "translated guest blocks overlap at " + AddressText(blocks_[i].guest_start);
            return false;
        }
#if defined(__GNUC__) || defined(__clang__)
    // Compiler-provided instruction-cache synchronization. A target runtime
    // may additionally supply a platform callback for D-cache maintenance.
    // This also covers prelinked read-only code: it synchronizes instruction
    // visibility but does not write to the executable section.
    __builtin___clear_cache(const_cast<char*>(reinterpret_cast<const char*>(storage_)),
                            const_cast<char*>(reinterpret_cast<const char*>(storage_ + used_bytes_)));
#endif
    if (sync != nullptr && !sync(const_cast<std::uint8_t*>(storage_), used_bytes_, context, error)) {
        if (error.empty()) error = "platform instruction-cache synchronization failed";
        return false;
    }
    finalized_ = true;
    error.clear();
    return true;
}

ResolveStatus TranslatedBlockTable::Resolve(std::uint32_t guest_pc,
                                            ResolvedBlock& result,
                                            std::string& error) const {
    result = {};
    if (!finalized_) {
        error = "translated block table is not finalized";
        return ResolveStatus::NotFinalized;
    }
    if ((guest_pc & 3u) != 0u) {
        error = "guest PC is not 4-byte aligned";
        return ResolveStatus::InvalidGuestAddress;
    }

    const auto resolve_exact = [&](std::uint32_t lookup_pc,
                                   ResolvedBlock& resolved,
                                   std::string& lookup_error) -> ResolveStatus {
        const auto it = std::lower_bound(
            blocks_.begin(), blocks_.end(), lookup_pc,
            [](const TranslatedBlock& block, std::uint32_t address) {
                return block.guest_start < address;
            });
        if (it != blocks_.end() && it->guest_start == lookup_pc) {
            const std::uint64_t code_address =
                static_cast<std::uint64_t>(executable_base_) + it->code_offset;
            if (code_address > std::numeric_limits<std::uint32_t>::max()) {
                lookup_error = "resolved code address overflows 32-bit target address space";
                return ResolveStatus::NotTranslated;
            }
            resolved.guest_start = it->guest_start;
            resolved.guest_end = it->guest_end;
            resolved.code_offset = it->code_offset;
            resolved.code_size = it->code_size;
            resolved.code_address = static_cast<std::uint32_t>(code_address);
            lookup_error.clear();
            return ResolveStatus::Resolved;
        }
        if (it != blocks_.begin()) {
            const TranslatedBlock& previous = *std::prev(it);
            if (static_cast<std::uint64_t>(lookup_pc) < previous.guest_end) {
                lookup_error = "guest PC points inside a translated block, not at its entry";
                return ResolveStatus::NotBlockEntry;
            }
        }
        lookup_error = "no translated block begins at guest PC " + AddressText(lookup_pc);
        return ResolveStatus::NotTranslated;
    };

    ResolveStatus status = resolve_exact(guest_pc, result, error);
    if (status != ResolveStatus::NotTranslated)
        return status;

    // PATCH45: Wii MEM1 physical-to-cached code alias
    // Wii MEM1 is addressable at physical 0x00000000..0x017FFFFF and through
    // the cached DOL alias 0x80000000..0x817FFFFF. MM9's rfi helper clears
    // MSR[IR]/MSR[DR] and resumes at physical 0x000F59C4 while AOT code uses
    // the cached entry 0x800F59C4.
    constexpr std::uint32_t kWiiMem1PhysicalSize = 0x01800000u;
    constexpr std::uint32_t kWiiMem1CachedBase = 0x80000000u;
    if (guest_pc < kWiiMem1PhysicalSize) {
        ResolvedBlock alias_result{};
        std::string alias_error;
        const std::uint32_t cached_alias = kWiiMem1CachedBase | guest_pc;
        const ResolveStatus alias_status =
            resolve_exact(cached_alias, alias_result, alias_error);
        if (alias_status != ResolveStatus::NotTranslated) {
            result = alias_result;
            error = alias_error;
            return alias_status;
        }
    }
    return status;
}

#if defined(__arm__) && UINTPTR_MAX == UINT32_MAX
// The register use of linked blocks: r4 = PPCState*, r9 = MEM1, r11 = budget.
// Their shared epilogue undoes the push.
extern "C" __attribute__((naked, noinline, target("arm")))
void DrEnterLinkedBlock(PPCState*, std::uint32_t) {
    __asm__("push {r3-r11, lr}\n"
            "mov r4, r0\n"
            "ldr r11, [r0, %0]\n"
            "ldr r9, [r0, %1]\n"
            "bx r1\n"
            :: "i"(offsetof(PPCState, link_budget)), "i"(offsetof(PPCState, mem1)));
}

void TranslatedBlockTable::RunBlock(std::uint32_t code_address, PPCState& state) const noexcept {
    if (linked_) DrEnterLinkedBlock(&state, code_address);
    else reinterpret_cast<void (*)(PPCState*)>(static_cast<std::uintptr_t>(code_address))(&state);
}
#endif

DispatchStatus DispatchOneBlock(PPCState& state,
                                const TranslatedBlockTable& table,
                                std::string& error,
                                const GuestFunctionHookTable* hooks) {
    if (state.memory_fault != 0u) {
        error = "cannot dispatch while PPCState has an active memory fault";
        return DispatchStatus::ExistingMemoryFault;
    }
    // Function hooks run before translated-block lookup. This lets the runtime
    // replace verified guest library entry points without compiling or
    // executing their original PPC bodies. Unmatched PCs follow normal block
    // resolution and execution.
    if (hooks != nullptr) {
        const GuestFunctionHookStatus hook_status = hooks->Dispatch(state, error);
        if (hook_status == GuestFunctionHookStatus::Executed)
            return DispatchStatus::GuestHookExecuted;
        if (hook_status == GuestFunctionHookStatus::Failed)
            return DispatchStatus::GuestHookFailed;
    }
    // Entries are added only after a successful Resolve of a finalized table.
    std::uint32_t code_address = table.CachedCodeAddress(state.pc);
    if (code_address == 0u) {
    ResolvedBlock block{};
    const ResolveStatus resolved = table.Resolve(state.pc, block, error);
    switch (resolved) {
    case ResolveStatus::NotFinalized: return DispatchStatus::NotFinalized;
    case ResolveStatus::InvalidGuestAddress: return DispatchStatus::InvalidGuestAddress;
    case ResolveStatus::NotTranslated: return DispatchStatus::NotTranslated;
    case ResolveStatus::NotBlockEntry: return DispatchStatus::NotBlockEntry;
    case ResolveStatus::Resolved: break;
    }
    // PATCH45: canonicalize resolved MEM1 PC
    if (state.pc != block.guest_start)
        state.pc = block.guest_start;
    code_address = block.code_address;
    table.CacheCodeAddress(block.guest_start, code_address);
    }
#if defined(__arm__) && UINTPTR_MAX == UINT32_MAX
    table.RunBlock(code_address, state);
    if (state.exception_fault == static_cast<std::uint32_t>(PPCExceptionFault::CallbackUnavailable)) {
        error = "translated exception instruction could not run: PPC exception callback is unavailable";
        return DispatchStatus::ExceptionCallbackUnavailable;
    }
    if (state.exception_fault != 0u) {
        error = "PPC exception runtime reported a fault while processing the translated instruction";
        return DispatchStatus::ExceptionFault;
    }
    if (state.exception_pending != 0u) {
        error = "guest exception is pending for the host/HLE exception handler";
        return DispatchStatus::ExceptionPending;
    }
    error.clear();
    return DispatchStatus::Executed;
#else
    error = "translated ARM code execution requires a 32-bit ARM target runtime";
    return DispatchStatus::UnsupportedHostArchitecture;
#endif
}

const char* ResolveStatusName(ResolveStatus status) noexcept {
    switch (status) {
    case ResolveStatus::Resolved: return "Resolved";
    case ResolveStatus::NotFinalized: return "NotFinalized";
    case ResolveStatus::InvalidGuestAddress: return "InvalidGuestAddress";
    case ResolveStatus::NotTranslated: return "NotTranslated";
    case ResolveStatus::NotBlockEntry: return "NotBlockEntry";
    }
    return "Unknown";
}

const char* DispatchStatusName(DispatchStatus status) noexcept {
    switch (status) {
    case DispatchStatus::Executed: return "Executed";
    case DispatchStatus::NotFinalized: return "NotFinalized";
    case DispatchStatus::InvalidGuestAddress: return "InvalidGuestAddress";
    case DispatchStatus::NotTranslated: return "NotTranslated";
    case DispatchStatus::NotBlockEntry: return "NotBlockEntry";
    case DispatchStatus::ExistingMemoryFault: return "ExistingMemoryFault";
    case DispatchStatus::ExceptionPending: return "ExceptionPending";
    case DispatchStatus::ExceptionCallbackUnavailable: return "ExceptionCallbackUnavailable";
    case DispatchStatus::ExceptionFault: return "ExceptionFault";
    case DispatchStatus::UnsupportedHostArchitecture: return "UnsupportedHostArchitecture";
    case DispatchStatus::GuestHookExecuted: return "GuestHookExecuted";
    case DispatchStatus::GuestHookFailed: return "GuestHookFailed";
    }
    return "Unknown";
}

} // namespace double_rock::ppc
