#pragma once

#include <cstddef>
#include <cstdint>

// The translated game code as a file ("game.drcode"). It is made on a PC from
// the user's own game and read from the SD card by the community release, so
// the applications themselves contain nothing taken from a game.
//
// Layout, little endian: header, block table, dispatcher-only entries, code.
namespace double_rock::ppc {

struct GameCodeHeader {
    char magic[8];                 // kGameCodeMagic
    std::uint32_t abi;             // kGameCodeAbi
    std::uint32_t entry_point;
    std::uint64_t dol_fingerprint; // FNV-1a of the DOL the code was made from
    std::uint32_t block_count;
    std::uint32_t no_link_count;
    std::uint32_t code_size;       // a multiple of 4
    std::uint32_t linked;
    std::uint32_t checksum;        // GameCodeChecksum of all bytes after this header
    std::uint32_t reserved;
};
static_assert(sizeof(GameCodeHeader) == 48u, "file layout");

struct GameCodeBlock {
    std::uint32_t guest_start;
    std::uint32_t guest_size;
    std::uint32_t code_size;       // the code of the blocks follows in table order
    std::uint32_t instruction_count;
};
static_assert(sizeof(GameCodeBlock) == 16u, "file layout");

constexpr char kGameCodeMagic[8] = {'D', 'R', 'C', 'O', 'D', 'E', '0', '1'};

// Raise this whenever generated code and runtime stop fitting together: any
// change of PPCState, of the callbacks in it, or of the code generator's
// register use. Old files are then refused instead of crashing.
constexpr std::uint32_t kGameCodeAbi = 2u;

constexpr std::uint32_t kGameCodeChecksumStart = 0x811C9DC5u;

// FNV-1a over 32-bit words; fast enough to check 32 MB on the console.
inline std::uint32_t GameCodeChecksum(const void* data, std::size_t bytes,
                                      std::uint32_t sum) noexcept {
    const std::uint32_t* word = static_cast<const std::uint32_t*>(data);
    for (std::size_t i = bytes / 4u; i != 0u; --i) sum = (sum ^ *word++) * 16777619u;
    return sum;
}

} // namespace double_rock::ppc
