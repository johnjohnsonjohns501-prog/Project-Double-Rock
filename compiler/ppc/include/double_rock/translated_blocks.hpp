#pragma once

#include "double_rock/armv6k_codegen.hpp"
#include "double_rock/guest_function_hooks.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace double_rock::ppc {

// The caller owns executable_storage. On the New 3DS this must be a writable
// and executable mapping whose target virtual address is executable_base.
// Host tests may use ordinary aligned storage and a synthetic executable_base.
struct TranslatedBlock {
    std::uint32_t guest_start{};
    std::uint64_t guest_end{}; // Exclusive; permits exactly 2^32.
    std::uint32_t code_offset{};
    std::uint32_t code_size{};
};

// Metadata emitted by the host-side AOT packer. code_offset/code_size refer
// to immutable bytes already linked into the target executable text section.
struct PrecompiledBlockDescriptor {
    std::uint32_t guest_start{};
    std::uint64_t guest_end{};
    std::uint32_t code_offset{};
    std::uint32_t code_size{};
    std::uint32_t instruction_count{};
};

struct PrecompiledStorageTag {};

struct ResolvedBlock {
    std::uint32_t guest_start{};
    std::uint64_t guest_end{};
    std::uint32_t code_address{};
    std::uint32_t code_offset{};
    std::uint32_t code_size{};
};

enum class ResolveStatus : std::uint8_t {
    Resolved,
    NotFinalized,
    InvalidGuestAddress,
    NotTranslated,
    NotBlockEntry
};

using InstructionCacheSync = bool (*)(void* executable_storage,
                                      std::size_t used_bytes,
                                      void* context,
                                      std::string& error);

class TranslatedBlockTable {
public:
    // Writable storage is used by host/JIT-style compilation paths only.
    TranslatedBlockTable(std::uint8_t* executable_storage,
                         std::uint32_t executable_base,
                         std::size_t capacity) noexcept;
    // AOT path: storage is immutable executable text already populated by the
    // linker. This constructor never grants write access to those bytes.
    TranslatedBlockTable(const std::uint8_t* executable_storage,
                         std::uint32_t executable_base,
                         std::size_t capacity,
                         PrecompiledStorageTag) noexcept;

    bool AddCompiledBlock(std::uint32_t guest_start,
                          std::uint64_t guest_end,
                          const std::vector<std::uint8_t>& arm_code,
                          std::string& error);

    // Compiles a contiguous PPC IR block and adds its generated ARM bytes.
    // No table bytes or metadata are committed if compilation fails.
    bool CompileAndAddBlock(const std::vector<IRInstruction>& ir,
                            std::string& error);

    // Adds metadata for code already present at code_offset. No bytes are
    // copied or modified; suitable for a read-only executable .text section.
    bool AddPrecompiledBlock(const PrecompiledBlockDescriptor& descriptor,
                             std::string& error);

    // Finalization sorts guest blocks, publishes the written instruction
    // stream, and optionally invokes a platform cache-maintenance callback.
    // On the target, callers should provide the New 3DS cache-sync routine.
    bool Finalize(InstructionCacheSync sync, void* context,
                  std::string& error);

    ResolveStatus Resolve(std::uint32_t guest_pc, ResolvedBlock& result,
                          std::string& error) const;

    // DR-143: direct-mapped cache of exact block entries. Returns 0 on a miss.
    std::uint32_t CachedCodeAddress(std::uint32_t guest_pc) const noexcept {
        const CacheEntry& entry = cache_[(guest_pc >> 2) & (kCacheEntries - 1u)];
        return entry.guest_pc == guest_pc ? entry.code_address : 0u;
    }
    void CacheCodeAddress(std::uint32_t guest_pc,
                          std::uint32_t code_address) const noexcept {
        cache_[(guest_pc >> 2) & (kCacheEntries - 1u)] = {guest_pc, code_address};
    }

    // Whether the code is that of CompileLinkedBlock, which RunBlock enters
    // through the common entry sequence.
    void SetLinked(bool linked) noexcept { linked_ = linked; }
    void RunBlock(std::uint32_t code_address, PPCState& state) const noexcept;

    // Growing step by step left the table up to twice as large as needed.
    void Reserve(std::size_t blocks) { blocks_.reserve(blocks); }
    const std::vector<TranslatedBlock>& Blocks() const noexcept { return blocks_; }
    const std::uint8_t* ExecutableStorage() const noexcept { return storage_; }
    std::uint32_t ExecutableBase() const noexcept { return executable_base_; }
    std::size_t UsedBytes() const noexcept { return used_bytes_; }
    std::size_t Capacity() const noexcept { return capacity_; }
    bool IsFinalized() const noexcept { return finalized_; }

private:
    const std::uint8_t* storage_{};
    std::uint8_t* writable_storage_{};
    std::uint32_t executable_base_{};
    std::size_t capacity_{};
    std::size_t used_bytes_{};
    // Highest guest_end registered; lets in-order registration skip the scan.
    std::uint64_t max_guest_end_{};
    bool finalized_{};
    bool linked_{};
    struct CacheEntry {
        std::uint32_t guest_pc{1u}; // unaligned: never matches a guest PC
        std::uint32_t code_address{};
    };
    static constexpr std::size_t kCacheEntries = 8192u;
    mutable std::array<CacheEntry, kCacheEntries> cache_{};
    std::vector<TranslatedBlock> blocks_;
};

// Resolve state.pc and invoke exactly one translated block. The generated
// block updates state.pc before returning to this dispatcher. This function
// intentionally refuses execution on non-32-bit-ARM hosts; host tests should
// exercise Resolve() without attempting to call synthetic code addresses.
enum class DispatchStatus : std::uint8_t {
    Executed,
    NotFinalized,
    InvalidGuestAddress,
    NotTranslated,
    NotBlockEntry,
    ExistingMemoryFault,
    ExceptionPending,
    ExceptionCallbackUnavailable,
    ExceptionFault,
    UnsupportedHostArchitecture,
    GuestHookExecuted,
    GuestHookFailed
};

DispatchStatus DispatchOneBlock(PPCState& state,
                                const TranslatedBlockTable& table,
                                std::string& error,
                                const GuestFunctionHookTable* hooks = nullptr);

const char* ResolveStatusName(ResolveStatus status) noexcept;
const char* DispatchStatusName(DispatchStatus status) noexcept;

} // namespace double_rock::ppc
