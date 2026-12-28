#include "double_rock/dol_image.hpp"
#include "double_rock/ppc_control_flow.hpp"

#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {
bool ParseAddress(const std::string& text, std::uint32_t& address)
{
    if (text.empty() || text.front() == '-')
        return false;
    try {
        std::size_t consumed = 0;
        const unsigned long value = std::stoul(text, &consumed, 0);
        if (consumed != text.size() || value > 0xfffffffful)
            return false;
        address = static_cast<std::uint32_t>(value);
        return true;
    } catch (...) {
        return false;
    }
}

void PrintAddress(std::uint32_t address)
{
    std::cout << "0x" << std::hex << std::setw(8) << std::setfill('0')
              << address << std::dec << std::setfill(' ');
}
}

int main(int argc, char** argv)
{
    if (argc < 2 || argc > 6) {
        std::cerr << "usage: ppc_analyze <input.dol> [--entry address] [--max-instructions count]\n";
        return 2;
    }

    std::string path = argv[1];
    std::uint32_t entry_override = 0;
    bool has_entry_override = false;
    double_rock::ppc::AnalysisLimits limits{};
    for (int i = 2; i < argc; ++i) {
        const std::string option = argv[i];
        if (i + 1 >= argc) {
            std::cerr << "missing value for " << option << '\n';
            return 2;
        }
        const std::string value = argv[++i];
        if (option == "--entry") {
            if (!ParseAddress(value, entry_override)) {
                std::cerr << "invalid entry address: " << value << '\n';
                return 2;
            }
            has_entry_override = true;
        } else if (option == "--max-instructions") {
            try {
                if (value.empty() || value.front() == '-')
                    throw std::invalid_argument("negative limit");
                std::size_t consumed = 0;
                const unsigned long long parsed = std::stoull(value, &consumed, 0);
                if (consumed != value.size() || parsed == 0 ||
                    parsed > static_cast<unsigned long long>(SIZE_MAX))
                    throw std::invalid_argument("range");
                limits.max_instructions = static_cast<std::size_t>(parsed);
            } catch (...) {
                std::cerr << "invalid instruction limit: " << value << '\n';
                return 2;
            }
        } else {
            std::cerr << "unknown option: " << option << '\n';
            return 2;
        }
    }

    std::ifstream input(path, std::ios::binary);
    if (!input) {
        std::cerr << "cannot open input DOL: " << path << '\n';
        return 1;
    }
    const std::vector<std::uint8_t> bytes(
        (std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (input.bad()) {
        std::cerr << "failed while reading input DOL\n";
        return 1;
    }

    double_rock::dol::Image image{};
    std::string error;
    if (!double_rock::dol::Parse(bytes.data(), bytes.size(), image, error)) {
        std::cerr << "invalid DOL: " << error << '\n';
        return 1;
    }

    std::vector<double_rock::ppc::CodeRange> ranges;
    for (const auto& section : image.sections) {
        if (!section.executable())
            continue;
        ranges.push_back(double_rock::ppc::CodeRange{
            section.load_address, bytes.data() + section.file_offset, section.size});
    }

    const double_rock::ppc::CodeView code(std::move(ranges));
    const std::uint32_t entry = has_entry_override ? entry_override : image.entry_point;
    double_rock::ppc::Analysis analysis{};
    if (!double_rock::ppc::AnalyzeControlFlow(code, entry, limits, analysis, error)) {
        std::cerr << "control-flow analysis failed: " << error << '\n';
        return 1;
    }

    std::cout << "Double Rock PPC control-flow report\n"
              << "DOL: " << path << '\n'
              << "Entry: ";
    PrintAddress(entry);
    std::cout << "\nText sections: " << image.text_section_count()
              << "\nReachable blocks: " << analysis.blocks.size()
              << "\nDecoded instructions: " << analysis.instruction_count
              << "\nDirect/indirect calls: " << analysis.calls.size()
              << "\nUnrecognized primary opcodes: "
              << analysis.unrecognized_instruction_addresses.size()
              << "\nInstruction limit reached: "
              << (analysis.hit_instruction_limit ? "yes" : "no") << "\n\n";

    for (const auto& block : analysis.blocks) {
        std::cout << "block ";
        PrintAddress(block.start);
        std::cout << "..";
        PrintAddress(block.end);
        std::cout << " (" << block.instruction_addresses.size() << " instructions)";
        if (block.terminator != double_rock::ppc::FlowKind::None)
            std::cout << " terminator=" << double_rock::ppc::FlowKindName(block.terminator);
        std::cout << '\n';
        for (const auto& edge : block.successors) {
            std::cout << "  -> ";
            if (edge.has_target)
                PrintAddress(edge.target);
            else
                std::cout << "<indirect target>";
            std::cout << " [" << double_rock::ppc::FlowKindName(edge.kind)
                      << (edge.inside_code ? ", in text" : ", outside text") << "]\n";
        }
    }

    if (!analysis.calls.empty()) {
        std::cout << "\nCall sites:\n";
        for (const auto& call : analysis.calls) {
            std::cout << "  ";
            PrintAddress(call.instruction_address);
            std::cout << " -> ";
            if (call.direct)
                PrintAddress(call.target);
            else
                std::cout << "<indirect>";
            if (call.conditional)
                std::cout << " (conditional)";
            std::cout << '\n';
        }
    }

    if (!analysis.unrecognized_instruction_addresses.empty()) {
        std::cout << "\nUnrecognized instruction locations (not semantic decode failures):\n";
        for (const std::uint32_t address : analysis.unrecognized_instruction_addresses) {
            std::cout << "  ";
            PrintAddress(address);
            std::cout << '\n';
        }
    }

    std::cout << "\nNOTE: This is reachable control-flow discovery only. It does not translate PPC semantics, "
                 "resolve indirect branches, or prove complete function coverage.\n";
    return analysis.hit_instruction_limit ? 3 : 0;
}
