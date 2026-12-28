#pragma once

#include "double_rock/dol_image.hpp"

#include <cstddef>
#include "double_rock/armv6k_codegen.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace double_rock::ppc {

struct RecompileOptions {
    // Version 2.0: short blocks that jump to each other (CompileLinkedBlock).
    // Blocks at no_link_entries are always reached through the dispatcher:
    // every address the runtime hooks or watches must be listed.
    bool linked_blocks = false;
    std::vector<std::uint32_t> no_link_entries;
    // Blocks that run in every picture, in the order they are to lie in memory, before all
    // others: they came to a few hundred kilobytes, spread over twenty megabytes.
    std::vector<std::uint32_t> first_blocks;
    std::size_t max_instructions{600000};
    std::size_t max_functions{16384};
    std::size_t max_indirect_targets{8192};
    std::size_t max_function_pointer_seeds{8192};
    // Recover code addresses formed by lis+addi/ori in reachable instructions.
    bool seed_code_pointers{true};
    // Scan data-section words for function pointers (potentially very large).
    bool seed_data_pointers{false};
    // Seed only executable function pointers found in repeated three-word data
    // records. This recovers compact callback/vtable records without the much
    // broader data-section scan above.
    bool seed_repeated_data_tables{true};
// PATCH45: explicit executable entries (including rfi-resume targets)
    std::vector<std::uint32_t> seed_entries;
    // Scan only these file-backed data sections for isolated code pointers.
    // This is narrower than seed_data_pointers, which scans every data section.
    std::vector<std::uint32_t> seed_data_section_bases{};
};

constexpr std::uint32_t kRareCodeGuestStart = 0xFFFFFF00u;

struct UnsupportedInstructionInfo {
    std::uint32_t guest_address{};
    std::uint32_t instruction_word{};
    bool word_available{};
};

struct RecompiledBlock {
    std::vector<BlockLink> links;
    std::vector<SharedReference> shared;
    std::vector<SplitBranch> split_branches;
    std::uint32_t hot_words{};
    std::uint32_t placed_next{}; // the block behind this one, or 1
    std::uint32_t guest_start{};
    std::uint64_t guest_end{};
    std::size_t instruction_count{};
    std::vector<std::uint8_t> arm_code;
    std::vector<std::uint32_t> unsupported_addresses;
    std::vector<UnsupportedInstructionInfo> unsupported_instructions;
    std::string error;
    bool compiled{};
};

struct RecompileResult {
    std::size_t links_made = 0;
    // Linked images: r2 and r13 of the game (0: not found), and the size of
    // the code that normally runs. The rest is the last entry of `blocks`,
    // kRareCodeGuestStart, which is not a block of the game.
    std::uint32_t small_data_r2{}, small_data_r13{};
    std::size_t common_code_bytes{};
    dol::Image image;
    std::uint32_t entry_point{};
    std::size_t functions_analyzed{};
    std::size_t instructions_discovered{};
    std::size_t blocks_discovered{};
    std::size_t blocks_compiled{};
    std::size_t blocks_failed{};
    std::size_t indirect_branches{};
    std::size_t resolved_jump_tables{};
    std::size_t indirect_targets_discovered{};
    std::size_t function_pointer_seeds_discovered{};
    std::size_t function_pointer_seeds_rejected{};
    std::size_t unresolved_direct_calls{};
    bool hit_instruction_limit{};
    bool hit_function_limit{};
    bool hit_indirect_target_limit{};
    bool hit_function_pointer_seed_limit{};
    std::vector<std::uint32_t> unrecognized_addresses;
    std::vector<RecompiledBlock> blocks;
};

// Analyzes the DOL entry point and recursively discovered direct call targets,
// then lifts and compiles every collected basic block supported by the current
// PPC IR and ARMv6K backend. Unsupported blocks remain in the report.
bool RecompileDol(const std::uint8_t* bytes, std::size_t size,
                  const RecompileOptions& options,
                  RecompileResult& result, std::string& error);

// Writes code.bin (concatenated ARM-state blocks), blocks.tsv, and
// recomp_report.txt. This is compiler output, not a bootable 3DSX.
bool WriteRecompileOutputs(const RecompileResult& result,
                           const std::string& output_directory,
                           std::string& error);

} // namespace double_rock::ppc
