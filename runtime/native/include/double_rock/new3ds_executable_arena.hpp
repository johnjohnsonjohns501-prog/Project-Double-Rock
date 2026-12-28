#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace double_rock {
namespace runtime {

struct New3dsMemoryRegion {
    std::uint32_t base_address{};
    std::uint32_t size{};
    std::uint32_t permissions{}, state{}; // bit 0=read, bit 1=write, bit 2=execute
};

using New3dsMemoryQuery = bool (*)(std::uint32_t address,
                                   New3dsMemoryRegion& region,
                                   void* context,
                                   std::string& error);

struct New3dsExecutableArenaView {
    const std::uint8_t* storage{};
    std::uint32_t target_address{};
    std::size_t capacity{};
};

// Validates a linked code range against memory-query results. Every byte must
// be readable and executable, and no covered region may be writable (W^X).
bool ValidateNew3dsExecutableRange(std::uint32_t target_address, std::size_t size,
                                   New3dsMemoryQuery query, void* context,
                                   std::string& error);

// Opens only the linker-defined AOT symbols emitted into AX input sections
// and linked into the executable .text segment. The loader supplies RX mapping;
// this function performs address/range checks but does not query or change page
// permissions. For dynamically supplied ranges, use the validator above.
bool OpenNew3dsLinkedExecutableArena(const std::uint8_t* begin,
                                     const std::uint8_t* end,
                                     New3dsExecutableArenaView& view,
                                     std::string& error);

// Exposed for tests and for applications that supply their own memory query.
bool QueryNew3dsCurrentProcessMemory(std::uint32_t address,
                                    New3dsMemoryRegion& region,
                                    void* context,
                                    std::string& error);

} // namespace runtime
} // namespace double_rock
