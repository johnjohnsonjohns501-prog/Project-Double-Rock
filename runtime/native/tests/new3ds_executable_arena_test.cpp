#include "double_rock/new3ds_executable_arena.hpp"

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {
int failures = 0;
void Check(bool condition, const char* label) {
    if (!condition) {
        ++failures;
        std::cerr << "[FAIL] " << label << '\n';
    } else {
        std::cout << "[PASS] " << label << '\n';
    }
}
struct QueryFixture {
    std::vector<double_rock::runtime::New3dsMemoryRegion> regions;
};
bool Query(std::uint32_t address,
           double_rock::runtime::New3dsMemoryRegion& out,
           void* context, std::string& error) {
    QueryFixture* fixture = static_cast<QueryFixture*>(context);
    for (const auto& region : fixture->regions) {
        const std::uint64_t end = static_cast<std::uint64_t>(region.base_address) + region.size;
        if (address >= region.base_address && address < end) {
            out = region;
            error.clear();
            return true;
        }
    }
    error = "no mapped region for test address";
    return false;
}
}

int main() {
    using namespace double_rock::runtime;
    std::string error;
    QueryFixture fixture{{{0x10000000u, 0x1000u, 5u}}}; // R|X
    Check(ValidateNew3dsExecutableRange(0x10000020u, 0x200u, Query, &fixture, error),
          "accepts a readable, executable, non-writable linked text range");

    fixture.regions = {{0x10000000u, 0x1000u, 7u}}; // R|W|X
    Check(!ValidateNew3dsExecutableRange(0x10000020u, 0x200u, Query, &fixture, error) &&
          error.find("writable") != std::string::npos,
          "rejects writable-executable mappings");

    fixture.regions = {{0x10000000u, 0x1000u, 3u}}; // R|W
    Check(!ValidateNew3dsExecutableRange(0x10000020u, 0x200u, Query, &fixture, error) &&
          error.find("executable") != std::string::npos,
          "rejects non-executable data memory");

    fixture.regions = {{0x10000000u, 0x100u, 5u},
                       {0x10000100u, 0x100u, 5u}};
    Check(ValidateNew3dsExecutableRange(0x10000000u, 0x200u, Query, &fixture, error),
          "accepts a range spanning adjacent RX text mappings");

    fixture.regions = {{0x10000000u, 0x80u, 5u},
                       {0x10000100u, 0x100u, 5u}};
    Check(!ValidateNew3dsExecutableRange(0x10000000u, 0x200u, Query, &fixture, error),
          "rejects an executable range containing an unmapped gap");

    fixture.regions = {{0x10000000u, 0x1000u, 5u}};
    Check(!ValidateNew3dsExecutableRange(0x10000002u, 0x100u, Query, &fixture, error),
          "rejects an unaligned executable base");
    Check(!ValidateNew3dsExecutableRange(0xFFFFFFFCu, 8u, Query, &fixture, error),
          "rejects a range that wraps the 32-bit address space");
    Check(!ValidateNew3dsExecutableRange(0x10000000u, 8u, nullptr, nullptr, error),
          "rejects missing memory-query callbacks");

    // This API accepts linker-defined symbols only. A 64-bit host pointer
    // cannot represent a New 3DS virtual address and must be rejected before
    // any platform-specific memory operation is attempted.
    alignas(4) std::uint8_t host_code[16]{};
    New3dsExecutableArenaView linked_view{};
    if (sizeof(std::uintptr_t) > sizeof(std::uint32_t)) {
        Check(!OpenNew3dsLinkedExecutableArena(
                  host_code, host_code + sizeof(host_code), linked_view, error) &&
              error.find("32-bit target address space") != std::string::npos,
              "rejects a host pointer that is outside the 3DS address space");
    }
    Check(!OpenNew3dsLinkedExecutableArena(nullptr, nullptr, linked_view, error) &&
          error.find("null begin/end") != std::string::npos,
          "rejects missing linker-defined AOT symbols");

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\\n";
        return 1;
    }
    std::cout << "New 3DS executable arena tests passed\n";
    return 0;
}
