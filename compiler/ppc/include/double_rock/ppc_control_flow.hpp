#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace double_rock::ppc {

struct CodeRange {
    std::uint32_t base{};
    const std::uint8_t* bytes{};
    std::size_t size{};
};

class CodeView {
public:
    explicit CodeView(std::vector<CodeRange> ranges);

    bool Valid(std::string& error) const;
    bool Contains(std::uint32_t address, std::size_t length = 4) const noexcept;
    bool Read32(std::uint32_t address, std::uint32_t& word) const noexcept;

private:
    std::vector<CodeRange> ranges_;
};

enum class FlowKind : std::uint8_t {
    None,
    DirectBranch,
    ConditionalBranch,
    IndirectBranch,
    SystemCall,
    ReturnFromInterrupt
};

struct Instruction {
    std::uint32_t address{};
    std::uint32_t word{};
    std::uint8_t primary_opcode{};
    FlowKind flow{FlowKind::None};
    std::uint8_t bo{};
    std::uint8_t bi{};
    bool absolute{};
    bool link{};
    bool indirect_ctr{}; // true for bcctr; false for bclr
    bool recognized{};
    bool has_direct_target{};
    std::uint32_t direct_target{};
};

Instruction Decode(std::uint32_t address, std::uint32_t word) noexcept;
bool IsUnconditionalBranch(std::uint8_t bo) noexcept;

struct Edge {
    bool has_target{};
    std::uint32_t target{};
    bool inside_code{};
    FlowKind kind{FlowKind::None};
};

struct BasicBlock {
    std::uint32_t start{};
    std::uint32_t end{}; // Exclusive address, when representable.
    std::vector<std::uint32_t> instruction_addresses;
    std::vector<Edge> successors;
    FlowKind terminator{FlowKind::None};
};

struct CallSite {
    std::uint32_t instruction_address{};
    bool direct{};
    std::uint32_t target{}; // Meaningful only when direct is true.
    bool conditional{};
};

struct Analysis {
    std::uint32_t entry{};
    std::vector<BasicBlock> blocks;
    std::vector<CallSite> calls;
    std::vector<std::uint32_t> unrecognized_instruction_addresses;
    std::size_t instruction_count{};
    bool hit_instruction_limit{};
};

struct AnalysisLimits {
    std::size_t max_instructions{100000};
};

// Walks reachable basic blocks from one entry. Direct calls are recorded but
// not followed; the caller remains reachable at the instruction after the call.
// Indirect branches are reported as unresolved edges. This is a control-flow
// discovery pass, not a complete function-boundary or instruction-semantic pass.
bool AnalyzeControlFlow(const CodeView& code, std::uint32_t entry,
                        const AnalysisLimits& limits, Analysis& result,
                        std::string& error);

const char* FlowKindName(FlowKind kind) noexcept;

} // namespace double_rock::ppc
