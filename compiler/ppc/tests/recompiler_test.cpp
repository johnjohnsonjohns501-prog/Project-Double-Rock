#include "double_rock/recompiler.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {
int failures = 0;
void Check(bool ok, const char* label) {
    if (!ok) { ++failures; std::cerr << "FAIL: " << label << '\n'; }
}
void PutBE32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value >> 24);
    bytes[offset + 1] = static_cast<std::uint8_t>(value >> 16);
    bytes[offset + 2] = static_cast<std::uint8_t>(value >> 8);
    bytes[offset + 3] = static_cast<std::uint8_t>(value);
}

std::vector<std::uint8_t> SyntheticDolWithBackwardBranchIntoDecodedBlock() {
    std::vector<std::uint8_t> bytes(0x11c, 0);
    PutBE32(bytes, 0x00, 0x100);       // text file offset
    PutBE32(bytes, 0x48, 0x80004000);  // text load address
    PutBE32(bytes, 0x90, 28);          // seven PPC instructions
    PutBE32(bytes, 0xE0, 0x80004000);  // entry point
    PutBE32(bytes, 0x100, 0x38600001u); // addi r3,0,1
    PutBE32(bytes, 0x104, 0x38800002u); // addi r4,0,2
    PutBE32(bytes, 0x108, 0x38a00003u); // addi r5,0,3
    PutBE32(bytes, 0x10c, 0x38c00004u); // addi r6,0,4
    PutBE32(bytes, 0x110, 0x4180fff4u); // bc back to 0x80004004
    PutBE32(bytes, 0x114, 0x38e00005u); // addi r7,0,5
    PutBE32(bytes, 0x118, 0x4e800020u); // blr
    return bytes;
}
std::vector<std::uint8_t> SyntheticDolWithJumpTable() {
    // One text section at 0x80004000 and a data section at 0x80005000.
    // The entry branches to a classic lis/slwi/addi/lwzx/mtctr/bctr switch
    // dispatcher whose three table entries are otherwise unreachable.
    std::vector<std::uint8_t> bytes(0x20c, 0);
    PutBE32(bytes, 0x00, 0x100);       // text file offset
    PutBE32(bytes, 0x48, 0x80004000);  // text load address
    PutBE32(bytes, 0x90, 0x40);        // 16 PPC instructions
    PutBE32(bytes, 0x1c, 0x200);       // data file offset
    PutBE32(bytes, 0x64, 0x80005000);  // data load address
    PutBE32(bytes, 0xac, 0x0c);        // three 32-bit table entries
    PutBE32(bytes, 0xE0, 0x80004000);  // entry point

    PutBE32(bytes, 0x100, 0x48000010u); // b 0x80004010
    PutBE32(bytes, 0x104, 0x60000000u); // nop (unreachable)
    PutBE32(bytes, 0x108, 0x60000000u); // nop (unreachable)
    PutBE32(bytes, 0x10c, 0x60000000u); // nop (unreachable)
    PutBE32(bytes, 0x110, 0x3c608000u); // lis r3,0x8000
    PutBE32(bytes, 0x114, 0x5400103au); // slwi r0,r0,2
    PutBE32(bytes, 0x118, 0x38635000u); // addi r3,r3,0x5000
    PutBE32(bytes, 0x11c, 0x7c63002eu); // lwzx r3,r3,r0
    PutBE32(bytes, 0x120, 0x7c6903a6u); // mtctr r3
    PutBE32(bytes, 0x124, 0x4e800420u); // bctr
    PutBE32(bytes, 0x128, 0x38800001u); // li r4,1
    PutBE32(bytes, 0x12c, 0x4e800020u); // blr
    PutBE32(bytes, 0x130, 0x38800002u); // li r4,2
    PutBE32(bytes, 0x134, 0x4e800020u); // blr
    PutBE32(bytes, 0x138, 0x38800003u); // li r4,3
    PutBE32(bytes, 0x13c, 0x4e800020u); // blr

    PutBE32(bytes, 0x200, 0x80004028u);
    PutBE32(bytes, 0x204, 0x80004030u);
    PutBE32(bytes, 0x208, 0x80004038u);
    return bytes;
}


// Models a switch whose table base is loaded once in the function prologue,
// bounds-checked, then used later by addi/slwi/lwzx/mtctr/bctr.
// Same bounded local switch, with the shifted index written to a different
// register (MM9 uses r0 <- r31 rather than an in-place slwi).
std::vector<std::uint8_t> SyntheticDolWithNonInPlaceJumpTable() {
    std::vector<std::uint8_t> bytes(0x20c, 0);
    PutBE32(bytes, 0x00, 0x100); PutBE32(bytes, 0x48, 0x80004000);
    PutBE32(bytes, 0x90, 0x40); PutBE32(bytes, 0x1c, 0x200);
    PutBE32(bytes, 0x64, 0x80005000); PutBE32(bytes, 0xac, 0x0c);
    PutBE32(bytes, 0xE0, 0x80004000);
    PutBE32(bytes, 0x100, 0x48000010u); // b 0x80004010
    PutBE32(bytes, 0x104, 0x60000000u); PutBE32(bytes, 0x108, 0x60000000u);
    PutBE32(bytes, 0x10c, 0x60000000u);
    PutBE32(bytes, 0x110, 0x3c608000u); // lis r3,0x8000
    PutBE32(bytes, 0x114, 0x57e0103au); // rlwinm r0,r31,2,0,29
    PutBE32(bytes, 0x118, 0x38635000u); // addi r3,r3,0x5000
    PutBE32(bytes, 0x11c, 0x7c63002eu); // lwzx r3,r3,r0
    PutBE32(bytes, 0x120, 0x7c6903a6u); // mtctr r3
    PutBE32(bytes, 0x124, 0x4e800420u); // bctr
    PutBE32(bytes, 0x128, 0x38800001u); PutBE32(bytes, 0x12c, 0x4e800020u);
    PutBE32(bytes, 0x130, 0x38800002u); PutBE32(bytes, 0x134, 0x4e800020u);
    PutBE32(bytes, 0x138, 0x38800003u); PutBE32(bytes, 0x13c, 0x4e800020u);
    PutBE32(bytes, 0x200, 0x80004028u); PutBE32(bytes, 0x204, 0x80004030u);
    PutBE32(bytes, 0x208, 0x80004038u);
    return bytes;
}

std::vector<std::uint8_t> SyntheticDolWithHoistedBaseJumpTable(
    bool second_base_definition, bool omit_bounds_check) {
    std::vector<std::uint8_t> bytes(0x20c, 0);
    PutBE32(bytes, 0x00, 0x100);       // text file offset
    PutBE32(bytes, 0x48, 0x80004000);  // text load address
    PutBE32(bytes, 0x90, 0x40);        // 16 PPC instructions
    PutBE32(bytes, 0x1c, 0x200);       // data file offset
    PutBE32(bytes, 0x64, 0x80005000);  // data load address
    PutBE32(bytes, 0xac, 0x0c);        // three table entries
    PutBE32(bytes, 0xE0, 0x80004000);  // entry point

    const std::uint32_t text[16] = {
        0x9421ffe0u,                                   // stwu r1,-32(r1)
        0x3e808000u,                                   // lis r20,0x8000
        second_base_definition ? 0x62940000u : 0x60000000u, // ori r20,r20,0 / nop
        omit_bounds_check ? 0x60000000u : 0x28000002u, // nop / cmplwi r0,2
        0x4181002cu,                                   // bgt default
        0x38745000u,                                   // addi r3,r20,0x5000
        0x5400103au,                                   // slwi r0,r0,2
        0x7c63002eu,                                   // lwzx r3,r3,r0
        0x7c6903a6u,                                   // mtctr r3
        0x4e800420u,                                   // bctr
        0x38800001u, 0x4e800020u,                      // case 0
        0x38800002u, 0x4e800020u,                      // case 1
        0x38800003u, 0x4e800020u,                      // case 2 / default
    };
    for (std::size_t i = 0; i < 16u; ++i)
        PutBE32(bytes, 0x100u + i * 4u, text[i]);
    PutBE32(bytes, 0x200, 0x80004028u);
    PutBE32(bytes, 0x204, 0x80004030u);
    PutBE32(bytes, 0x208, 0x80004038u);
    return bytes;
}

// An indirect call through a code pointer materialized with lis/addi. The
// target function is a valid stwu prologue; the alternate target points one
// instruction into the function and must not be treated as a new entry.
std::vector<std::uint8_t> SyntheticDolWithFunctionPointer(std::uint32_t low16) {
    std::vector<std::uint8_t> bytes(0x11c, 0);
    PutBE32(bytes, 0x00, 0x100);       // text file offset
    PutBE32(bytes, 0x48, 0x80004000);  // text load address
    PutBE32(bytes, 0x90, 0x1c);        // seven PPC instructions
    PutBE32(bytes, 0xE0, 0x80004000);  // entry point
    PutBE32(bytes, 0x100, 0x3c608000u);          // lis r3,0x8000
    PutBE32(bytes, 0x104, 0x38630000u | low16);  // addi r3,r3,low16
    PutBE32(bytes, 0x108, 0x7c6903a6u);          // mtctr r3
    PutBE32(bytes, 0x10c, 0x4e800421u);          // bctrl
    PutBE32(bytes, 0x110, 0x4e800020u);          // blr
    PutBE32(bytes, 0x114, 0x9421fff0u);          // 0x80004014: stwu r1,-16(r1)
    PutBE32(bytes, 0x118, 0x4e800020u);          // 0x80004018: blr
    return bytes;
}


// Repeated three-pointer data records model callback/object tables found in
// the WiiWare DOL. The repeated record should seed its three function targets;
// a one-off triplet should not.
std::vector<std::uint8_t> SyntheticDolWithIsolatedDataFunctionPointer() {
    std::vector<std::uint8_t> bytes(0x124u, 0u);
    PutBE32(bytes, 0x00, 0x100u);
    PutBE32(bytes, 0x48, 0x80004000u);
    PutBE32(bytes, 0x90, 0x14u);
    PutBE32(bytes, 0x1c, 0x120u);
    PutBE32(bytes, 0x64, 0x80005000u);
    PutBE32(bytes, 0xac, 4u);
    PutBE32(bytes, 0xE0, 0x80004000u);
    PutBE32(bytes, 0x100, 0x4e800020u);
    PutBE32(bytes, 0x104, 0x60000000u);
    PutBE32(bytes, 0x108, 0x60000000u);
    PutBE32(bytes, 0x10c, 0x60000000u);
    PutBE32(bytes, 0x110, 0x9421fff0u);
    PutBE32(bytes, 0x114, 0x4e800020u);
    PutBE32(bytes, 0x120, 0x80004010u);
    return bytes;
}

std::vector<std::uint8_t> SyntheticDolWithRepeatedDataFunctionTable(bool repeated) {
    const std::size_t data_size = repeated ? 24u : 12u;
    std::vector<std::uint8_t> bytes(0x120u + data_size, 0u);
    PutBE32(bytes, 0x00, 0x100);       // text file offset
    PutBE32(bytes, 0x48, 0x80004000);  // text load address
    PutBE32(bytes, 0x90, 28);          // seven PPC instructions
    PutBE32(bytes, 0x1c, 0x120);       // data file offset
    PutBE32(bytes, 0x64, 0x80005000);  // data load address
    PutBE32(bytes, 0xac, static_cast<std::uint32_t>(data_size));
    PutBE32(bytes, 0xE0, 0x80004000);  // entry point

    PutBE32(bytes, 0x100, 0x4e800020u); // entry: blr
    PutBE32(bytes, 0x104, 0x9421fff0u); // target A: stwu r1,-16(r1)
    PutBE32(bytes, 0x108, 0x4e800020u); // target A: blr
    PutBE32(bytes, 0x10c, 0x9421fff0u); // target B: stwu r1,-16(r1)
    PutBE32(bytes, 0x110, 0x4e800020u); // target B: blr
    PutBE32(bytes, 0x114, 0x9421fff0u); // target C: stwu r1,-16(r1)
    PutBE32(bytes, 0x118, 0x4e800020u); // target C: blr

    const std::uint32_t table[3] = {0x80004004u, 0x8000400cu, 0x80004014u};
    for (std::size_t i = 0u; i < 3u; ++i)
        PutBE32(bytes, 0x120u + i * 4u, table[i]);
    if (repeated) {
        for (std::size_t i = 0u; i < 3u; ++i)
            PutBE32(bytes, 0x12cu + i * 4u, table[i]);
    }
    return bytes;
}

std::vector<std::uint8_t> SyntheticDol(bool with_syscall = false,
                                       bool with_unsupported = false) {
    std::vector<std::uint8_t> bytes(0x118, 0);
    PutBE32(bytes, 0x00, 0x100);       // text file offset
    PutBE32(bytes, 0x48, 0x80004000);  // text load address
    PutBE32(bytes, 0x90, 24);          // six PPC instructions
    PutBE32(bytes, 0xE0, 0x80004000);  // entry point
    PutBE32(bytes, 0x100, with_unsupported ? 0xffffffffu : 0x38600007u);
    PutBE32(bytes, 0x104, 0x4800000D); // bl 0x80004010
    PutBE32(bytes, 0x108, 0x38830005); // addi r4,r3,5
    PutBE32(bytes, 0x10C, 0x4e800020); // blr
    PutBE32(bytes, 0x110, with_syscall ? 0x44000002u : 0x38a00009u);
    PutBE32(bytes, 0x114, 0x4e800020); // blr
    return bytes;
}
}

int main() {
    namespace fs = std::filesystem;
    using namespace double_rock::ppc;
    std::string error;
    RecompileResult result{};
    const auto dol = SyntheticDol();
    Check(RecompileDol(dol.data(), dol.size(), RecompileOptions{}, result, error),
          "parses DOL and runs reachable function recompilation");
    Check(result.functions_analyzed == 2u,
          "follows the direct call target as a second discovered function");
    Check(result.instructions_discovered == 6u && result.blocks_discovered == 3u,
          "collects caller entry, return continuation, and callee blocks");
    Check(result.blocks_compiled == 3u && result.blocks_failed == 0u,
          "compiles the call, return continuation, and callee with ARMv6K codegen");

    const auto fnptr_dol = SyntheticDolWithFunctionPointer(0x4014u);
    RecompileResult fnptr{};
    Check(RecompileDol(fnptr_dol.data(), fnptr_dol.size(),
                       RecompileOptions{}, fnptr, error),
          "recompiles a DOL with a lis/addi indirect function pointer");
    bool found_fnptr_target = false;
    for (const RecompiledBlock& block : fnptr.blocks)
        found_fnptr_target = found_fnptr_target ||
            (block.guest_start == 0x80004014u && block.compiled);
    Check(fnptr.function_pointer_seeds_discovered == 1u && found_fnptr_target,
          "discovers and compiles a function reachable only through a code pointer");

    const auto midfn_dol = SyntheticDolWithFunctionPointer(0x4018u);
    RecompileResult midfn{};
    Check(RecompileDol(midfn_dol.data(), midfn_dol.size(),
                       RecompileOptions{}, midfn, error) &&
          midfn.function_pointer_seeds_discovered == 0u,
          "does not seed a pointer into the middle of a function");

    RecompileOptions no_seed_options{};
    no_seed_options.seed_code_pointers = false;
    RecompileResult no_seed{};
    Check(RecompileDol(fnptr_dol.data(), fnptr_dol.size(),
                       no_seed_options, no_seed, error) &&
          no_seed.function_pointer_seeds_discovered == 0u,
          "allows code-pointer seeding to be disabled explicitly");

    // PATCH45: explicit rfi entry seed test
    RecompileOptions explicit_seed_options{};
    explicit_seed_options.seed_code_pointers = false;
    explicit_seed_options.seed_entries.push_back(0x80004014u);
    RecompileResult explicit_seed{};
    Check(RecompileDol(fnptr_dol.data(), fnptr_dol.size(),
                       explicit_seed_options, explicit_seed, error),
          "recompiles a DOL with an explicit additional entry point");
    bool found_explicit_seed = false;
    for (const RecompiledBlock& block : explicit_seed.blocks)
        found_explicit_seed = found_explicit_seed ||
            (block.guest_start == 0x80004014u && block.compiled);
    Check(found_explicit_seed,
          "compiles an explicit rfi-restored code entry without function-pointer discovery");

    const auto data_pointer_dol = SyntheticDolWithIsolatedDataFunctionPointer();
    RecompileResult unselected_data_pointer{};
    Check(RecompileDol(data_pointer_dol.data(), data_pointer_dol.size(),
                       RecompileOptions{}, unselected_data_pointer, error) &&
          unselected_data_pointer.function_pointer_seeds_discovered == 0u,
          "does not scan isolated data pointers by default");
    RecompileOptions selected_data_options{};
    selected_data_options.seed_data_section_bases.push_back(0x80005000u);
    RecompileResult selected_data_pointer{};
    Check(RecompileDol(data_pointer_dol.data(), data_pointer_dol.size(),
                       selected_data_options, selected_data_pointer, error) &&
          selected_data_pointer.function_pointer_seeds_discovered == 1u &&
          std::any_of(selected_data_pointer.blocks.begin(), selected_data_pointer.blocks.end(),
              [](const RecompiledBlock& block) {
                  return block.guest_start == 0x80004010u && block.compiled;
              }),
          "scans only the explicitly selected data section for a function pointer");

    const auto repeated_table_dol = SyntheticDolWithRepeatedDataFunctionTable(true);
    RecompileResult repeated_table{};
    Check(RecompileDol(repeated_table_dol.data(), repeated_table_dol.size(),
                       RecompileOptions{}, repeated_table, error),
          "recompiles repeated data records containing function pointers");
    bool found_all_repeated_table_targets = true;
    for (const std::uint32_t target : {0x80004004u, 0x8000400cu, 0x80004014u}) {
        bool found = false;
        for (const RecompiledBlock& block : repeated_table.blocks)
            found = found || (block.guest_start == target && block.compiled);
        found_all_repeated_table_targets = found_all_repeated_table_targets && found;
    }
    Check(repeated_table.function_pointer_seeds_discovered == 3u &&
          found_all_repeated_table_targets,
          "seeds all function entries from an exact triplet repeated in file-backed data");

    const auto unique_table_dol = SyntheticDolWithRepeatedDataFunctionTable(false);
    RecompileResult unique_table{};
    Check(RecompileDol(unique_table_dol.data(), unique_table_dol.size(),
                       RecompileOptions{}, unique_table, error) &&
          unique_table.function_pointer_seeds_discovered == 0u,
          "does not seed an isolated one-off data pointer triplet");

    const fs::path out = fs::temp_directory_path() / "double_rock_recompiler_test";
    std::error_code fs_error;
    fs::remove_all(out, fs_error);
    Check(WriteRecompileOutputs(result, out.string(), error),
          "writes machine-code blob, block map, and recompilation report");
    Check(fs::file_size(out / "code.bin") > 0u &&
          fs::file_size(out / "blocks.tsv") > 0u &&
          fs::file_size(out / "recomp_report.txt") > 0u,
          "emits non-empty compiler artifacts");
    std::ifstream report_file(out / "recomp_report.txt");
    const std::string report((std::istreambuf_iterator<char>(report_file)), {});
    Check(report.find("Basic blocks compiled: 3") != std::string::npos,
          "report contains compiled block count");

    const auto jump_table_dol = SyntheticDolWithJumpTable();
    RecompileResult jump_table{};
    Check(RecompileDol(jump_table_dol.data(), jump_table_dol.size(),
                       RecompileOptions{}, jump_table, error),
          "recompiles a DOL with a static local CTR jump table");
    Check(jump_table.resolved_jump_tables == 1u &&
          jump_table.indirect_targets_discovered == 3u,
          "resolves all three bounded executable targets from the jump table");
    bool found_all_jump_targets = true;
    for (const std::uint32_t target : {0x80004028u, 0x80004030u, 0x80004038u}) {
        bool found = false;
        for (const RecompiledBlock& block : jump_table.blocks)
            found = found || block.guest_start == target;
        found_all_jump_targets = found_all_jump_targets && found;
    }
    Check(found_all_jump_targets && jump_table.blocks_compiled == 5u &&
          jump_table.blocks_failed == 0u,
          "compiles the jump-table case blocks rather than leaving them undiscovered");


    const auto non_in_place_dol = SyntheticDolWithNonInPlaceJumpTable();
    RecompileResult non_in_place{};
    Check(RecompileDol(non_in_place_dol.data(), non_in_place_dol.size(),
                       RecompileOptions{}, non_in_place, error),
          "recompiles a DOL with a non-in-place shifted switch index");
    Check(non_in_place.resolved_jump_tables == 1u &&
          non_in_place.indirect_targets_discovered == 3u,
          "resolves all targets when rlwinm writes a different index register");
    bool found_non_in_place_targets = true;
    for (const std::uint32_t target : {0x80004028u, 0x80004030u, 0x80004038u}) {
        bool found = false;
        for (const RecompiledBlock& block : non_in_place.blocks)
            found = found || (block.guest_start == target && block.compiled);
        found_non_in_place_targets = found_non_in_place_targets && found;
    }
    Check(found_non_in_place_targets && non_in_place.blocks_failed == 0u,
          "compiles each case target from the non-in-place switch table");

    // Hoisted-base, bounds-checked switch (not a contiguous six-instruction sequence).
    const auto hoisted_dol = SyntheticDolWithHoistedBaseJumpTable(false, false);
    RecompileResult hoisted{};
    Check(RecompileDol(hoisted_dol.data(), hoisted_dol.size(),
                       RecompileOptions{}, hoisted, error),
          "recompiles a DOL with a hoisted-base bounds-checked jump table");
    Check(hoisted.resolved_jump_tables == 1u &&
          hoisted.indirect_targets_discovered == 3u,
          "resolves every case target of a hoisted-base jump table");
    bool found_hoisted_targets = true;
    for (const std::uint32_t target : {0x80004028u, 0x80004030u, 0x80004038u}) {
        bool found = false;
        for (const RecompiledBlock& block : hoisted.blocks)
            found = found || (block.guest_start == target && block.compiled);
        found_hoisted_targets = found_hoisted_targets && found;
    }
    Check(found_hoisted_targets && hoisted.blocks_failed == 0u,
          "compiles the hoisted-base switch case blocks");

    const auto redefined_dol = SyntheticDolWithHoistedBaseJumpTable(true, false);
    RecompileResult redefined{};
    Check(RecompileDol(redefined_dol.data(), redefined_dol.size(),
                       RecompileOptions{}, redefined, error) &&
          redefined.resolved_jump_tables == 0u,
          "refuses a hoisted base register that is defined more than once");

    const auto unbounded_dol = SyntheticDolWithHoistedBaseJumpTable(false, true);
    RecompileResult unbounded{};
    Check(RecompileDol(unbounded_dol.data(), unbounded_dol.size(),
                       RecompileOptions{}, unbounded, error) &&
          unbounded.resolved_jump_tables == 0u,
          "refuses a hoisted-base table with no proven bounds check");

    const auto overlap_dol = SyntheticDolWithBackwardBranchIntoDecodedBlock();
    RecompileResult overlap{};
    Check(RecompileDol(overlap_dol.data(), overlap_dol.size(),
                       RecompileOptions{}, overlap, error),
          "recompiles a branch that targets an instruction decoded earlier in its containing block");
    bool retained_complete_target_block = false;
    for (const RecompiledBlock& block : overlap.blocks) {
        if (block.guest_start == 0x80004004u &&
            block.guest_end == 0x80004014u &&
            block.instruction_count == 4u && block.compiled) {
            retained_complete_target_block = true;
            break;
        }
    }
    Check(retained_complete_target_block,
          "keeps the complete split block instead of a one-instruction duplicate at the same entry");

    const auto unsupported_dol = SyntheticDol(false, true);
    RecompileResult unsupported{};
    Check(RecompileDol(unsupported_dol.data(), unsupported_dol.size(),
                       RecompileOptions{}, unsupported, error),
          "analyzes a DOL containing a recognized but unsupported instruction word");
    Check(unsupported.blocks_failed == 1u &&
          !unsupported.blocks.front().unsupported_instructions.empty() &&
          unsupported.blocks.front().unsupported_instructions.front().word_available &&
          unsupported.blocks.front().unsupported_instructions.front().instruction_word == 0xffffffffu,
          "captures the exact PPC instruction word for a failed block");
    Check(WriteRecompileOutputs(unsupported, out.string(), error),
          "writes unsupported instruction word diagnostics");
    std::ifstream unsupported_report_file(out / "recomp_report.txt");
    const std::string unsupported_report(
        (std::istreambuf_iterator<char>(unsupported_report_file)), {});
    Check(unsupported_report.find("unsupported instruction at 0x80004000 word=0xFFFFFFFF") !=
              std::string::npos,
          "report includes guest address and raw big-endian PPC instruction word");

    const auto partial_dol = SyntheticDol(true);
    RecompileResult partial{};
    Check(RecompileDol(partial_dol.data(), partial_dol.size(), RecompileOptions{}, partial, error),
          "keeps analyzing a valid DOL containing an unsupported system call");
    Check(partial.blocks_failed == 0u && partial.blocks_compiled == 4u,
          "compiles the system-call block and its possible rfi return continuation");
    fs::remove_all(out, fs_error);

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return 1;
    }
    std::cout << "Recompiler integration tests passed\n";
    return 0;
}
