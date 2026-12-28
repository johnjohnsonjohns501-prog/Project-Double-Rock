#include "double_rock/ppc_control_flow.hpp"

#include <array>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {
int failures = 0;

void Check(bool condition, const char* name)
{
    if (condition)
        std::cout << "[PASS] " << name << '\n';
    else {
        std::cout << "[FAIL] " << name << '\n';
        ++failures;
    }
}

void WriteBE32(std::vector<std::uint8_t>& bytes, std::size_t offset,
               std::uint32_t word)
{
    bytes[offset + 0] = static_cast<std::uint8_t>(word >> 24);
    bytes[offset + 1] = static_cast<std::uint8_t>(word >> 16);
    bytes[offset + 2] = static_cast<std::uint8_t>(word >> 8);
    bytes[offset + 3] = static_cast<std::uint8_t>(word);
}

const double_rock::ppc::BasicBlock* FindBlock(
    const double_rock::ppc::Analysis& analysis, std::uint32_t address)
{
    for (const auto& block : analysis.blocks)
        if (block.start == address)
            return &block;
    return nullptr;
}
}

int main()
{
    using namespace double_rock::ppc;

    const Instruction forward = Decode(0x80001000u, 0x48000010u);
    Check(forward.flow == FlowKind::DirectBranch &&
          forward.direct_target == 0x80001010u && !forward.link,
          "decodes a relative unconditional branch");

    const Instruction absolute = Decode(0x80001000u, 0x48000102u);
    Check(absolute.absolute && absolute.direct_target == 0x100u,
          "decodes an absolute branch target");

    const Instruction backward = Decode(0x80001020u, 0x4bffffe1u);
    Check(backward.flow == FlowKind::DirectBranch && backward.link &&
          backward.direct_target == 0x80001000u,
          "sign-extends negative branch displacement and link bit");

    const Instruction conditional = Decode(0x1004u, 0x4180000cu);
    Check(conditional.flow == FlowKind::ConditionalBranch &&
          conditional.direct_target == 0x1010u && conditional.bo == 12,
          "decodes a conditional branch and its target");
    Check(!IsUnconditionalBranch(12) && IsUnconditionalBranch(20),
          "identifies BO encodings that always branch");
    const Instruction syscall = Decode(0x1000u, 0x44000002u);
    Check(syscall.flow == FlowKind::SystemCall,
          "recognizes the system-call control transfer");
    const Instruction rfi = Decode(0x1004u, 0x4c000064u);
    Check(rfi.flow == FlowKind::ReturnFromInterrupt,
          "recognizes rfi as a return-from-interrupt terminator");

    const Instruction blr = Decode(0x1010u, 0x4e800020u);
    const Instruction bctrl = Decode(0x1010u, 0x4e800421u);
    Check(blr.flow == FlowKind::IndirectBranch && !blr.link &&
          IsUnconditionalBranch(blr.bo) && !blr.indirect_ctr,
          "recognizes an unconditional blr through LR");
    Check(bctrl.flow == FlowKind::IndirectBranch && bctrl.link && bctrl.indirect_ctr,
          "recognizes an indirect linked call through CTR");
    Check(Decode(0x1000u, 0x38600001u).recognized,
          "recognizes an immediate integer instruction");
    Check(!Decode(0x1000u, 0x04000000u).recognized,
          "flags an unknown primary opcode without losing instruction width");

    {
        std::vector<std::uint8_t> syscall_bytes(12);
        WriteBE32(syscall_bytes, 0, 0x44000002u); // sc
        WriteBE32(syscall_bytes, 4, 0x38600005u); // addi r3,0,5
        WriteBE32(syscall_bytes, 8, 0x4e800020u); // blr
        CodeView syscall_code({CodeRange{0x2000u, syscall_bytes.data(), syscall_bytes.size()}});
        Analysis syscall_analysis{};
        std::string syscall_error;
        Check(AnalyzeControlFlow(syscall_code, 0x2000u, AnalysisLimits{}, syscall_analysis, syscall_error),
              "analyzes a system call and its possible return continuation");
        Check(syscall_analysis.blocks.size() == 2u &&
              syscall_analysis.blocks[0].terminator == FlowKind::SystemCall &&
              syscall_analysis.blocks[0].end == 0x2004u &&
              syscall_analysis.blocks[1].start == 0x2004u,
              "discovers the instruction after sc as a separate possible rfi continuation");
    }

    // addi r3,0,1; bc to 0x1010; bl to 0x1020; b to 0x1018;
    // addi r4,0,2; blr; blr; blr.
    std::vector<std::uint8_t> bytes(9 * 4);
    WriteBE32(bytes, 0, 0x38600001u);
    WriteBE32(bytes, 4, 0x4180000cu);
    WriteBE32(bytes, 8, 0x48000019u);
    WriteBE32(bytes, 12, 0x4800000cu);
    WriteBE32(bytes, 16, 0x38800002u);
    WriteBE32(bytes, 20, 0x4e800020u);
    WriteBE32(bytes, 24, 0x4e800020u);
    WriteBE32(bytes, 28, 0x4e800020u);
    WriteBE32(bytes, 32, 0x4e800020u);

    CodeView code({CodeRange{0x1000u, bytes.data(), bytes.size()}});
    std::string error;
    Analysis analysis{};
    Check(AnalyzeControlFlow(code, 0x1000u, AnalysisLimits{}, analysis, error),
          "analyzes a synthetic PPC control-flow graph");
    Check(analysis.instruction_count == 7 && analysis.blocks.size() == 5,
          "discovers reachable blocks and splits at linked calls without following callees");
    Check(analysis.calls.size() == 1 && analysis.calls[0].direct &&
          analysis.calls[0].target == 0x1020u,
          "records a direct call target separately from CFG successors");

    const BasicBlock* conditional_block = FindBlock(analysis, 0x1000u);
    Check(conditional_block != nullptr && conditional_block->successors.size() == 2,
          "conditional branch has taken and fallthrough edges");
    const BasicBlock* call_block = FindBlock(analysis, 0x1008u);
    Check(call_block != nullptr && call_block->terminator == FlowKind::DirectBranch &&
          call_block->instruction_addresses.size() == 1 &&
          call_block->successors.size() == 2 &&
          call_block->successors[0].target == 0x1020u &&
          FindBlock(analysis, 0x100Cu) != nullptr,
          "ends the call block and discovers its return continuation separately");

    std::vector<std::uint8_t> indirect_bytes(8);
    WriteBE32(indirect_bytes, 0, 0x4e800020u);
    WriteBE32(indirect_bytes, 4, 0x38600001u);
    CodeView indirect_code({CodeRange{0x2000u, indirect_bytes.data(), indirect_bytes.size()}});
    Analysis indirect_analysis{};
    Check(AnalyzeControlFlow(indirect_code, 0x2000u, AnalysisLimits{},
                             indirect_analysis, error),
          "analyzes indirect return flow");
    Check(indirect_analysis.blocks.size() == 1 &&
          indirect_analysis.blocks[0].successors.size() == 1 &&
          !indirect_analysis.blocks[0].successors[0].has_target,
          "reports an unresolved indirect return without guessing a destination");

    std::vector<std::uint8_t> rfi_bytes(8);
    WriteBE32(rfi_bytes, 0, 0x4c000064u);
    WriteBE32(rfi_bytes, 4, 0x38600001u);
    CodeView rfi_code({CodeRange{0x3000u, rfi_bytes.data(), rfi_bytes.size()}});
    Analysis rfi_analysis{};
    Check(AnalyzeControlFlow(rfi_code, 0x3000u, AnalysisLimits{}, rfi_analysis, error) &&
          rfi_analysis.blocks.size() == 1u &&
          rfi_analysis.blocks[0].terminator == FlowKind::ReturnFromInterrupt &&
          rfi_analysis.blocks[0].instruction_addresses.size() == 1u,
          "ends control-flow discovery at rfi without following unreachable fallthrough");

    Analysis limited{};
    Check(AnalyzeControlFlow(code, 0x1000u, AnalysisLimits{2}, limited, error) &&
          limited.hit_instruction_limit && limited.instruction_count == 2,
          "stops safely when the instruction budget is reached");

    CodeView unaligned({CodeRange{0x1001u, bytes.data(), bytes.size()}});
    Check(!unaligned.Valid(error), "rejects unaligned executable ranges");
    CodeView overlapping({CodeRange{0x1000u, bytes.data(), 8},
                          CodeRange{0x1004u, bytes.data() + 8, 8}});
    Check(!overlapping.Valid(error), "rejects overlapping executable ranges");
    Check(!AnalyzeControlFlow(code, 0x1002u, AnalysisLimits{}, limited, error),
          "rejects an unaligned entry point");

    std::cout << '\n' << failures << " failure(s)\n";
    return failures == 0 ? 0 : 1;
}
