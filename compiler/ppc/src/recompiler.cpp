#include <unordered_map>
#include <unordered_set>
#include "double_rock/recompiler.hpp"

#include "double_rock/armv6k_codegen.hpp"
#include "double_rock/ppc_control_flow.hpp"
#include "double_rock/ppc_ir.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <utility>

namespace double_rock::ppc {
namespace {

std::string Hex(std::uint64_t value, unsigned width = 8) {
    std::ostringstream out;
    out << "0x" << std::uppercase << std::hex << std::setw(static_cast<int>(width))
        << std::setfill('0') << value;
    return out.str();
}

std::vector<BasicBlock> SplitAtKnownEntries(const std::map<std::uint32_t, BasicBlock>& input) {
    std::set<std::uint32_t> starts;
    for (const auto& pair : input)
        starts.insert(pair.first);

    // A branch target can be discovered after its address has already been
    // decoded as part of an earlier linear block. In that case the analysis
    // contains both the original block (which is split below) and a shorter
    // duplicate beginning at the newly discovered target. Do not let
    // sort/unique arbitrarily keep the short duplicate: that can discard the
    // remainder of the translated instruction stream and leave a guest-PC gap.
    std::map<std::uint32_t, BasicBlock> unique_by_start;
    const auto keep_segment = [&unique_by_start](BasicBlock segment) {
        const auto found = unique_by_start.find(segment.start);
        if (found == unique_by_start.end()) {
            unique_by_start.emplace(segment.start, std::move(segment));
            return;
        }
        BasicBlock& existing = found->second;
        const bool candidate_has_more_instructions =
            segment.instruction_addresses.size() > existing.instruction_addresses.size();
        const bool candidate_has_stronger_terminator =
            segment.instruction_addresses.size() == existing.instruction_addresses.size() &&
            existing.terminator == FlowKind::None && segment.terminator != FlowKind::None;
        const bool candidate_has_more_successors =
            segment.instruction_addresses.size() == existing.instruction_addresses.size() &&
            segment.terminator == existing.terminator &&
            segment.successors.size() > existing.successors.size();
        if (candidate_has_more_instructions || candidate_has_stronger_terminator ||
            candidate_has_more_successors) {
            existing = std::move(segment);
        }
    };

    for (const auto& pair : input) {
        const BasicBlock& original = pair.second;
        if (original.instruction_addresses.empty())
            continue;
        std::size_t segment_begin = 0;
        for (std::size_t i = 1; i < original.instruction_addresses.size(); ++i) {
            if (starts.count(original.instruction_addresses[i]) == 0)
                continue;
            BasicBlock segment{};
            segment.start = original.instruction_addresses[segment_begin];
            segment.instruction_addresses.assign(
                original.instruction_addresses.begin() + static_cast<std::ptrdiff_t>(segment_begin),
                original.instruction_addresses.begin() + static_cast<std::ptrdiff_t>(i));
            const std::uint64_t end = static_cast<std::uint64_t>(segment.instruction_addresses.back()) + 4u;
            segment.end = end <= 0xffffffffull ? static_cast<std::uint32_t>(end) : 0u;
            segment.terminator = FlowKind::None;
            keep_segment(std::move(segment));
            segment_begin = i;
        }
        BasicBlock segment{};
        segment.start = original.instruction_addresses[segment_begin];
        segment.instruction_addresses.assign(
            original.instruction_addresses.begin() + static_cast<std::ptrdiff_t>(segment_begin),
            original.instruction_addresses.end());
        segment.end = original.end;
        segment.terminator = original.terminator;
        segment.successors = original.successors;
        keep_segment(std::move(segment));
    }

    std::vector<BasicBlock> output;
    output.reserve(unique_by_start.size());
    for (auto& pair : unique_by_start)
        output.push_back(std::move(pair.second));
    return output;
}

bool ReadInstructionWords(const CodeView& code, const BasicBlock& block,
                          std::vector<IRInstruction>& ir, std::string& error) {
    ir.clear();
    ir.reserve(block.instruction_addresses.size());
    for (const std::uint32_t address : block.instruction_addresses) {
        std::uint32_t word = 0;
        if (!code.Read32(address, word)) {
            error = "cannot read PPC instruction at " + Hex(address);
            return false;
        }
        ir.push_back(LiftInstruction(address, word));
    }
    return true;
}

bool CanCompileSeededAnalysis(const CodeView& code, const Analysis& analysis) {
    // Data-derived function-entry heuristics can occasionally mistake a
    // deliberate trap stub or another address-shaped record for a callback.
    // Preflight seeded candidates before merging their blocks so one such
    // false positive cannot invalidate the entire AOT image.
    for (const BasicBlock& block : analysis.blocks) {
        std::vector<IRInstruction> ir;
        std::string error;
        if (!ReadInstructionWords(code, block, ir, error) ||
            !CompileBasicBlock(ir).success)
            return false;
    }
    return true;
}

struct DataRange {
    std::uint32_t base{};
    const std::uint8_t* bytes{};
    std::size_t size{};
};

bool ReadData32(const std::vector<DataRange>& ranges, std::uint32_t address,
                std::uint32_t& value) noexcept {
    if ((address & 3u) != 0u)
        return false;
    for (const DataRange& range : ranges) {
        const std::uint64_t range_end =
            static_cast<std::uint64_t>(range.base) + range.size;
        if (address < range.base ||
            static_cast<std::uint64_t>(address) + 4u > range_end)
            continue;
        const std::size_t offset = static_cast<std::size_t>(address - range.base);
        const std::uint8_t* p = range.bytes + offset;
        value = (static_cast<std::uint32_t>(p[0]) << 24) |
                (static_cast<std::uint32_t>(p[1]) << 16) |
                (static_cast<std::uint32_t>(p[2]) << 8) |
                 static_cast<std::uint32_t>(p[3]);
        return true;
    }
    return false;
}

std::uint8_t Rt(std::uint32_t word) noexcept {
    return static_cast<std::uint8_t>((word >> 21) & 31u);
}
std::uint8_t Ra(std::uint32_t word) noexcept {
    return static_cast<std::uint8_t>((word >> 16) & 31u);
}
std::uint8_t Rb(std::uint32_t word) noexcept {
    return static_cast<std::uint8_t>((word >> 11) & 31u);
}
std::uint16_t Xo(std::uint32_t word) noexcept {
    return static_cast<std::uint16_t>((word >> 1) & 0x3ffu);
}

// Resolve the common PowerPC switch-dispatch sequence:
//   lis base, table_hi; slwi index,index,2; addi base,base,table_lo;
//   lwzx target,base,index; mtctr target; bctr/bctrl
//
// The table is read only from file-backed DOL data sections. Entries must be
// aligned addresses in executable text and within 4 KiB of the dispatch block;
// this intentionally conservative locality bound avoids walking into an
// adjacent, unrelated pointer table. Unresolved indirect branches remain
// dynamic and are reported as such by the recompiler.
bool ResolveAdjacentJumpTable(const CodeView& code,
                              const std::vector<DataRange>& data_ranges,
                              const BasicBlock& block,
                              std::vector<std::uint32_t>& targets) {
    targets.clear();
    if (block.terminator != FlowKind::IndirectBranch ||
        block.instruction_addresses.size() < 6u)
        return false;

    const std::size_t n = block.instruction_addresses.size();
    std::uint32_t words[6]{};
    for (std::size_t i = 0; i < 6u; ++i) {
        if (!code.Read32(block.instruction_addresses[n - 6u + i], words[i]))
            return false;
    }

    const Instruction branch = Decode(block.instruction_addresses[n - 1u], words[5]);
    if (branch.flow != FlowKind::IndirectBranch || !branch.indirect_ctr)
        return false;

    // lis rBase, imm16
    if ((words[0] >> 26) != 15u || Ra(words[0]) != 0u)
        return false;
    const std::uint8_t base_reg = Rt(words[0]);

    // rlwinm encodes its destination in RA and source in RS. Accept both
    // in-place shifts and MM9's r0 <- r31 switch-index sequence.
    if ((words[1] >> 26) != 21u ||
        ((words[1] >> 11) & 31u) != 2u ||
        ((words[1] >> 6) & 31u) != 0u ||
        ((words[1] >> 1) & 31u) != 29u)
        return false;
    const std::uint8_t index_reg = Ra(words[1]);

    // addi rBase,rBase,lo16
    if ((words[2] >> 26) != 14u || Rt(words[2]) != base_reg ||
        Ra(words[2]) != base_reg)
        return false;

    // lwzx rTarget,rBase,rIndex
    if ((words[3] >> 26) != 31u || Xo(words[3]) != 23u ||
        Ra(words[3]) != base_reg || Rb(words[3]) != index_reg)
        return false;
    const std::uint8_t target_reg = Rt(words[3]);

    // mtctr rTarget
    if ((words[4] >> 26) != 31u || Xo(words[4]) != 467u ||
        Rt(words[4]) != target_reg)
        return false;

    const std::int32_t high = static_cast<std::int16_t>(words[0] & 0xffffu);
    const std::int32_t low = static_cast<std::int16_t>(words[2] & 0xffffu);
    const std::uint32_t table_base =
        (static_cast<std::uint32_t>(high) << 16) +
        static_cast<std::uint32_t>(low);

    constexpr std::size_t kMaxEntries = 256u;
    constexpr std::uint32_t kLocalTargetSpan = 0x1000u;
    std::set<std::uint32_t> unique_targets;
    for (std::size_t i = 0; i < kMaxEntries; ++i) {
        const std::uint64_t slot64 = static_cast<std::uint64_t>(table_base) + i * 4u;
        if (slot64 > 0xffffffffull)
            break;
        std::uint32_t target = 0u;
        if (!ReadData32(data_ranges, static_cast<std::uint32_t>(slot64), target))
            break;
        const std::uint32_t dispatch_pc = block.instruction_addresses.back();
        const std::uint32_t distance = target > dispatch_pc
            ? target - dispatch_pc : dispatch_pc - target;
        if ((target & 3u) != 0u || !code.Contains(target, 4u) ||
            distance > kLocalTargetSpan)
            break;
        unique_targets.insert(target);
    }

    if (unique_targets.size() < 2u)
        return false;
    targets.assign(unique_targets.begin(), unique_targets.end());
    return true;
}


// Conservative "may this instruction write GPR reg?" analysis used to prove
// that a hoisted jump-table base has exactly one definition. Unknown encodings
// are treated as writes; common stores, compares, branches and FP operations
// are known not to write a GPR.
bool MayWriteGpr(std::uint32_t w, std::uint8_t reg) noexcept {
    const std::uint32_t op = w >> 26;
    switch (op) {
    case 2: case 3: case 10: case 11:              // tdi/twi/cmpli/cmpi
    case 16: case 17: case 18: case 19:            // branches, sc, CR ops
    case 4: case 59: case 63:                      // paired-single / FP
    case 36: case 38: case 44: case 47:            // stores (no update)
    case 52: case 54: case 56: case 60:
        return false;
    case 37: case 39: case 45:                     // stores with update
    case 53: case 55: case 57: case 61:
        return Ra(w) == reg;
    case 33: case 35: case 41: case 43:            // integer loads with update
        return Rt(w) == reg || Ra(w) == reg;
    case 49: case 51:                              // FP loads with update
        return Ra(w) == reg;
    case 48: case 50:                              // FP loads
        return false;
    case 46:                                       // lmw rt..r31
        return reg >= Rt(w);
    case 20: case 21: case 23:                     // rotate instructions -> RA
    case 24: case 25: case 26: case 27: case 28: case 29:
        return Ra(w) == reg;
    case 31:                                       // X-form (conservative)
        return Rt(w) == reg || Ra(w) == reg;
    default:                                       // D-form ALU/load -> RT
        return Rt(w) == reg;
    }
}

// Resolve a switch whose table base was hoisted out of the dispatch sequence.
// It requires a bounded cmplwi check, a callee-saved base register, and exactly
// one lis definition between the function prologue and the dispatch. Each
// table entry must be aligned executable code near the branch site.
bool ResolveHoistedBaseJumpTable(const CodeView& code,
                                 const std::vector<DataRange>& data_ranges,
                                 const BasicBlock& block,
                                 std::vector<std::uint32_t>& targets) {
    targets.clear();
    if (block.terminator != FlowKind::IndirectBranch ||
        block.instruction_addresses.empty())
        return false;

    const std::uint32_t dispatch_pc = block.instruction_addresses.back();
    const auto word_at = [&code](std::uint32_t address, std::uint32_t& out) {
        return address >= 4u && code.Read32(address, out);
    };

    std::uint32_t bctr = 0u;
    if (!word_at(dispatch_pc, bctr))
        return false;
    const Instruction branch = Decode(dispatch_pc, bctr);
    if (branch.flow != FlowKind::IndirectBranch || !branch.indirect_ctr ||
        branch.link)
        return false;

    std::uint32_t w_mtctr = 0u;
    if (!word_at(dispatch_pc - 4u, w_mtctr) || (w_mtctr >> 26) != 31u ||
        Xo(w_mtctr) != 467u)
        return false;
    const std::uint8_t target_reg = Rt(w_mtctr);

    constexpr std::uint32_t kWindow = 8u;
    struct Found {
        bool lwzx{}, slwi{}, addi{};
        std::uint8_t base{}, index{}, source{};
        std::uint32_t slwi_pc{}, window_start{};
        std::int32_t low{};
    } f;

    std::uint8_t ra = 0u, rb = 0u;
    std::uint32_t pc = dispatch_pc - 8u;
    for (std::uint32_t k = 0; k < kWindow && !f.lwzx; ++k, pc -= 4u) {
        std::uint32_t w = 0u;
        if (!word_at(pc, w))
            return false;
        if ((w >> 26) == 31u && Xo(w) == 23u && Rt(w) == target_reg &&
            Ra(w) != 0u) {
            f.lwzx = true;
            ra = Ra(w);
            rb = Rb(w);
            f.window_start = pc;
        }
    }
    if (!f.lwzx)
        return false;

    for (int order = 0; order < 2 && !(f.slwi && f.addi); ++order) {
        const std::uint8_t cand_base = order == 0 ? ra : rb;
        const std::uint8_t cand_index = order == 0 ? rb : ra;
        f.slwi = false;
        f.addi = false;
        std::uint32_t scan = f.window_start;
        for (std::uint32_t k = 0; k < kWindow; ++k) {
            if (scan < 4u)
                return false;
            scan -= 4u;
            std::uint32_t w = 0u;
            if (!word_at(scan, w))
                return false;
            if (!f.slwi && (w >> 26) == 21u && Rt(w) == cand_index &&
                Ra(w) == cand_index && ((w >> 11) & 31u) == 2u &&
                ((w >> 6) & 31u) == 0u && ((w >> 1) & 31u) == 29u) {
                f.slwi = true;
                f.index = cand_index;
                f.slwi_pc = scan;
            }
            if (!f.addi && (w >> 26) == 14u && Rt(w) == cand_base &&
                Ra(w) != 0u && Ra(w) != cand_base) {
                f.addi = true;
                f.base = cand_base;
                f.source = Ra(w);
                f.low = static_cast<std::int16_t>(w & 0xffffu);
                f.window_start = std::min(f.window_start, scan);
            }
            if (f.slwi && f.addi)
                break;
        }
    }
    if (!f.slwi || !f.addi || f.source < 14u || f.source > 31u)
        return false;

    // Prove a preceding unsigned bound on the switch index, with no write to
    // that index between comparison and scaled-index/table access.
    std::uint32_t entries = 0u;
    {
        const std::uint32_t lower = std::min(f.window_start, f.slwi_pc);
        std::uint32_t a = lower;
        for (std::uint32_t k = 0; k < kWindow + 4u; ++k) {
            if (a < 4u)
                return false;
            a -= 4u;
            std::uint32_t w = 0u;
            if (!word_at(a, w))
                return false;
            // cmplwi crX,rIdx,N; N is the final inclusive table index.
            if ((w >> 26) == 10u && ((w >> 21) & 1u) == 0u &&
                Ra(w) == f.index) {
                entries = (w & 0xffffu) + 1u;
                break;
            }
            if (MayWriteGpr(w, f.index))
                return false;
        }
    }
    constexpr std::uint32_t kMaxBoundedEntries = 512u;
    if (entries < 2u || entries > kMaxBoundedEntries)
        return false;

    // The source register must be defined exactly once (by lis) since the
    // current function's stack-frame prologue. The scan limit is defensive.
    constexpr std::uint32_t kMaxFunctionBackScan = 8192u;
    bool saw_lis = false;
    bool saw_prologue = false;
    std::int32_t high = 0;
    for (std::uint32_t k = 1u; k <= kMaxFunctionBackScan; ++k) {
        const std::uint64_t address64 = static_cast<std::uint64_t>(dispatch_pc) - 4ull * k;
        if (address64 > 0xffffffffull)
            return false;
        const auto address = static_cast<std::uint32_t>(address64);
        std::uint32_t w = 0u;
        if (!word_at(address, w))
            return false;
        if ((w >> 16) == 0x9421u) { // stwu r1,-N(r1)
            saw_prologue = true;
            break;
        }
        if (!MayWriteGpr(w, f.source))
            continue;
        if (saw_lis || (w >> 26) != 15u || Ra(w) != 0u || Rt(w) != f.source)
            return false;
        saw_lis = true;
        high = static_cast<std::int16_t>(w & 0xffffu);
    }
    if (!saw_prologue || !saw_lis)
        return false;

    const std::uint32_t table_base =
        (static_cast<std::uint32_t>(high) << 16) + static_cast<std::uint32_t>(f.low);
    constexpr std::uint32_t kBoundedTargetSpan = 0x2000u;
    std::set<std::uint32_t> unique_targets;
    for (std::uint32_t i = 0; i < entries; ++i) {
        const std::uint64_t slot64 = static_cast<std::uint64_t>(table_base) + i * 4ull;
        if (slot64 > 0xffffffffull)
            return false;
        std::uint32_t target = 0u;
        if (!ReadData32(data_ranges, static_cast<std::uint32_t>(slot64), target))
            return false;
        const std::uint32_t distance = target > dispatch_pc
            ? target - dispatch_pc : dispatch_pc - target;
        if ((target & 3u) != 0u || !code.Contains(target, 4u) ||
            distance > kBoundedTargetSpan)
            return false;
        unique_targets.insert(target);
    }
    if (unique_targets.empty())
        return false;
    targets.assign(unique_targets.begin(), unique_targets.end());
    return true;
}

// A conservative heuristic for a function's first instruction. WiiWare
// binaries commonly use a stack-frame prologue or save LR immediately; leaf
// functions can also begin immediately after a preceding blr.
bool LooksLikeFunctionEntry(const CodeView& code, std::uint32_t address) {
    if ((address & 3u) != 0u || address < 4u || !code.Contains(address, 4u))
        return false;
    std::uint32_t word = 0u;
    if (!code.Read32(address, word))
        return false;
    if ((word >> 16) == 0x9421u || word == 0x7c0802a6u)
        return true;
    std::uint32_t previous = 0u;
    return code.Contains(address - 4u, 4u) &&
           code.Read32(address - 4u, previous) && previous == 0x4e800020u;
}

// Indirect-call targets are not reachable through direct CFG edges. Recover
// high-confidence function pointers formed in reachable code with lis plus
// addi/ori. Full data-section scanning is optional because it can pull in
// thousands of callbacks and produce oversized AOT images.
std::vector<std::uint32_t> DiscoverFunctionPointerSeeds(
    const CodeView& code, const std::vector<DataRange>& data_ranges,
    const std::set<std::uint32_t>& reachable_instructions,
    const std::set<std::uint32_t>& known_entries,
    bool from_code, bool from_data, bool from_repeated_tables,
    const std::vector<std::uint32_t>& selected_data_section_bases) {
    std::set<std::uint32_t> found;
    const auto consider = [&](std::uint32_t target) {
        if (known_entries.count(target) == 0u &&
            LooksLikeFunctionEntry(code, target))
            found.insert(target);
    };

    if (from_code) {
        bool have_hi[32] = {};
        std::uint32_t hi_value[32] = {};
        std::uint32_t previous_pc = 0u;
        bool have_previous = false;
        for (const std::uint32_t pc : reachable_instructions) {
            if (!have_previous || pc != previous_pc + 4u)
                std::fill(std::begin(have_hi), std::end(have_hi), false);
            previous_pc = pc;
            have_previous = true;

            std::uint32_t word = 0u;
            if (!code.Read32(pc, word))
                continue;
            const std::uint32_t op = word >> 26;
            if (op == 14u && Ra(word) != 0u && have_hi[Ra(word)]) { // addi
                const auto low = static_cast<std::int32_t>(
                    static_cast<std::int16_t>(word & 0xffffu));
                consider(hi_value[Ra(word)] + static_cast<std::uint32_t>(low));
            } else if (op == 24u && have_hi[Rt(word)]) { // ori rA,rS,imm
                consider(hi_value[Rt(word)] | (word & 0xffffu));
            }

            for (std::uint8_t reg = 0u; reg < 32u; ++reg) {
                if (MayWriteGpr(word, reg))
                    have_hi[reg] = false;
            }
            if (op == 15u && Ra(word) == 0u) { // lis
                have_hi[Rt(word)] = true;
                hi_value[Rt(word)] = (word & 0xffffu) << 16;
            }
        }
    }

    if (from_data || !selected_data_section_bases.empty()) {
        for (const DataRange& range : data_ranges) {
            if (!from_data &&
                std::find(selected_data_section_bases.begin(),
                          selected_data_section_bases.end(), range.base) ==
                    selected_data_section_bases.end())
                continue;
            for (std::size_t offset = 0u; offset + 4u <= range.size; offset += 4u) {
                const std::uint8_t* p = range.bytes + offset;
                const std::uint32_t target =
                    (static_cast<std::uint32_t>(p[0]) << 24) |
                    (static_cast<std::uint32_t>(p[1]) << 16) |
                    (static_cast<std::uint32_t>(p[2]) << 8) |
                     static_cast<std::uint32_t>(p[3]);
                consider(target);
            }
        }
    }

    if (from_repeated_tables) {
        // Some WiiWare callback/object records contain three adjacent code
        // pointers and are instantiated more than once in the file-backed data
        // image. A repeated exact triplet is much stronger evidence of a
        // function-pointer table than an arbitrary isolated data word. Keep
        // the scan section-local and require all three entries to pass the
        // function-entry heuristic before admitting the triplet.
        using PointerTriplet = std::array<std::uint32_t, 3u>;
        struct TripletOccurrences {
            std::size_t count{};
        };
        std::map<PointerTriplet, TripletOccurrences> triplets;
        for (const DataRange& range : data_ranges) {
            if (range.bytes == nullptr || range.size < 12u)
                continue;
            for (std::size_t offset = 0u; offset + 12u <= range.size; offset += 4u) {
                PointerTriplet triplet{};
                bool valid = true;
                for (std::size_t i = 0u; i < triplet.size(); ++i) {
                    const std::size_t byte_offset = offset + i * 4u;
                    const std::uint8_t* p = range.bytes + byte_offset;
                    triplet[i] = (static_cast<std::uint32_t>(p[0]) << 24) |
                                 (static_cast<std::uint32_t>(p[1]) << 16) |
                                 (static_cast<std::uint32_t>(p[2]) << 8) |
                                  static_cast<std::uint32_t>(p[3]);
                    if (!LooksLikeFunctionEntry(code, triplet[i])) {
                        valid = false;
                        break;
                    }
                }
                if (valid)
                    ++triplets[triplet].count;
            }
        }
        for (const auto& occurrence : triplets) {
            if (occurrence.second.count < 2u)
                continue;
            for (const std::uint32_t target : occurrence.first)
                consider(target);
        }
    }
    return std::vector<std::uint32_t>(found.begin(), found.end());
}

bool ResolveLocalJumpTable(const CodeView& code,
                           const std::vector<DataRange>& data_ranges,
                           const BasicBlock& block,
                           std::vector<std::uint32_t>& targets) {
    return ResolveAdjacentJumpTable(code, data_ranges, block, targets) ||
           ResolveHoistedBaseJumpTable(code, data_ranges, block, targets);
}

} // namespace

// Version 6.0: the CR fields that may still be read after each block. A field
// counts as read wherever that cannot be ruled out: after a jump through CTR,
// a system call, a block that is not known. Returns lead behind a call and
// calls through a pointer to a function, so those take what all such places
// together read.
static std::unordered_map<std::uint32_t, std::uint8_t> FindLiveCrFields(
    const CodeView& code, const std::vector<BasicBlock>& blocks) {
    struct Node {
        std::uint32_t start{};
        std::uint8_t reads{}, writes{}, in{}, out{};
        bool open{}, returns{}, calls_pointer{};
        std::vector<std::uint32_t> next;
    };
    std::vector<Node> nodes;
    std::unordered_map<std::uint32_t, std::size_t> at;
    std::unordered_set<std::uint32_t> behind_calls, reached, functions;
    for (const BasicBlock& block : blocks) {
        Node node;
        node.start = block.start;
        std::vector<IRInstruction> ir;
        std::string ignored;
        if (!ReadInstructionWords(code, block, ir, ignored) || ir.empty()) {
            node.reads = 0xFFu;
            node.open = true;
        } else {
            for (std::size_t i = ir.size(); i-- != 0u;) {
                const CrFields fields = CrFieldsOf(ir[i]);
                node.reads = static_cast<std::uint8_t>((node.reads & ~fields.writes) | fields.reads);
                node.writes |= fields.writes;
            }
            const IRInstruction& last = ir.back();
            const std::uint32_t behind = last.guest_address + 4u;
            if (last.op == IROp::Branch || last.op == IROp::BranchConditional) {
                node.next.push_back(last.target);
                if (last.op == IROp::BranchConditional || last.record) node.next.push_back(behind);
                if (last.record) functions.insert(last.target);
            } else if (last.op == IROp::BranchIndirect) {
                node.returns = !last.indirect_ctr;
                node.calls_pointer = last.record;
                node.open = last.indirect_ctr && !last.record;
                if ((last.bo & 0x14u) != 0x14u || last.record) node.next.push_back(behind);
            } else if (last.op == IROp::SystemCall || last.op == IROp::ReturnFromInterrupt) {
                node.open = true;
            } else {
                node.next.push_back(behind);
            }
            if ((last.op == IROp::Branch || last.op == IROp::BranchConditional ||
                 last.op == IROp::BranchIndirect) && last.record)
                behind_calls.insert(behind);
            reached.insert(node.next.begin(), node.next.end());
        }
        at.emplace(node.start, nodes.size());
        nodes.push_back(std::move(node));
    }
    // What nothing jumps to directly is known only through pointers.
    for (const Node& node : nodes)
        if (reached.count(node.start) == 0u) functions.insert(node.start);
    std::uint8_t after_return = 0u, in_function = 0u;
    for (const std::uint32_t start : behind_calls)
        if (at.count(start) == 0u) after_return = 0xFFu;
    for (bool changed = true; changed;) {
        changed = false;
        for (std::size_t i = nodes.size(); i-- != 0u;) {
            Node& node = nodes[i];
            std::uint8_t out = node.open ? 0xFFu : 0u;
            if (node.returns) out |= after_return;
            if (node.calls_pointer) out |= in_function;
            for (const std::uint32_t target : node.next) {
                const auto found = at.find(target);
                out |= found == at.end() ? std::uint8_t{0xFFu} : nodes[found->second].in;
            }
            const std::uint8_t in = static_cast<std::uint8_t>((out & ~node.writes) | node.reads);
            if (in == node.in && out == node.out) continue;
            node.in = in;
            node.out = out;
            changed = true;
            if (behind_calls.count(node.start) != 0u) after_return |= in;
            if (functions.count(node.start) != 0u) in_function |= in;
        }
    }
    std::unordered_map<std::uint32_t, std::uint8_t> live;
    for (const Node& node : nodes) live.emplace(node.start, node.out);
    return live;
}

// Whether this instruction may change general register `reg` (2 or 13).
// Says yes when in doubt.
static bool MayWriteRegister(std::uint32_t word, std::uint32_t reg) {
    const std::uint32_t primary = word >> 26, rd = word >> 21 & 31u, ra = word >> 16 & 31u;
    switch (primary) {
    case 7: case 8: case 12: case 13: case 14: case 15: // arithmetic
    case 32: case 34: case 40: case 42: return rd == reg; // loads
    case 33: case 35: case 41: case 43: return rd == reg || ra == reg;
    case 20: case 21: case 23: case 24: case 25: case 26: case 27: case 28: case 29: // logic
    case 37: case 39: case 45: case 49: case 51: case 53: case 55: case 57: case 61: // updates
        return ra == reg;
    case 46: return rd <= reg; // lmw
    case 31: return rd == reg || ra == reg;
    default: return false;
    }
}

struct SmallData {
    std::uint32_t r2{}, r13{};
    std::vector<std::uint32_t> writers; // in order
    // Some support code uses r2 as an ordinary register for a few functions.
    // Everything near an instruction that writes one of the two is left alone.
    bool Holds(std::uint32_t start, std::uint64_t end) const {
        const auto it = std::lower_bound(writers.begin(), writers.end(),
                                         start < 0x1000u ? 0u : start - 0x1000u);
        return it == writers.end() || *it >= end + 0x1000u;
    }
};

template <typename Code>
static SmallData FindSmallData(const Code& code, const std::vector<BasicBlock>& blocks) {
    SmallData result;
    for (const BasicBlock& block : blocks) {
        std::uint32_t before = 0u;
        for (const std::uint32_t address : block.instruction_addresses) {
            std::uint32_t word = 0u;
            if (!code.Read32(address, word)) return {};
            for (const std::uint32_t reg : {2u, 13u}) {
                if (!MayWriteRegister(word, reg)) continue;
                if (result.writers.empty() || result.writers.back() != address)
                    result.writers.push_back(address);
                std::uint32_t& value = reg == 2u ? result.r2 : result.r13;
                // The first "lis reg,high; ori reg,reg,low" is __init_registers.
                if (value == 0u && before >> 16 == (0x3C00u | reg << 5) &&
                    word >> 16 == (0x6000u | reg << 5 | reg))
                    value = before << 16 | (word & 0xFFFFu);
            }
            before = word;
        }
    }
    std::sort(result.writers.begin(), result.writers.end());
    if (result.r2 == 0u || result.r13 == 0u) return {};
    return result;
}

// Version 12: the common parts of all blocks one after another, then the
// shared code, then the rare parts. The console has 16 KB of instruction
// cache, which used to be filled mostly with code that was only jumped over.
static bool PlaceLinkedBlocks(RecompileResult& result, std::string& error) {
    const auto get = [](const std::vector<std::uint8_t>& code, std::size_t word) {
        std::uint32_t value = 0u;
        for (unsigned i = 0; i < 4u; ++i) value |= std::uint32_t{code[word * 4u + i]} << (8u * i);
        return value;
    };
    std::uint32_t starts[static_cast<int>(SharedCode::Count)] = {};
    const std::vector<std::uint32_t> shared = BuildSharedCode(starts);
    if (shared.empty()) { error = "shared code was not built"; return false; }
    // All positions in words.
    std::unordered_map<std::uint32_t, std::int64_t> at;
    std::int64_t place = 0;
    for (std::size_t i = 0u; i < result.blocks.size(); ++i) {
        const RecompiledBlock& block = result.blocks[i];
        if (!block.compiled) continue;
        if (block.placed_next != (i + 1u < result.blocks.size() ? result.blocks[i + 1u].guest_start : 1u)) {
            error = "a block does not lie before the one it was translated for";
            return false;
        }
        at[block.guest_start] = place;
        place += block.hot_words;
    }
    const std::int64_t shared_at = place;
    std::int64_t common = 0, rare = shared_at + static_cast<std::int64_t>(shared.size());
    RecompiledBlock tail{};
    tail.guest_start = kRareCodeGuestStart;
    tail.guest_end = std::uint64_t{kRareCodeGuestStart} + 4u;
    tail.compiled = true;
    const auto append = [&tail](std::uint32_t word) {
        for (unsigned i = 0; i < 4u; ++i) tail.arm_code.push_back(static_cast<std::uint8_t>(word >> (8u * i)));
    };
    for (const std::uint32_t word : shared) append(word);
    bool fits = true;
    for (RecompiledBlock& block : result.blocks) {
        if (!block.compiled) continue;
        const std::int64_t hot = block.hot_words;
        const std::int64_t common_at = common, rare_at = rare - hot;
        const auto position = [&](std::int64_t word) { return word + (word < hot ? common_at : rare_at); };
        const auto jump = [&](std::uint32_t from, std::int64_t to) {
            const std::int64_t delta = to - (position(from) + 2);
            if (delta < -0x800000ll || delta > 0x7FFFFFll) { fits = false; return; }
            const std::uint32_t word = (get(block.arm_code, from) & 0xFF000000u) |
                                       (static_cast<std::uint32_t>(delta) & 0x00FFFFFFu);
            for (unsigned i = 0; i < 4u; ++i)
                block.arm_code[from * 4u + i] = static_cast<std::uint8_t>(word >> (8u * i));
        };
        for (const SplitBranch& branch : block.split_branches) jump(branch.from, position(branch.to));
        for (const SharedReference& reference : block.shared)
            jump(reference.word_index, shared_at + starts[static_cast<int>(reference.to)]);
        for (const BlockLink& link : block.links) {
            const auto target = at.find(link.guest_target);
            if (target == at.end()) { error = "a linked block is missing"; return false; }
            jump(link.word_index, target->second);
            ++result.links_made;
        }
        tail.arm_code.insert(tail.arm_code.end(), block.arm_code.begin() + hot * 4, block.arm_code.end());
        common += hot;
        rare += static_cast<std::int64_t>(block.arm_code.size() / 4u) - hot;
        block.arm_code.resize(static_cast<std::size_t>(hot) * 4u);
    }
    if (!fits) { error = "the translated code is larger than an ARM branch can reach"; return false; }
    result.common_code_bytes = static_cast<std::size_t>(shared_at) * 4u;
    result.blocks.push_back(std::move(tail));
    ++result.blocks_discovered;
    ++result.blocks_compiled;
    return true;
}

bool RecompileDol(const std::uint8_t* bytes, std::size_t size,
                  const RecompileOptions& options,
                  RecompileResult& result, std::string& error) {
    result = RecompileResult{};
    error.clear();
    if (options.max_instructions == 0u || options.max_functions == 0u ||
        options.max_function_pointer_seeds == 0u) {
        error = "instruction, function, and function-pointer seed budgets must be greater than zero";
        return false;
    }
    if (!dol::Parse(bytes, size, result.image, error))
        return false;
    result.entry_point = result.image.entry_point;

    std::vector<CodeRange> ranges;
    for (const dol::Section& section : result.image.sections) {
        if (section.executable()) {
            ranges.push_back(CodeRange{section.load_address,
                                       bytes + section.file_offset,
                                       section.size});
        }
    }
    const CodeView code(std::move(ranges));
    if (!code.Valid(error))
        return false;

    struct PendingEntry {
        std::uint32_t address{};
        bool direct_function{};
        bool seeded{};
    };
    std::deque<PendingEntry> pending{{result.entry_point, true, false}};
    std::set<std::uint32_t> seen_entries{result.entry_point};
    // PATCH45: enqueue explicit executable entries
    for (const std::uint32_t seed_entry : options.seed_entries) {
        if ((seed_entry & 3u) != 0u || !code.Contains(seed_entry, 4u)) {
            error = "explicit seed entry is not a word-aligned address inside executable code";
            return false;
        }
        if (seen_entries.insert(seed_entry).second)
            pending.push_back(PendingEntry{seed_entry, true, false});
    }
    std::set<std::uint32_t> seen_instructions;
    std::set<std::uint32_t> unrecognized;
    std::set<std::uint32_t> indirect_branch_addresses;
    std::set<std::uint32_t> resolved_jump_table_addresses;
    std::map<std::uint32_t, BasicBlock> blocks;
    std::vector<DataRange> data_ranges;
    for (const dol::Section& section : result.image.sections) {
        if (section.executable())
            continue;
        data_ranges.push_back(DataRange{
            section.load_address, bytes + section.file_offset, section.size});
    }

    for (;;) {
    while (!pending.empty()) {
        if (pending.front().direct_function &&
            result.functions_analyzed >= options.max_functions) {
            result.hit_function_limit = true;
            break;
        }
        if (result.instructions_discovered >= options.max_instructions) {
            result.hit_instruction_limit = true;
            break;
        }

        const PendingEntry pending_entry = pending.front();
        pending.pop_front();
        const std::uint32_t function_entry = pending_entry.address;
        if (!code.Contains(function_entry, 4u) || (function_entry & 3u) != 0u)
            continue;

        const std::size_t remaining = options.max_instructions - result.instructions_discovered;
        Analysis analysis{};
        std::string analysis_error;
        if (!AnalyzeControlFlow(code, function_entry, AnalysisLimits{remaining},
                                analysis, analysis_error)) {
            // A pointer-derived candidate that cannot be analyzed is not
            // allowed to make the whole image look incomplete by itself.
            if (pending_entry.seeded)
                ++result.function_pointer_seeds_rejected;
            else if (pending_entry.direct_function)
                ++result.unresolved_direct_calls;
            continue;
        }
        if (pending_entry.seeded &&
            (!analysis.unrecognized_instruction_addresses.empty() ||
             !CanCompileSeededAnalysis(code, analysis))) {
            // Random data can resemble a prologue, and some genuine data
            // pointers lead to intentionally unsupported trap stubs. Reject
            // the entire seed before adding any of its blocks or instructions
            // so a false-positive data candidate cannot break AOT generation.
            ++result.function_pointer_seeds_rejected;
            continue;
        }
        if (pending_entry.direct_function)
            ++result.functions_analyzed;
        result.hit_instruction_limit = result.hit_instruction_limit || analysis.hit_instruction_limit;

        for (const auto address : analysis.unrecognized_instruction_addresses)
            unrecognized.insert(address);
        for (const BasicBlock& discovered_block : analysis.blocks) {
            BasicBlock block = discovered_block;
            if (block.terminator == FlowKind::IndirectBranch) {
                indirect_branch_addresses.insert(block.start);
                std::vector<std::uint32_t> targets;
                if (ResolveLocalJumpTable(code, data_ranges, block, targets)) {
                    resolved_jump_table_addresses.insert(block.start);
                    for (const std::uint32_t target : targets) {
                        const auto duplicate = std::find_if(
                            block.successors.begin(), block.successors.end(),
                            [target](const Edge& edge) {
                                return edge.has_target && edge.target == target &&
                                       edge.kind == FlowKind::IndirectBranch;
                            });
                        if (duplicate == block.successors.end())
                            block.successors.push_back(
                                Edge{true, target, true, FlowKind::IndirectBranch});
                        if (seen_entries.find(target) != seen_entries.end())
                            continue;
                        if (result.indirect_targets_discovered >= options.max_indirect_targets) {
                            result.hit_indirect_target_limit = true;
                            continue;
                        }
                        seen_entries.insert(target);
                        pending.push_back(PendingEntry{target, false, false});
                        ++result.indirect_targets_discovered;
                    }
                }
            }
            blocks.emplace(block.start, std::move(block));
            for (const std::uint32_t address : discovered_block.instruction_addresses)
                seen_instructions.insert(address);
        }

        for (const CallSite& call : analysis.calls) {
            if (!call.direct) {
                // Unresolved indirect calls remain runtime-dispatched unless a
                // statically recognized local switch table supplies targets.
                continue;
            }
            if ((call.target & 3u) != 0u || !code.Contains(call.target, 4u)) {
                ++result.unresolved_direct_calls;
                continue;
            }
            if (seen_entries.insert(call.target).second)
                pending.push_back(PendingEntry{call.target, true, false});
        }

        result.instructions_discovered = seen_instructions.size();
        if (analysis.hit_instruction_limit)
            break;
    }

    // Seed from function pointers only after the current direct/indirect CFG
    // worklist is drained. Newly seeded functions may reveal additional code
    // pointers, so iterate to a fixed point.
    if (result.hit_instruction_limit || result.hit_function_limit)
        break;
    bool queued_seed = false;
    const std::vector<std::uint32_t> seeds = DiscoverFunctionPointerSeeds(
        code, data_ranges, seen_instructions, seen_entries,
        options.seed_code_pointers, options.seed_data_pointers,
        options.seed_repeated_data_tables, options.seed_data_section_bases);
    for (const std::uint32_t seed : seeds) {
        if (result.function_pointer_seeds_discovered >=
            options.max_function_pointer_seeds) {
            result.hit_function_pointer_seed_limit = true;
            break;
        }
        if (!seen_entries.insert(seed).second)
            continue;
        pending.push_back(PendingEntry{seed, true, true});
        ++result.function_pointer_seeds_discovered;
        queued_seed = true;
    }
    if (!queued_seed)
        break;
    }

    result.indirect_branches = indirect_branch_addresses.size();
    result.resolved_jump_tables = resolved_jump_table_addresses.size();
    result.unrecognized_addresses.assign(unrecognized.begin(), unrecognized.end());
    std::vector<BasicBlock> ordered_blocks = SplitAtKnownEntries(blocks);
    result.blocks_discovered = ordered_blocks.size();
    result.blocks.reserve(ordered_blocks.size());

    std::unordered_map<std::uint32_t, std::uint8_t> cr_live_out;
    if (options.linked_blocks) cr_live_out = FindLiveCrFields(code, ordered_blocks);
    // The order in memory, known before any block is translated: one that ends where the
    // next begins has no jump there.
    std::unordered_map<std::uint32_t, std::size_t> rank;
    for (const std::uint32_t entry : options.first_blocks) rank.emplace(entry, rank.size());
    const auto rank_of = [&rank](std::uint32_t entry) {
        const auto found = rank.find(entry);
        return found == rank.end() ? rank.size() : found->second;
    };
    std::unordered_map<std::uint32_t, std::uint32_t> placed_next;
    {
        std::vector<std::uint32_t> order;
        for (const auto& block : ordered_blocks) order.push_back(block.start);
        std::stable_sort(order.begin(), order.end(),
                         [&](std::uint32_t a, std::uint32_t b) { return rank_of(a) < rank_of(b); });
        for (std::size_t i = 0u; i < order.size(); ++i)
            placed_next[order[i]] = i + 1u < order.size() ? order[i + 1u] : 1u;
    }
    std::uint64_t previous_end = 0;
    bool have_previous = false;
    LinkedBlockContext context;
    SmallData small_data;
    std::unordered_set<std::uint32_t> linkable;
    if (options.linked_blocks) {
        small_data = FindSmallData(code, ordered_blocks);
        result.small_data_r2 = small_data.r2;
        result.small_data_r13 = small_data.r13;
        for (const BasicBlock& block : ordered_blocks) linkable.insert(block.start);
        for (const std::uint32_t entry : options.no_link_entries) linkable.erase(entry);
        context.can_link = [&linkable](std::uint32_t start) { return linkable.count(start) != 0u; };
    }
    for (std::size_t index = 0; index < ordered_blocks.size(); ++index) {
        const BasicBlock& source_block = ordered_blocks[index];
        RecompiledBlock block{};
        block.guest_start = source_block.start;
        block.instruction_count = source_block.instruction_addresses.size();
        block.guest_end = static_cast<std::uint64_t>(source_block.instruction_addresses.back()) + 4u;
        if (have_previous && static_cast<std::uint64_t>(block.guest_start) < previous_end) {
            block.error = "overlaps a previously discovered block; ambiguous overlapping entry";
            ++result.blocks_failed;
            result.blocks.push_back(std::move(block));
            continue;
        }
        previous_end = block.guest_end;
        have_previous = true;

        std::vector<IRInstruction> ir;
        if (!ReadInstructionWords(code, source_block, ir, block.error)) {
            ++result.blocks_failed;
            result.blocks.push_back(std::move(block));
            continue;
        }
        if (options.linked_blocks) {
            context.cr_live_out = cr_live_out[source_block.start];
            context.placed_next = block.placed_next = placed_next.at(source_block.start);
            const bool known = small_data.Holds(block.guest_start, block.guest_end);
            context.small_data_r2 = known ? small_data.r2 : 0u;
            context.small_data_r13 = known ? small_data.r13 : 0u;
        }
        const ARMv6KCodegenResult compiled =
            options.linked_blocks ? CompileLinkedBlock(ir, context) : CompileBasicBlock(ir);
        if (!compiled.success) {
            block.error = compiled.error;
            block.unsupported_addresses = compiled.unsupported_addresses;
            block.unsupported_instructions.reserve(compiled.unsupported_addresses.size());
            for (const std::uint32_t address : compiled.unsupported_addresses) {
                UnsupportedInstructionInfo info{};
                info.guest_address = address;
                info.word_available = code.Read32(address, info.instruction_word);
                block.unsupported_instructions.push_back(info);
            }
            ++result.blocks_failed;
        } else {
            block.compiled = true;
            block.arm_code = compiled.little_endian_bytes;
            block.links = compiled.links;
            block.shared = compiled.shared;
            block.split_branches = compiled.split_branches;
            block.hot_words = compiled.hot_words;
            ++result.blocks_compiled;
        }
        result.blocks.push_back(std::move(block));
    }

    std::stable_sort(result.blocks.begin(), result.blocks.end(),
                     [&](const RecompiledBlock& a, const RecompiledBlock& b) { return rank_of(a.guest_start) < rank_of(b.guest_start); });

    // With a block missing the one before it would run into the wrong place.
    // Such an image is never written, only reported.
    if (options.linked_blocks && result.blocks_failed == 0u && !PlaceLinkedBlocks(result, error)) return false;
    error.clear();
    return true;
}

bool WriteRecompileOutputs(const RecompileResult& result,
                           const std::string& output_directory,
                           std::string& error) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(output_directory, ec);
    if (ec) {
        error = "cannot create output directory: " + ec.message();
        return false;
    }

    const fs::path root(output_directory);
    std::ofstream code_file(root / "code.bin", std::ios::binary | std::ios::trunc);
    std::ofstream block_file(root / "blocks.tsv", std::ios::trunc);
    std::ofstream report_file(root / "recomp_report.txt", std::ios::trunc);
    if (!code_file || !block_file || !report_file) {
        error = "cannot open one or more compiler output files";
        return false;
    }

    block_file << "guest_start\tguest_end\tcode_offset\tcode_size\tinstructions\tstatus\n";
    std::uint64_t code_offset = 0;
    for (const RecompiledBlock& block : result.blocks) {
        const std::uint64_t code_size = block.arm_code.size();
        block_file << Hex(block.guest_start) << '\t' << Hex(block.guest_end, 9) << '\t';
        if (block.compiled) {
            block_file << code_offset << '\t' << code_size << '\t';
            code_file.write(reinterpret_cast<const char*>(block.arm_code.data()),
                            static_cast<std::streamsize>(block.arm_code.size()));
            code_offset += code_size;
        } else {
            block_file << "-\t-\t";
        }
        block_file << block.instruction_count << '\t'
                   << (block.compiled ? "compiled" : "failed") << '\n';
    }

    const double coverage = result.instructions_discovered == 0u ? 0.0 :
        100.0 * static_cast<double>([&]() {
            std::size_t count = 0;
            for (const RecompiledBlock& block : result.blocks)
                if (block.compiled) count += block.instruction_count;
            return count;
        }()) / static_cast<double>(result.instructions_discovered);

    report_file << "Project Double Rock DOL recompilation report\n"
                << "Status: "
                << ((result.blocks_failed == 0u && !result.hit_instruction_limit &&
                     !result.hit_function_limit && !result.hit_indirect_target_limit &&
                     !result.hit_function_pointer_seed_limit &&
                     result.unresolved_direct_calls == 0u &&
                     result.unrecognized_addresses.empty())
                        ? "NO DISCOVERED BLOCK FAILURES (not proof of full game coverage)"
                        : "PARTIAL - unsupported or undiscovered code remains") << '\n'
                << "DOL file size: " << result.image.file_size << " bytes\n"
                << "Entry point: " << Hex(result.entry_point) << '\n'
                << "Text sections: " << result.image.text_section_count() << '\n'
                << "Data sections: " << result.image.data_section_count() << '\n'
                << "Loaded section bytes: " << result.image.loaded_file_bytes() << '\n'
                << "Functions analyzed: " << result.functions_analyzed << '\n'
                << "Unique reachable instructions discovered: " << result.instructions_discovered << '\n'
                << "Basic blocks discovered: " << result.blocks_discovered << '\n'
                << "Basic blocks compiled: " << result.blocks_compiled << '\n'
                << "Basic blocks failed: " << result.blocks_failed << '\n'
                << "Reachable instruction compile coverage: " << std::fixed << std::setprecision(2)
                << coverage << "% (only discovered reachable instructions)\n"
                << "Indirect-branch terminators: " << result.indirect_branches << '\n'
                << "Resolved local jump tables: " << result.resolved_jump_tables << '\n'
                << "Indirect table targets discovered: " << result.indirect_targets_discovered << '\n'
                << "Function-pointer seeds discovered: " << result.function_pointer_seeds_discovered << '\n'
                << "Function-pointer seeds rejected (undecodable): " << result.function_pointer_seeds_rejected << '\n'
                << "Unresolved indirect dispatch sites (includes indirect calls/returns): "
                << (result.indirect_branches - std::min(result.indirect_branches,
                                                        result.resolved_jump_tables)) << '\n'
                << "Unresolved direct call targets: " << result.unresolved_direct_calls << '\n'
                << "Unrecognized instruction locations: " << result.unrecognized_addresses.size() << '\n'
                << "Instruction budget reached: " << (result.hit_instruction_limit ? "yes" : "no") << '\n'
                << "Function budget reached: " << (result.hit_function_limit ? "yes" : "no") << '\n'
                << "Indirect target budget reached: " << (result.hit_indirect_target_limit ? "yes" : "no") << '\n'
                << "Function-pointer seed budget reached: " << (result.hit_function_pointer_seed_limit ? "yes" : "no") << '\n'
                << "Generated ARM bytes: " << code_offset << '\n';

    for (const RecompiledBlock& block : result.blocks) {
        if (block.compiled)
            continue;
        report_file << "FAILED block " << Hex(block.guest_start) << ".."
                    << Hex(block.guest_end, 9) << ": " << block.error << '\n';
        if (!block.unsupported_instructions.empty()) {
            for (const UnsupportedInstructionInfo& instruction : block.unsupported_instructions) {
                report_file << "  unsupported instruction at "
                            << Hex(instruction.guest_address);
                if (instruction.word_available)
                    report_file << " word=" << Hex(instruction.instruction_word);
                else
                    report_file << " word=<unavailable>";
                report_file << '\n';
            }
        } else {
            for (const std::uint32_t address : block.unsupported_addresses)
                report_file << "  unsupported instruction at " << Hex(address)
                            << " word=<unavailable>\n";
        }
    }
    for (const std::uint32_t address : result.unrecognized_addresses)
        report_file << "UNRECOGNIZED instruction at " << Hex(address) << '\n';

    if (!code_file.good() || !block_file.good() || !report_file.good()) {
        error = "failed while writing compiler output files";
        return false;
    }
    error.clear();
    return true;
}

} // namespace double_rock::ppc
