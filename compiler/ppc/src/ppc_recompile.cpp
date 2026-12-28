#include "double_rock/game_code_file.hpp"
#include "double_rock/recompiler.hpp"
#include "double_rock/translated_blocks.hpp"

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

namespace {
bool ParsePositive(const std::string& text, std::size_t& value) {
    if (text.empty() || text.front() == '-') return false;
    try {
        std::size_t consumed = 0;
        const unsigned long long parsed = std::stoull(text, &consumed, 0);
        if (consumed != text.size() || parsed == 0u || parsed > SIZE_MAX) return false;
        value = static_cast<std::size_t>(parsed);
        return true;
    } catch (...) {
        return false;
    }
}

std::uint64_t FingerprintFnv1a64(const std::vector<std::uint8_t>& bytes) {
    std::uint64_t hash = 14695981039346656037ull;
    for (std::uint8_t byte : bytes) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    return hash;
}

// The same code and tables as one file, for applications that read them from
// the SD card (see game_code_file.hpp).
bool WriteGameCodeFile(const double_rock::ppc::RecompileResult& result,
                       const std::vector<std::uint8_t>& dol,
                       const double_rock::ppc::RecompileOptions& options,
                       const std::string& path, std::string& error) {
    namespace ppc = double_rock::ppc;
    std::vector<ppc::GameCodeBlock> blocks;
    std::vector<std::uint32_t> no_link(options.no_link_entries.begin(),
                                       options.no_link_entries.end());
    blocks.reserve(result.blocks.size());
    ppc::GameCodeHeader header{};
    std::memcpy(header.magic, ppc::kGameCodeMagic, sizeof(header.magic));
    std::uint32_t code_size = 0u;
    for (const ppc::RecompiledBlock& block : result.blocks) {
        const std::uint32_t size = static_cast<std::uint32_t>(block.arm_code.size());
        blocks.push_back({block.guest_start,
                          static_cast<std::uint32_t>(block.guest_end - block.guest_start),
                          size, static_cast<std::uint32_t>(block.instruction_count)});
        code_size += size;
    }
    std::vector<std::uint8_t> code;
    code.reserve(code_size);
    for (const ppc::RecompiledBlock& block : result.blocks)
        code.insert(code.end(), block.arm_code.begin(), block.arm_code.end());
    header.abi = ppc::kGameCodeAbi;
    header.entry_point = result.entry_point;
    header.dol_fingerprint = FingerprintFnv1a64(dol);
    header.block_count = static_cast<std::uint32_t>(blocks.size());
    header.no_link_count = static_cast<std::uint32_t>(no_link.size());
    header.code_size = code_size;
    header.linked = options.linked_blocks ? 1u : 0u;
    const std::size_t block_bytes = blocks.size() * sizeof(blocks[0]);
    const std::size_t no_link_bytes = no_link.size() * sizeof(std::uint32_t);
    std::uint32_t sum = ppc::kGameCodeChecksumStart;
    sum = ppc::GameCodeChecksum(blocks.data(), block_bytes, sum);
    sum = ppc::GameCodeChecksum(no_link.data(), no_link_bytes, sum);
    header.checksum = ppc::GameCodeChecksum(code.data(), code.size(), sum);

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    const auto put = [&](const void* data, std::size_t bytes) {
        file.write(static_cast<const char*>(data), static_cast<std::streamsize>(bytes));
    };
    put(&header, sizeof(header));
    put(blocks.data(), block_bytes);
    put(no_link.data(), no_link_bytes);
    put(code.data(), code.size());
    file.close();
    if (!file) {
        error = "failed while writing " + path;
        return false;
    }
    return true;
}

bool WriteAotArtifacts(const double_rock::ppc::RecompileResult& result,
                       const std::vector<std::uint8_t>& dol,
                       const double_rock::ppc::RecompileOptions& options,
                       const std::string& output_directory,
                       std::string& error) {
    namespace ppc = double_rock::ppc;
    if (result.blocks_failed != 0u || result.hit_instruction_limit ||
        result.hit_function_limit || result.hit_indirect_target_limit ||
        result.hit_function_pointer_seed_limit ||
        result.unresolved_direct_calls != 0u ||
        !result.unrecognized_addresses.empty() ||
        result.blocks_compiled != result.blocks_discovered) {
        error = "AOT artifacts require a complete, fully compiled DOL";
        return false;
    }

    std::ofstream assembly(output_directory + "/aot_code.S", std::ios::trunc);
    std::ofstream header(output_directory + "/aot_blocks.hpp", std::ios::trunc);
    std::ofstream manifest(output_directory + "/aot_manifest.txt", std::ios::trunc);
    if (!assembly || !header || !manifest) {
        error = "cannot create AOT assembly, metadata header, or manifest";
        return false;
    }

    std::uint64_t offset = 0u;
    std::size_t instruction_count = 0u;
    for (const ppc::RecompiledBlock& block : result.blocks) {
        if (!block.compiled || block.arm_code.empty() ||
            (block.arm_code.size() & 3u) != 0u || offset > 0xffffffffull ||
            block.arm_code.size() > 0xffffffffull - offset) {
            error = "AOT block stream contains an invalid or overflowing block";
            return false;
        }
        offset += block.arm_code.size();
        instruction_count += block.instruction_count;
    }
    if (offset == 0u || offset > 0xffffffffull) {
        error = "AOT code stream is empty or exceeds the target address space";
        return false;
    }

    assembly << "/* Generated by ppc_recompile. Link this object into executable .text. */\n"
             << ".syntax unified\n.arm\n"
             << ".section .text.double_rock_aot,\"ax\",%progbits\n"
             << ".balign 4096\n"
             << ".global double_rock_aot_code_begin\n"
             << ".type double_rock_aot_code_begin, %object\n"
             << "double_rock_aot_code_begin:\n"
             << ".incbin \"code.bin\"\n"
             << ".global double_rock_aot_code_end\n"
             << "double_rock_aot_code_end:\n"
             << ".size double_rock_aot_code_begin, double_rock_aot_code_end-double_rock_aot_code_begin\n";

    header << "#pragma once\n"
           << "#include \"double_rock/translated_blocks.hpp\"\n"
           << "#include <cstddef>\n#include <cstdint>\n"
           << "namespace double_rock { namespace generated { namespace aot {\n"
           << "extern \"C\" const std::uint8_t double_rock_aot_code_begin[];\n"
           << "extern \"C\" const std::uint8_t double_rock_aot_code_end[];\n"
           << "constexpr std::uint64_t kDolFingerprint = 0x" << std::hex
           << std::uppercase << FingerprintFnv1a64(dol) << "ull;\n"
           << std::dec << "constexpr std::size_t kCodeSize = " << offset << "u;\n"
           << "constexpr std::uint32_t kEntryPoint = 0x" << std::hex
           << std::uppercase << result.entry_point << "u;\n" << std::dec
           << "constexpr ppc::PrecompiledBlockDescriptor kBlocks[] = {\n";
    offset = 0u;
    for (const ppc::RecompiledBlock& block : result.blocks) {
        header << "    {0x" << std::hex << std::uppercase << block.guest_start
               << "u, 0x" << block.guest_end << "ull, " << std::dec << offset
               << "u, " << block.arm_code.size() << "u, "
               << block.instruction_count << "u},\n";
        offset += block.arm_code.size();
    }
    // The runtime refuses to use links unless every address it hooks is here.
    header << "};\nconstexpr bool kLinked = " << (options.linked_blocks ? "true" : "false")
           << ";\nconstexpr std::uint32_t kNoLink[] = {";
    for (const std::uint32_t entry : options.no_link_entries)
        header << "0x" << std::hex << std::uppercase << entry << "u, ";
    header << "0u};\n" << std::dec
           << "constexpr std::size_t kBlockCount = sizeof(kBlocks) / sizeof(kBlocks[0]);\n"
           << "} } } // namespace double_rock::generated::aot\n";

    manifest << "format=double-rock-aot-v1\n"
             << "dol_fnv1a64=" << std::hex << std::uppercase
             << FingerprintFnv1a64(dol) << "\n"
             << "entry_point=" << result.entry_point << "\n"
             << std::dec << "code_bytes=" << offset << "\n"
             << "blocks=" << result.blocks.size() << "\n"
             << "instructions=" << instruction_count << "\n"
             << "section=.text.double_rock_aot (RX, linker-loaded)\n";
    if (!assembly || !header || !manifest) {
        error = "failed while writing AOT metadata files";
        return false;
    }
    error.clear();
    return true;
}

void Usage(const char* program) {
    std::cerr << "Usage: " << program
              << " <input.dol> <output-directory>"
                 " [--max-instructions count] [--max-functions count]"
                 " [--max-function-pointer-seeds count]"
                 " [--seed-data-pointers] [--seed-data-section address]..."
                 " [--seed-entry address] [--linked] [--no-link address]..."
                 " [--first-blocks list]"
                 " [--no-seed-code-pointers]"
                 " [--no-seed-repeated-data-tables]\n";
}
}

int main(int argc, char** argv) {
    // "@file" stands for the words in that file: Windows limits the length of a
    // command line to less than the entry list of a game needs.
    std::vector<std::string> words;
    for (int i = 0; i < argc; ++i) {
        if (i == 0 || argv[i][0] != '@') {
            words.emplace_back(argv[i]);
            continue;
        }
        std::ifstream list(argv[i] + 1);
        if (!list) {
            std::cerr << "Cannot open argument file: " << argv[i] + 1 << '\n';
            return 2;
        }
        for (std::string word; list >> word;) words.push_back(word);
    }
    std::vector<char*> pointers;
    for (std::string& word : words) pointers.push_back(&word[0]);
    argc = static_cast<int>(pointers.size());
    argv = pointers.data();
    if (argc < 3) { Usage(argv[0]); return 2; }
    const std::string input_path = argv[1];
    const std::string output_path = argv[2];
    double_rock::ppc::RecompileOptions options{};

    for (int i = 3; i < argc; ++i) {
        const std::string flag = argv[i];
        if (flag == "--seed-data-pointers") {
            options.seed_data_pointers = true;
            continue;
        }
        if (flag == "--seed-data-section") {
            if (i + 1 >= argc) { Usage(argv[0]); return 2; }
            const char* text = argv[++i];
            char* end = nullptr;
            const unsigned long long base = std::strtoull(text, &end, 0);
            if (end == text || *end != '\0' || base > 0xFFFFFFFFull) {
                std::cerr << "Invalid section address for --seed-data-section\n";
                return 2;
            }
            options.seed_data_section_bases.push_back(
                static_cast<std::uint32_t>(base));
            continue;
        }
        if (flag == "--linked") {
            options.linked_blocks = true;
            continue;
        }
        if (flag == "--no-link") {
            if (i + 1 >= argc) { Usage(argv[0]); return 2; }
            std::size_t address = 0u;
            if (!ParsePositive(argv[++i], address) || address > 0xffffffffull) {
                std::cerr << "Invalid 32-bit guest address for --no-link\n";
                return 2;
            }
            options.no_link_entries.push_back(static_cast<std::uint32_t>(address));
            continue;
        }
        if (flag == "--first-blocks") {
            if (i + 1 >= argc) { Usage(argv[0]); return 2; }
            std::ifstream list(argv[++i]);
            if (!list) { std::cerr << "Cannot open the list for --first-blocks\n"; return 2; }
            for (std::string line; std::getline(list, line);) {
                std::size_t address = 0u;
                if (line.empty() || line[0] == '#') continue;
                if (!ParsePositive(line.c_str(), address) || address > 0xffffffffull) {
                    std::cerr << "Invalid address in the list for --first-blocks\n";
                    return 2;
                }
                options.first_blocks.push_back(static_cast<std::uint32_t>(address));
            }
            continue;
        }
        if (flag == "--no-seed-code-pointers") {
            options.seed_code_pointers = false;
            continue;
        }
        if (flag == "--no-seed-repeated-data-tables") {
            options.seed_repeated_data_tables = false;
            continue;
        }
        // PATCH45: parse explicit executable entry
        if (flag == "--seed-entry") {
            if (i + 1 >= argc) { Usage(argv[0]); return 2; }
            std::size_t address = 0u;
            if (!ParsePositive(argv[++i], address) || address > 0xffffffffull) {
                std::cerr << "Invalid 32-bit guest address for --seed-entry\n";
                return 2;
            }
            options.seed_entries.push_back(static_cast<std::uint32_t>(address));
            continue;
        }
        if (i + 1 >= argc) { Usage(argv[0]); return 2; }
        std::size_t value = 0;
        if (!ParsePositive(argv[++i], value)) {
            std::cerr << "Invalid positive limit for " << flag << '\n';
            return 2;
        }
        if (flag == "--max-instructions") options.max_instructions = value;
        else if (flag == "--max-functions") options.max_functions = value;
        else if (flag == "--max-function-pointer-seeds")
            options.max_function_pointer_seeds = value;
        else { std::cerr << "Unknown option: " << flag << '\n'; return 2; }
    }

    std::ifstream input(input_path, std::ios::binary);
    if (!input) {
        std::cerr << "Cannot open input DOL: " << input_path << '\n';
        return 1;
    }
    const std::vector<std::uint8_t> bytes(
        (std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (input.bad()) {
        std::cerr << "Failed while reading input DOL\n";
        return 1;
    }

    double_rock::ppc::RecompileResult result{};
    std::string error;
    if (!double_rock::ppc::RecompileDol(bytes.data(), bytes.size(), options, result, error)) {
        std::cerr << "Recompilation setup failed: " << error << '\n';
        return 1;
    }
    if (!double_rock::ppc::WriteRecompileOutputs(result, output_path, error)) {
        std::cerr << "Cannot write recompilation outputs: " << error << '\n';
        return 1;
    }
    const bool complete = result.blocks_failed == 0u &&
        !result.hit_instruction_limit && !result.hit_function_limit &&
        !result.hit_indirect_target_limit && !result.hit_function_pointer_seed_limit &&
        result.unresolved_direct_calls == 0u && result.unrecognized_addresses.empty() &&
        result.blocks_compiled == result.blocks_discovered;
    if (complete && (!WriteAotArtifacts(result, bytes, options, output_path, error) ||
                     !WriteGameCodeFile(result, bytes, options,
                                        output_path + "/game.drcode", error))) {
        std::cerr << "Cannot write AOT artifacts: " << error << '\n';
        return 1;
    }

    std::cout << "DOL analysis/recompilation finished\n"
              << "Functions analyzed: " << result.functions_analyzed << '\n'
              << "Reachable instructions: " << result.instructions_discovered << '\n'
              << "Blocks compiled: " << result.blocks_compiled << '/' << result.blocks_discovered << '\n'
              << "Blocks failed: " << result.blocks_failed << '\n'
              << "Direct links: " << result.links_made << '\n'
              << "Common code: " << result.common_code_bytes << " bytes, r2 " << std::hex << result.small_data_r2
              << ", r13 " << result.small_data_r13 << std::dec << '\n'
              << "Function-pointer seeds: " << result.function_pointer_seeds_discovered
              << " (rejected " << result.function_pointer_seeds_rejected << ")\n"
              << "Report: " << output_path << "/recomp_report.txt\n";
    if (complete)
        std::cout << "AOT artifacts: " << output_path << "/aot_code.S, "
                  << output_path << "/aot_blocks.hpp, "
                  << output_path << "/aot_manifest.txt\n";
    // Exit code 3 means outputs were produced but the result is partial. The
    // report always contains the failed block addresses and reasons.
    if (result.blocks_failed != 0u || result.hit_instruction_limit ||
        result.hit_function_limit || result.hit_indirect_target_limit ||
        result.hit_function_pointer_seed_limit ||
        !result.unrecognized_addresses.empty() ||
        result.unresolved_direct_calls != 0u)
        return 3;
    return 0;
}
