#include "double_rock/new3ds_executable_arena.hpp"

#include <limits>

#if defined(__3DS__)
#include <3ds.h>
#endif

namespace double_rock {
namespace runtime {
namespace {
constexpr std::uint32_t kRead = 1u;
constexpr std::uint32_t kWrite = 2u;
constexpr std::uint32_t kExecute = 4u;
constexpr std::uint64_t kAddressLimit = std::uint64_t{1} << 32;
}

bool ValidateNew3dsExecutableRange(std::uint32_t target_address, std::size_t size,
                                   New3dsMemoryQuery query, void* context,
                                   std::string& error) {
    error.clear();
    if (size == 0u || query == nullptr) {
        error = "executable code range, size, and memory query are required";
        return false;
    }
    if ((target_address & 3u) != 0u) {
        error = "linked executable range must have a 4-byte-aligned target address";
        return false;
    }
    const std::uint64_t end = static_cast<std::uint64_t>(target_address) + size;
    if (end > kAddressLimit || end <= target_address) {
        error = "linked executable range exceeds the 32-bit address space";
        return false;
    }

    std::uint64_t cursor = target_address;
    while (cursor < end) {
        New3dsMemoryRegion region{};
        std::string query_error;
        if (!query(static_cast<std::uint32_t>(cursor), region, context, query_error)) {
            error = query_error.empty()
                ? "New 3DS memory query failed for the linked code range"
                : query_error;
            return false;
        }
        if (region.size == 0u) {
            error = "memory query returned an empty region for the linked code range";
            return false;
        }
        const std::uint64_t region_begin = region.base_address;
        const std::uint64_t region_end = region_begin + region.size;
        if (region_end > kAddressLimit || cursor < region_begin || cursor >= region_end) {
            error = "memory query returned a region that does not contain the requested address";
            return false;
        }
        if ((region.permissions & (kRead | kExecute)) != (kRead | kExecute)) {
            error = "linked executable section is not readable and executable";
            return false;
        }
        if ((region.permissions & kWrite) != 0u) {
            error = "linked executable section is writable; refusing a non-W^X mapping";
            return false;
        }
        cursor = region_end < end ? region_end : end;
    }
    error.clear();
    return true;
}

bool QueryNew3dsCurrentProcessMemory(std::uint32_t address,
                                    New3dsMemoryRegion& region,
                                    void* context,
                                    std::string& error) {
    (void)context;
#if defined(__3DS__)
    MemInfo info{};
    PageInfo page{};
    const Result result = svcQueryMemory(&info, &page, address);
    if (R_FAILED(result)) {
        error = "svcQueryMemory failed while validating the linked AOT text section";
        return false;
    }
    region.base_address = info.base_addr;
    region.size = info.size;
    region.permissions = info.perm;
    region.state = info.state;
    error.clear();
    return true;
#else
    (void)address;
    (void)region;
    error = "current-process memory queries require a New 3DS/libctru build";
    return false;
#endif
}

bool OpenNew3dsLinkedExecutableArena(const std::uint8_t* begin,
                                     const std::uint8_t* end,
                                     New3dsExecutableArenaView& view,
                                     std::string& error) {
    view = {};
    if (begin == nullptr || end == nullptr) {
        error = "linked AOT executable section has null begin/end symbols";
        return false;
    }

    // This API is intentionally limited to linker-defined symbols emitted by
    // app/aot_images.S in input sections marked AX and linked into the 3DS
    // executable .text PT_LOAD segment. The linker/3DS loader establishes the
    // immutable RX mapping. Do not re-query it with svcQueryMemory here: that
    // query is not needed to establish the properties of this static section
    // and was rejecting the linked AOT range on-device. Callers validating a
    // dynamically supplied range must use ValidateNew3dsExecutableRange.
    const std::uintptr_t begin_address = reinterpret_cast<std::uintptr_t>(begin);
    const std::uintptr_t end_address = reinterpret_cast<std::uintptr_t>(end);
    if (end_address <= begin_address) {
        error = "linked AOT executable section has an empty or reversed symbol range";
        return false;
    }
    if (begin_address > std::numeric_limits<std::uint32_t>::max() ||
        end_address > kAddressLimit) {
        error = "linked AOT code section does not fit the 32-bit target address space";
        return false;
    }
    if ((begin_address & 3u) != 0u) {
        error = "linked AOT code section is not 4-byte aligned";
        return false;
    }

    const std::size_t size = static_cast<std::size_t>(end_address - begin_address);
    if (size == 0u) {
        error = "linked AOT executable section has zero size";
        return false;
    }
    view.storage = begin;
    view.target_address = static_cast<std::uint32_t>(begin_address);
    view.capacity = size;
    error.clear();
    return true;
}

} // namespace runtime
} // namespace double_rock
