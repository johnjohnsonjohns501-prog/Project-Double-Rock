#include "double_rock/ppc_control_flow.hpp"

#include <algorithm>
#include <deque>
#include <limits>
#include <set>
#include <iomanip>
#include <sstream>
#include <utility>

namespace double_rock::ppc {
namespace {
constexpr std::uint64_t kAddressSpaceEnd = 0x100000000ull;

std::uint32_t ReadBE32(const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint32_t>(p[0]) << 24) |
           (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) |
            static_cast<std::uint32_t>(p[3]);
}

std::int32_t SignExtend(std::uint32_t value, unsigned bits) noexcept
{
    const std::uint32_t sign = std::uint32_t{1} << (bits - 1);
    const std::uint32_t mask = (std::uint32_t{1} << bits) - 1u;
    value &= mask;
    const std::int64_t extended = (value & sign) != 0
        ? static_cast<std::int64_t>(value) - (std::int64_t{1} << bits)
        : static_cast<std::int64_t>(value);
    return static_cast<std::int32_t>(extended);
}

bool IsRecognizedPrimary(std::uint8_t op) noexcept
{
    switch (op) {
    case 2: case 3: case 4: case 7: case 8: case 10: case 11:
    case 12: case 13: case 14: case 15: case 16: case 17: case 18:
    case 19: case 20: case 21: case 23: case 24: case 25: case 26:
    case 27: case 28: case 29: case 31:
    case 32: case 33: case 34: case 35: case 36: case 37: case 38:
    case 39: case 40: case 41: case 42: case 43: case 44: case 45:
    case 46: case 47: case 48: case 49: case 50: case 51: case 52:
    case 53: case 54: case 55: case 56: case 57: case 59: case 60: case 61: case 63:
        return true;
    default:
        return false;
    }
}

bool IsIndirectBranchXo(std::uint16_t xo) noexcept
{
    return xo == 16 || xo == 528;
}

std::uint16_t Xo10(std::uint32_t word) noexcept
{
    return static_cast<std::uint16_t>((word >> 1) & 0x3ffu);
}

bool AddAddress(std::uint32_t address, std::uint32_t delta,
                std::uint32_t& result) noexcept
{
    const std::uint64_t sum = static_cast<std::uint64_t>(address) + delta;
    if (sum >= kAddressSpaceEnd)
        return false;
    result = static_cast<std::uint32_t>(sum);
    return true;
}

void AddEdge(BasicBlock& block, const CodeView& code, bool has_target,
             std::uint32_t target, FlowKind kind)
{
    const bool inside = has_target && code.Contains(target, 4);
    const auto duplicate = std::find_if(
        block.successors.begin(), block.successors.end(),
        [=](const Edge& edge) {
            return edge.has_target == has_target && edge.target == target &&
                   edge.kind == kind;
        });
    if (duplicate == block.successors.end())
        block.successors.push_back(Edge{has_target, target, inside, kind});
}
} // namespace

CodeView::CodeView(std::vector<CodeRange> ranges)
    : ranges_(std::move(ranges))
{
}

bool CodeView::Valid(std::string& error) const
{
    error.clear();
    if (ranges_.empty()) {
        error = "code view has no ranges";
        return false;
    }
    for (std::size_t i = 0; i < ranges_.size(); ++i) {
        const CodeRange& range = ranges_[i];
        if (range.bytes == nullptr || range.size == 0) {
            error = "code range " + std::to_string(i) + " is empty or null";
            return false;
        }
        if ((range.base & 3u) != 0 || (range.size & 3u) != 0) {
            error = "code range " + std::to_string(i) +
                    " must be word-aligned and a multiple of four bytes";
            return false;
        }
        if (range.size > kAddressSpaceEnd - range.base) {
            error = "code range " + std::to_string(i) +
                    " wraps the 32-bit guest address space";
            return false;
        }
    }
    for (std::size_t i = 0; i < ranges_.size(); ++i) {
        const CodeRange& range = ranges_[i];
        const std::uint64_t end = static_cast<std::uint64_t>(range.base) + range.size;
        for (std::size_t j = i + 1; j < ranges_.size(); ++j) {
            const CodeRange& other = ranges_[j];
            const std::uint64_t other_end =
                static_cast<std::uint64_t>(other.base) + other.size;
            if (range.base < other_end && other.base < end) {
                error = "code ranges overlap";
                return false;
            }
        }
    }
    return true;
}

bool CodeView::Contains(std::uint32_t address, std::size_t length) const noexcept
{
    if (length == 0)
        return true;
    if (length > kAddressSpaceEnd - address)
        return false;
    const std::uint64_t end = static_cast<std::uint64_t>(address) + length;
    for (const CodeRange& range : ranges_) {
        const std::uint64_t range_end =
            static_cast<std::uint64_t>(range.base) + range.size;
        if (address >= range.base && end <= range_end)
            return true;
    }
    return false;
}

bool CodeView::Read32(std::uint32_t address, std::uint32_t& word) const noexcept
{
    if ((address & 3u) != 0 || !Contains(address, 4))
        return false;
    for (const CodeRange& range : ranges_) {
        const std::uint64_t end =
            static_cast<std::uint64_t>(range.base) + range.size;
        if (address >= range.base && static_cast<std::uint64_t>(address) + 4 <= end) {
            const std::size_t offset = static_cast<std::size_t>(address - range.base);
            word = ReadBE32(range.bytes + offset);
            return true;
        }
    }
    return false;
}

bool IsUnconditionalBranch(std::uint8_t bo) noexcept
{
    // BO[0] ignores CTR and BO[2] ignores CR; both ignored means always.
    return (bo & 0x14u) == 0x14u;
}

Instruction Decode(std::uint32_t address, std::uint32_t word) noexcept
{
    Instruction ins{};
    ins.address = address;
    ins.word = word;
    ins.primary_opcode = static_cast<std::uint8_t>(word >> 26);
    ins.recognized = IsRecognizedPrimary(ins.primary_opcode);

    if (ins.primary_opcode == 18) {
        const std::uint32_t li = word & 0x03fffffcu;
        const std::int32_t displacement = SignExtend(li, 26);
        ins.flow = FlowKind::DirectBranch;
        ins.absolute = (word & 2u) != 0;
        ins.link = (word & 1u) != 0;
        ins.has_direct_target = true;
        ins.direct_target = (ins.absolute ? 0u : address) +
                            static_cast<std::uint32_t>(displacement);
        return ins;
    }

    if (ins.primary_opcode == 16) {
        const std::uint32_t bd = word & 0x0000fffcu;
        const std::int32_t displacement = SignExtend(bd, 16);
        ins.flow = FlowKind::ConditionalBranch;
        ins.bo = static_cast<std::uint8_t>((word >> 21) & 0x1fu);
        ins.bi = static_cast<std::uint8_t>((word >> 16) & 0x1fu);
        ins.absolute = (word & 2u) != 0;
        ins.link = (word & 1u) != 0;
        ins.has_direct_target = true;
        ins.direct_target = (ins.absolute ? 0u : address) +
                            static_cast<std::uint32_t>(displacement);
        return ins;
    }

    if (ins.primary_opcode == 19) {
        const std::uint16_t xo = Xo10(word);
        if (xo == 50u && ((word >> 21) & 31u) == 0u &&
            ((word >> 16) & 31u) == 0u && ((word >> 11) & 31u) == 0u &&
            (word & 1u) == 0u) {
            ins.flow = FlowKind::ReturnFromInterrupt;
        } else if (IsIndirectBranchXo(xo)) {
            ins.flow = FlowKind::IndirectBranch;
            ins.bo = static_cast<std::uint8_t>((word >> 21) & 0x1fu);
            ins.bi = static_cast<std::uint8_t>((word >> 16) & 0x1fu);
            ins.link = (word & 1u) != 0;
            ins.indirect_ctr = xo == 528u;
        }
        return ins;
    }

    if (ins.primary_opcode == 17) {
        ins.flow = FlowKind::SystemCall;
        return ins;
    }
    return ins;
}

bool AnalyzeControlFlow(const CodeView& code, std::uint32_t entry,
                        const AnalysisLimits& limits, Analysis& result,
                        std::string& error)
{
    result = Analysis{};
    error.clear();
    if (!code.Valid(error))
        return false;
    if ((entry & 3u) != 0 || !code.Contains(entry, 4)) {
        error = "entry point is not a word-aligned address inside executable code";
        return false;
    }
    if (limits.max_instructions == 0) {
        error = "instruction limit must be greater than zero";
        return false;
    }

    result.entry = entry;
    std::deque<std::uint32_t> pending{entry};
    std::set<std::uint32_t> queued{entry};
    std::set<std::uint32_t> block_starts;
    std::set<std::uint32_t> decoded_addresses;

    const auto enqueue = [&](std::uint32_t target, auto& queue, auto& seen) {
        if (code.Contains(target, 4) && seen.insert(target).second)
            queue.push_back(target);
    };

    while (!pending.empty()) {
        if (result.instruction_count >= limits.max_instructions) {
            result.hit_instruction_limit = true;
            break;
        }
        const std::uint32_t start = pending.front();
        pending.pop_front();
        if (!block_starts.insert(start).second)
            continue;

        BasicBlock block{};
        block.start = start;
        std::uint32_t pc = start;
        bool finished = false;

        while (!finished) {
            if (result.instruction_count >= limits.max_instructions) {
                result.hit_instruction_limit = true;
                finished = true;
                block.end = pc;
                break;
            }

            if (!code.Contains(pc, 4)) {
                block.end = pc;
                finished = true;
                break;
            }

            if (pc != start && (block_starts.count(pc) != 0 ||
                                decoded_addresses.count(pc) != 0)) {
                AddEdge(block, code, true, pc, FlowKind::None);
                block.end = pc;
                finished = true;
                break;
            }

            std::uint32_t word = 0;
            if (!code.Read32(pc, word)) {
                std::ostringstream message;
                message << "failed to read aligned instruction at 0x"
                        << std::hex << std::setw(8) << std::setfill('0') << pc;
                error = message.str();
                return false;
            }
            const Instruction ins = Decode(pc, word);
            decoded_addresses.insert(pc);
            block.instruction_addresses.push_back(pc);
            ++result.instruction_count;
            if (!ins.recognized)
                result.unrecognized_instruction_addresses.push_back(pc);

            std::uint32_t next_pc = 0;
            const bool has_next = AddAddress(pc, 4, next_pc);

            // Calls end a translated block. The dispatcher enters the callee
            // and later resumes at LR; keeping post-call instructions in the
            // same block would violate the code generator's terminator ABI.
            if (ins.flow == FlowKind::DirectBranch && ins.link) {
                result.calls.push_back(CallSite{pc, true, ins.direct_target, false});
                AddEdge(block, code, true, ins.direct_target, FlowKind::DirectBranch);
                if (has_next) {
                    AddEdge(block, code, true, next_pc, FlowKind::None);
                    enqueue(next_pc, pending, queued);
                }
                block.terminator = FlowKind::DirectBranch;
                block.end = has_next ? next_pc : pc;
                finished = true;
                continue;
            }

            if (ins.flow == FlowKind::ConditionalBranch && ins.link) {
                const bool unconditional = IsUnconditionalBranch(ins.bo);
                result.calls.push_back(CallSite{pc, true, ins.direct_target, !unconditional});
                AddEdge(block, code, true, ins.direct_target, FlowKind::ConditionalBranch);
                if (has_next) {
                    AddEdge(block, code, true, next_pc, FlowKind::None);
                    enqueue(next_pc, pending, queued);
                }
                block.terminator = FlowKind::ConditionalBranch;
                block.end = has_next ? next_pc : pc;
                finished = true;
                continue;
            }

            if (ins.flow == FlowKind::IndirectBranch && ins.link) {
                result.calls.push_back(CallSite{pc, false, 0,
                    !IsUnconditionalBranch(ins.bo)});
                AddEdge(block, code, false, 0, FlowKind::IndirectBranch);
                if (has_next) {
                    AddEdge(block, code, true, next_pc, FlowKind::None);
                    enqueue(next_pc, pending, queued);
                }
                block.terminator = FlowKind::IndirectBranch;
                block.end = has_next ? next_pc : pc;
                finished = true;
                continue;
            }

            if (ins.flow == FlowKind::DirectBranch) {
                AddEdge(block, code, true, ins.direct_target, FlowKind::DirectBranch);
                enqueue(ins.direct_target, pending, queued);
                block.terminator = FlowKind::DirectBranch;
                block.end = has_next ? next_pc : pc;
                finished = true;
                continue;
            }

            if (ins.flow == FlowKind::ConditionalBranch) {
                const bool unconditional = IsUnconditionalBranch(ins.bo);
                AddEdge(block, code, true, ins.direct_target,
                        FlowKind::ConditionalBranch);
                enqueue(ins.direct_target, pending, queued);
                if (!unconditional && has_next) {
                    AddEdge(block, code, true, next_pc, FlowKind::None);
                    enqueue(next_pc, pending, queued);
                }
                block.terminator = FlowKind::ConditionalBranch;
                block.end = has_next ? next_pc : pc;
                finished = true;
                continue;
            }

            if (ins.flow == FlowKind::IndirectBranch) {
                const bool unconditional = IsUnconditionalBranch(ins.bo);
                AddEdge(block, code, false, 0, FlowKind::IndirectBranch);
                if (!unconditional && has_next) {
                    AddEdge(block, code, true, next_pc, FlowKind::None);
                    enqueue(next_pc, pending, queued);
                }
                block.terminator = FlowKind::IndirectBranch;
                block.end = has_next ? next_pc : pc;
                finished = true;
                continue;
            }

            if (ins.flow == FlowKind::SystemCall) {
                // A system call enters the exception vector, but a returning
                // handler uses rfi to resume at SRR0 (the instruction after sc).
                // Discover that possible continuation as a separate block.
                if (has_next) {
                    AddEdge(block, code, true, next_pc, FlowKind::None);
                    enqueue(next_pc, pending, queued);
                }
                block.terminator = FlowKind::SystemCall;
                block.end = has_next ? next_pc : pc;
                finished = true;
                continue;
            }

            if (ins.flow == FlowKind::ReturnFromInterrupt) {
                block.terminator = FlowKind::ReturnFromInterrupt;
                block.end = has_next ? next_pc : pc;
                finished = true;
                continue;
            }

            if (!has_next) {
                block.end = pc;
                finished = true;
            } else {
                pc = next_pc;
            }
        }

        result.blocks.push_back(std::move(block));
        if (result.hit_instruction_limit)
            break;
    }

    return true;
}

const char* FlowKindName(FlowKind kind) noexcept
{
    switch (kind) {
    case FlowKind::None: return "fallthrough";
    case FlowKind::DirectBranch: return "branch";
    case FlowKind::ConditionalBranch: return "conditional";
    case FlowKind::IndirectBranch: return "indirect";
    case FlowKind::SystemCall: return "system-call";
    case FlowKind::ReturnFromInterrupt: return "return-from-interrupt";
    }
    return "unknown";
}

} // namespace double_rock::ppc
