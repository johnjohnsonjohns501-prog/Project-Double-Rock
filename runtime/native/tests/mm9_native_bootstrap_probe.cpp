#include "double_rock/native_runtime.hpp"

#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: " << argv[0] << " <MM9-WR9E.dol>\n";
        return 2;
    }
    std::ifstream input(argv[1], std::ios::binary);
    if (!input) {
        std::cerr << "Cannot open DOL: " << argv[1] << '\n';
        return 1;
    }
    const std::vector<std::uint8_t> bytes(
        (std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (input.bad() || bytes.empty()) {
        std::cerr << "Failed to read a non-empty DOL\n";
        return 1;
    }

    double_rock::ppc::RecompileResult analysis{};
    std::string error;
    if (!double_rock::ppc::RecompileDol(bytes.data(), bytes.size(),
            double_rock::ppc::RecompileOptions{}, analysis, error)) {
        std::cerr << "DOL analysis failed: " << error << '\n';
        return 1;
    }
    const std::size_t required =
        double_rock::runtime::NativeRuntimeSession::RequiredExecutableBytes(analysis);
    if (required == 0u) {
        std::cerr << "Could not determine executable arena requirement\n";
        return 1;
    }

    // Host-side probe only: this arena is writable storage, not executable
    // memory. It validates image mapping, code packing, and block lookup.
    std::vector<std::uint32_t> host_arena((required + 3u) / 4u, 0u);
    double_rock::runtime::NativeRuntimeConfig config{};
    config.executable_storage = reinterpret_cast<std::uint8_t*>(host_arena.data());
    config.executable_base = 0x10000000u;
    config.executable_capacity = host_arena.size() * sizeof(host_arena[0]);
    config.title_profile = double_rock::runtime::NativeTitleProfile::Mm9Wr9e;

    double_rock::runtime::NativeRuntimeSession session;
    if (!session.Prepare(bytes.data(), bytes.size(), config, error)) {
        std::cerr << "MM9 native bootstrap preparation failed: " << error << '\n';
        return 1;
    }

    double_rock::ppc::ResolvedBlock entry{};
    if (session.translated_blocks()->Resolve(session.state().pc, entry, error) !=
        double_rock::ppc::ResolveStatus::Resolved) {
        std::cerr << "Entry block lookup failed: " << error << '\n';
        return 1;
    }
    const auto& result = session.compilation();
    std::cout << "MM9_NATIVE_BOOTSTRAP_PREPARED\n"
              << "dol_bytes=" << bytes.size() << '\n'
              << "entry_point=0x" << std::hex << result.entry_point << std::dec << '\n'
              << "functions_analyzed=" << result.functions_analyzed << '\n'
              << "reachable_instructions=" << result.instructions_discovered << '\n'
              << "blocks_compiled=" << result.blocks_compiled << '/' << result.blocks_discovered << '\n'
              << "blocks_failed=" << result.blocks_failed << '\n'
              << "translated_bytes=" << session.required_executable_bytes() << '\n'
              << "guest_regions=" << session.memory().regions().size() << '\n'
              << "initial_r1=0x" << std::hex << session.state().gpr[1] << '\n'
              << "initial_r2=0x" << session.state().gpr[2] << '\n'
              << "initial_r13=0x" << session.state().gpr[13] << std::dec << '\n'
              << "entry_block_code_address=0x" << std::hex << entry.code_address << std::dec << '\n'
              << "execution=NOT_RUN_HOST_ARENA_NOT_EXECUTABLE\n";
    return 0;
}
