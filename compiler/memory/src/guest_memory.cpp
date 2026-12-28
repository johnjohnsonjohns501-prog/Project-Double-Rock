#include "double_rock/guest_memory.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <limits>
#include <memory>
#include <new>
#include <utility>

namespace double_rock::runtime {
namespace {
bool Overlap(std::uint64_t a0, std::uint64_t a1,
             std::uint64_t b0, std::uint64_t b1) noexcept
{
    return a0 < b1 && b0 < a1;
}

bool RangeEnd(std::uint32_t base, std::size_t size,
              std::uint64_t& end) noexcept
{
    if (size == 0) return false;
    if (size > 0x100000000ull) return false;
    end = static_cast<std::uint64_t>(base) + size;
    return end <= 0x100000000ull;
}

// Wii MEM1 physical, cached, and uncached aliases all refer to the same
// 24 MiB backing store. Normalize low physical and uncached addresses to the
// cached window, and reject any access that crosses an alias boundary.
bool CanonicalizeWiiMem1Address(std::uint32_t address, std::size_t length,
                                std::uint32_t& canonical) noexcept
{
    constexpr std::uint32_t kCachedBase = 0x80000000u;
    constexpr std::uint32_t kMem1Size = 0x01800000u;
    constexpr std::uint32_t kUncachedBase = 0xC0000000u;
    constexpr std::uint64_t kUncachedEnd = 0xC1800000ull;
    std::uint64_t end = 0u;
    if (!RangeEnd(address, length, end))
        return false;

    // Broadway's low physical MEM1 window (0x00000000..0x017FFFFF),
    // cached MEM1 window (0x80000000..0x817FFFFF), and uncached MEM1
    // window (0xC0000000..0xC17FFFFF) are aliases of the same RAM. In
    // particular, exception vectors at 0x500 and low-memory globals at 0xC0
    // / 0xD4 must see the same bytes that the OS accesses through 0x80000000.
    if (address < kMem1Size) {
        if (end > kMem1Size)
            return false;
        canonical = kCachedBase + address;
        return true;
    }
    if (address >= kUncachedBase &&
        static_cast<std::uint64_t>(address) < kUncachedEnd) {
        if (end > kUncachedEnd)
            return false;
        canonical = kCachedBase + (address - kUncachedBase);
        return true;
    }
    canonical = address;
    return true;
}

// Broadway sees the first 0x400 bytes of Hollywood's 0x0D800000 AHB mirror
// through the 0x0D000000 window: address bit 23 is forced low on this bus.
// Preserve a single backing store so reads/writes through either alias agree.
std::uint32_t CanonicalizeHollywoodMirrorAddress(
    std::uint32_t address) noexcept
{
    constexpr std::uint32_t kPpcMirrorBase = 0xCD800000u;
    constexpr std::uint32_t kPpcMirrorEnd = 0xCD800400u;
    constexpr std::uint32_t kMirrorBit = 0x00800000u;
    if (address >= kPpcMirrorBase && address < kPpcMirrorEnd)
        return address & ~kMirrorBit;
    return address;
}
} // namespace

std::uint64_t MemoryRegion::end() const noexcept
{
    return static_cast<std::uint64_t>(base) + bytes.size();
}

const char* RegionKindName(RegionKind kind) noexcept
{
    switch (kind) {
        case RegionKind::Text: return "text";
        case RegionKind::Data: return "data";
        case RegionKind::Bss: return "bss";
        case RegionKind::Stack: return "stack";
        case RegionKind::Ram: return "ram";
        case RegionKind::Mmio: return "mmio";
    }
    return "unknown";
}

bool GuestMemory::MapRegion(std::uint32_t base, std::size_t size,
                            RegionKind kind, std::string& error)
{
    error.clear();
    std::uint64_t end = 0;
    if (!RangeEnd(base, size, end)) {
        error = "memory region has zero size or exceeds the 32-bit guest address space";
        return false;
    }
    for (const MemoryRegion& existing : regions_) {
        if (Overlap(base, end, existing.base, existing.end())) {
            error = std::string("new ") + RegionKindName(kind) +
                    " region overlaps existing " + RegionKindName(existing.kind) +
                    " region";
            return false;
        }
    }

    MemoryRegion region;
    region.base = base;
    region.kind = kind;
    try {
        if (kind == RegionKind::Ram) region.bytes.MakeSparse(size, base);
        else region.bytes.resize(size, 0u);
        direct_lines_.Forget();
        device_lines_.lines.fill({});
        regions_.push_back(std::move(region));
        std::sort(regions_.begin(), regions_.end(),
                  [](const MemoryRegion& a, const MemoryRegion& b) {
                      return a.base < b.base;
                  });
    } catch (...) {
        error = "not enough memory to map guest region";
        return false;
    }
    return true;
}

bool GuestMemory::MapAddressWindow(std::uint32_t base, std::size_t size,
                                   RegionKind kind, std::string& error)
{
    error.clear();
    std::uint64_t window_end = 0;
    if (!RangeEnd(base, size, window_end)) {
        error = "guest RAM window has zero size or exceeds the 32-bit address space";
        return false;
    }

    // Compute only the gaps. DOL text/data/BSS and any caller-owned regions
    // remain intact; the RAM window supplies zero-filled backing for the rest.
    std::vector<MemoryRegion> pending;
    std::uint64_t cursor = base;
    try {
        for (const MemoryRegion& existing : regions_) {
            const std::uint64_t existing_begin = existing.base;
            const std::uint64_t existing_end = existing.end();
            if (existing_end <= base) continue;
            if (existing_begin >= window_end) break;

            const std::uint64_t overlap_begin = std::max<std::uint64_t>(
                existing_begin, base);
            const std::uint64_t overlap_end = std::min<std::uint64_t>(
                existing_end, window_end);
            if (cursor < overlap_begin) {
                MemoryRegion gap;
                gap.base = static_cast<std::uint32_t>(cursor);
                gap.kind = kind;
                const std::size_t gap_size =
                    static_cast<std::size_t>(overlap_begin - cursor);
                if (kind == RegionKind::Ram) gap.bytes.MakeSparse(gap_size, gap.base);
                else gap.bytes.resize(gap_size, 0u);
                pending.push_back(std::move(gap));
            }
            cursor = std::max(cursor, overlap_end);
        }
        if (cursor < window_end) {
            MemoryRegion gap;
            gap.base = static_cast<std::uint32_t>(cursor);
            gap.kind = kind;
            const std::size_t gap_size =
                static_cast<std::size_t>(window_end - cursor);
            if (kind == RegionKind::Ram) gap.bytes.MakeSparse(gap_size, gap.base);
            else gap.bytes.resize(gap_size, 0u);
            pending.push_back(std::move(gap));
        }

        std::vector<MemoryRegion> combined;
        combined.reserve(regions_.size() + pending.size());
        combined.insert(combined.end(), regions_.begin(), regions_.end());
        combined.insert(combined.end(),
                        std::make_move_iterator(pending.begin()),
                        std::make_move_iterator(pending.end()));
        std::sort(combined.begin(), combined.end(),
                  [](const MemoryRegion& a, const MemoryRegion& b) {
                      return a.base < b.base;
                  });
        regions_.swap(combined);
        direct_lines_.Forget();
        device_lines_.lines.fill({});
    } catch (...) {
        error = "not enough memory to allocate guest RAM window";
        return false;
    }
    return true;
}

bool GuestMemory::FlattenMem1(std::string& error) noexcept
{
    error.clear();
    if (flat_.ram != nullptr) return true;
    if (!IsContiguousMemoryRange(FlatMem1::kBase, FlatMem1::kSize)) {
        error = "MEM1 is not mapped completely";
        return false;
    }
    constexpr std::uint64_t kEnd = std::uint64_t{FlatMem1::kBase} + FlatMem1::kSize;
    for (const MemoryRegion& region : regions_)
        if (Overlap(region.base, region.end(), FlatMem1::kBase, kEnd) &&
            (region.base < FlatMem1::kBase || region.end() > kEnd)) {
            error = "a guest region crosses the end of MEM1";
            return false;
        }
    FlatMem1 flat;
    // Some room behind, for the rest of an unaligned access.
    flat.owner.reset(new (std::nothrow) std::uint8_t[FlatMem1::kLines + 32u + FlatMem1::kSize + 32u]);
    if (!flat.owner) {
        error = "not enough memory for MEM1 (24 MiB)";
        return false;
    }
    const auto begin = reinterpret_cast<std::uintptr_t>(flat.owner.get());
    flat.ram = flat.owner.get() + (((begin + FlatMem1::kLines + 31u) & ~std::uintptr_t{31u}) - begin);
    // Every line's first store takes the ordinary path, which decides.
    std::fill(flat.owner.get(), flat.ram, std::uint8_t{1u});
    std::fill_n(flat.ram, FlatMem1::kSize, std::uint8_t{0u});
    for (MemoryRegion& region : regions_)
        if (Overlap(region.base, region.end(), FlatMem1::kBase, kEnd))
            region.bytes.MoveTo(flat.ram + (region.base - FlatMem1::kBase));
    flat_ = std::move(flat);
    direct_lines_.Forget();
    device_lines_.lines.fill({});
    return true;
}

bool GuestMemory::IsMappedRange(std::uint32_t address,
                                std::size_t length) const noexcept
{
    std::uint32_t canonical = 0u;
    if (!CanonicalizeWiiMem1Address(address, length, canonical))
        return false;
    return Find(canonical, length) != nullptr ||
           IsContiguousMemoryRange(canonical, length);
}

bool GuestMemory::MapDol(const std::uint8_t* dol_bytes, std::size_t dol_size,
                         const dol::Image& image, std::string& error)
{
    error.clear();
    if (!dol_bytes || dol_size < 0x100) {
        error = "DOL input buffer is null or shorter than its header";
        return false;
    }
    if (image.sections.empty()) {
        error = "DOL image has no loadable sections";
        return false;
    }
    if (image.file_size != dol_size) {
        error = "DOL image metadata does not match the supplied file size";
        return false;
    }

    std::vector<MemoryRegion> pending;
    try {
        pending.reserve(image.sections.size() + (image.bss.size ? 1u : 0u));
        for (const dol::Section& section : image.sections) {
            const std::uint64_t file_end =
                static_cast<std::uint64_t>(section.file_offset) + section.size;
            const std::uint64_t memory_end =
                static_cast<std::uint64_t>(section.load_address) + section.size;
            if (section.size == 0 || section.file_offset < 0x100 ||
                file_end > dol_size || memory_end > 0x100000000ull) {
                error = "DOL image contains an invalid section descriptor";
                return false;
            }

            MemoryRegion region;
            region.base = section.load_address;
            region.kind = section.kind == dol::SectionKind::Text
                ? RegionKind::Text : RegionKind::Data;
            region.bytes.assign(dol_bytes + section.file_offset,
                                 dol_bytes + section.file_offset + section.size);
            pending.push_back(std::move(region));
        }

        if (image.bss.size != 0) {
            std::uint64_t bss_end = 0;
            if (!RangeEnd(image.bss.address, image.bss.size, bss_end)) {
                error = "DOL image contains an invalid BSS descriptor";
                return false;
            }

            // A DOL's single BSS range may include initialized data sections
            // such as .sdata/.sdata2. Keep those section bytes and zero-fill
            // only the uncovered portions of BSS. The DOL parser has already
            // rejected BSS overlap with executable text.
            std::vector<std::pair<std::uint64_t, std::uint64_t>> covered;
            covered.reserve(image.sections.size());
            for (const dol::Section& section : image.sections) {
                if (section.kind != dol::SectionKind::Data)
                    continue;
                const std::uint64_t section_start = section.load_address;
                const std::uint64_t section_end = section.memory_end();
                const std::uint64_t overlap_start =
                    std::max<std::uint64_t>(image.bss.address, section_start);
                const std::uint64_t overlap_end =
                    std::min<std::uint64_t>(bss_end, section_end);
                if (overlap_start < overlap_end)
                    covered.emplace_back(overlap_start, overlap_end);
            }
            std::sort(covered.begin(), covered.end());

            std::uint64_t cursor = image.bss.address;
            const auto add_bss_gap = [&](std::uint64_t begin,
                                         std::uint64_t end) -> bool {
                if (begin >= end)
                    return true;
                const std::uint64_t length = end - begin;
                if (begin > 0xFFFFFFFFull || length >
                    static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
                    error = "DOL BSS gap cannot be represented by the host address types";
                    return false;
                }
                MemoryRegion bss;
                bss.base = static_cast<std::uint32_t>(begin);
                bss.kind = RegionKind::Bss;
                try {
                    bss.bytes.resize(static_cast<std::size_t>(length), 0);
                    pending.push_back(std::move(bss));
                } catch (...) {
                    error = "not enough memory to allocate DOL BSS gap";
                    return false;
                }
                return true;
            };

            for (const auto& interval : covered) {
                const std::uint64_t cover_start = interval.first;
                const std::uint64_t cover_end = interval.second;
                if (cover_start > cursor &&
                    !add_bss_gap(cursor, cover_start))
                    return false;
                cursor = std::max(cursor, cover_end);
            }
            if (cursor < bss_end && !add_bss_gap(cursor, bss_end))
                return false;
        }
    } catch (...) {
        error = "not enough memory to allocate DOL guest regions";
        return false;
    }

    // Validate against the existing address space and within the pending set
    // before committing anything, so a failed map is atomic.
    for (std::size_t i = 0; i < pending.size(); ++i) {
        for (const MemoryRegion& existing : regions_) {
            if (Overlap(pending[i].base, pending[i].end(),
                        existing.base, existing.end())) {
                error = "DOL region overlaps an already mapped guest region";
                return false;
            }
        }
        for (std::size_t j = i + 1; j < pending.size(); ++j) {
            if (Overlap(pending[i].base, pending[i].end(),
                        pending[j].base, pending[j].end())) {
                error = "DOL regions overlap each other";
                return false;
            }
        }
    }

    try {
        std::vector<MemoryRegion> combined;
        combined.reserve(regions_.size() + pending.size());
        combined.insert(combined.end(), regions_.begin(), regions_.end());
        combined.insert(combined.end(),
                        std::make_move_iterator(pending.begin()),
                        std::make_move_iterator(pending.end()));
        std::sort(combined.begin(), combined.end(),
                  [](const MemoryRegion& a, const MemoryRegion& b) {
                      return a.base < b.base;
                  });
        regions_.swap(combined);
        direct_lines_.Forget();
        device_lines_.lines.fill({});
    } catch (...) {
        error = "not enough memory to commit DOL guest regions";
        return false;
    }
    return true;
}

// Regions never overlap, so any region containing the range is the only one.
std::size_t GuestMemory::FindIndex(std::uint32_t address,
                                   std::size_t length) const noexcept
{
    constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    std::uint8_t& hint =
        region_hint_[((address >> 8u) ^ (address >> 20u)) & 0xFFu];
    if (hint < regions_.size()) {
        const MemoryRegion& region = regions_[hint];
        const std::uint32_t offset = address - region.base;
        const std::size_t size = region.bytes.size();
        if (address >= region.base && offset < size && length <= size - offset)
            return hint;
    }
    std::uint64_t end = 0;
    if (!RangeEnd(address, length, end)) return kNone;
    for (std::size_t i = 0u; i < regions_.size(); ++i) {
        const MemoryRegion& region = regions_[i];
        if (address >= region.base && end <= region.end()) {
            if (i <= 0xFFu) hint = static_cast<std::uint8_t>(i);
            return i;
        }
        if (region.base > address) break;
    }
    return kNone;
}

const MemoryRegion* GuestMemory::Find(std::uint32_t address,
                                      std::size_t length) const noexcept
{
    const std::size_t index =
        FindIndex(CanonicalizeHollywoodMirrorAddress(address), length);
    return index < regions_.size() ? &regions_[index] : nullptr;
}

MemoryRegion* GuestMemory::Find(std::uint32_t address,
                                std::size_t length) noexcept
{
    WaitForGx(address, length); // only stores look regions up this way
    const std::size_t index =
        FindIndex(CanonicalizeHollywoodMirrorAddress(address), length);
    return index < regions_.size() ? &regions_[index] : nullptr;
}

// Guest loads/stores operate on the Wii's linear address space, not on the
// host's internal MemoryRegion boundaries. DOL sections (including the final
// BSS bytes) can be immediately adjacent to sparse RAM-window regions. Permit
// an ordinary RAM access to span those adjacent regions, but never bridge an
// unmapped gap or cross into/out of an MMIO region.
bool GuestMemory::IsContiguousMemoryRange(
    std::uint32_t address, std::size_t length) const noexcept
{
    std::uint64_t end = 0u;
    if (!RangeEnd(address, length, end)) return false;
    std::uint64_t cursor = address;
    while (cursor < end) {
        if (cursor > 0xFFFFFFFFull) return false;
        const MemoryRegion* region = Find(
            static_cast<std::uint32_t>(cursor), 1u);
        if (region == nullptr || region->kind == RegionKind::Mmio)
            return false;
        const std::uint64_t next = std::min(end, region->end());
        if (next <= cursor) return false;
        cursor = next;
    }
    return true;
}

bool GuestMemory::ReadRamBytes(std::uint32_t address, std::uint8_t* destination,
                               std::size_t length) const noexcept
{
    const MemoryRegion* region = Find(address, length);
    return region != nullptr && region->kind == RegionKind::Ram &&
           region->bytes.ReadBytes(address - region->base, destination, length);
}

bool GuestMemory::WriteRamBytes(std::uint32_t address, const std::uint8_t* source,
                                std::size_t length) noexcept
{
    MemoryRegion* region = Find(address, length);
    return region != nullptr && region->kind == RegionKind::Ram &&
           region->bytes.PrepareWritableRange(address - region->base, length) &&
           region->bytes.WriteBytes(address - region->base, source, length);
}

const std::uint8_t* GuestMemory::SoundPage(std::uint32_t address) const noexcept
{
    address &= ~(kSoundPage - 1u);
    if (flat_.Holds(address, kSoundPage)) return flat_.ram + (address - FlatMem1::kBase);
    const std::size_t index = FindIndex(address, kSoundPage);
    if (index >= regions_.size() || regions_[index].kind == RegionKind::Mmio) return nullptr;
    return regions_[index].bytes.DirectRead(address - regions_[index].base, kSoundPage);
}

bool GuestMemory::WriteBytesForGx(std::uint32_t address, const std::uint8_t* source,
                                  std::size_t length) noexcept
{
    while (length != 0u) {
        const std::size_t index = FindIndex(address, 1u);
        if (index >= regions_.size() || regions_[index].kind == RegionKind::Mmio) return false;
        MemoryRegion& region = regions_[index];
        const std::size_t at = address - region.base;
        const std::size_t part = std::min(length, region.bytes.size() - at);
        if (!region.bytes.WriteBytes(at, source, part)) return false;
        address += static_cast<std::uint32_t>(part);
        source += part;
        length -= part;
    }
    return true;
}

namespace {
// The 32-byte blocks from one address to another in the same line.
std::uint32_t GxBlocks(std::uint32_t first, std::uint32_t last) noexcept
{
    const std::uint32_t low = (first >> 5u) & 31u, high = (last >> 5u) & 31u;
    return (0xFFFFFFFFu >> (31u - (high - low))) << low;
}
} // namespace

bool GuestMemory::StartGxGuard(void* context, GxWait wait, std::uint32_t finished) noexcept
{
    try {
        gx_lines_.assign(kGxMem1Lines + kGxMem2Lines, GxGuardLine{finished, 0u});
        gx_kept_.value = std::make_unique<GxKept>();
    } catch (...) {
        return false;
    }
    gx_wait_context_ = context;
    gx_wait_ = wait;
    gx_guard_newest_ = gx_guard_finished_ = finished;
    return true;
}

void GuestMemory::StopGxGuard() noexcept
{
    gx_lines_.clear();
    gx_kept_.value.reset();
    gx_wait_ = nullptr;
    gx_guard_newest_ = gx_guard_finished_ = 0u;
}

void GuestMemory::GuardForGx(std::uint32_t address, std::uint32_t length,
                             std::uint32_t epoch) noexcept
{
    if (gx_lines_.empty() || length == 0u) return;
    gx_guard_newest_ = epoch;
    constexpr std::uint32_t kInLine = DirectLines::kBytes - 1u;
    const std::uint32_t last = address + length - 1u;
    for (std::uint32_t at = address;;) {
        const std::uint32_t line = GxLine(at);
        if (line == kNoGxLine) return;
        const std::uint32_t end = std::min(last, at | kInLine);
        const std::uint32_t blocks = GxBlocks(at, end);
        GxGuardLine& guard = gx_lines_[line];
        const bool pending = static_cast<std::int32_t>(guard.epoch - gx_guard_finished_) > 0;
        guard.blocks = pending ? guard.blocks | blocks : blocks;
        guard.epoch = epoch;
        // Translated code must come here for its next store to this line.
        auto& direct = direct_lines_.write[DirectLines::Slot(at)];
        if (GxLine(direct.tag << DirectLines::kShift) == line) direct = {};
        const std::uint32_t mem1 = FlatMem1::kBase | (at & 0x1FFFFFFFu);
        if (flat_.Holds(mem1, 1u)) {
            flat_.Block(mem1, true);
            // A store may begin in the line before (see RememberStore).
            if (at == address && mem1 - FlatMem1::kBase >= DirectLines::kBytes)
                flat_.Block(mem1 - DirectLines::kBytes, true);
        }
        if (end == last) return;
        at = end + 1u;
    }
}

bool GuestMemory::GxGuarded(std::uint32_t address) const noexcept
{
    const std::uint32_t line = GxLine(address);
    return line != kNoGxLine && !gx_lines_.empty() &&
           gx_lines_[line].blocks != 0u &&
           static_cast<std::int32_t>(gx_lines_[line].epoch - gx_guard_finished_) > 0;
}

// Games rewrite small textures and tables with what they already hold. That
// changes nothing for the picture being drawn, so it need not wait.
bool GuestMemory::StoresSame(std::uint32_t address, std::uint64_t value,
                             std::uint32_t bytes) const noexcept
{
    const std::uint8_t* p = RamRead(address, bytes);
    if (p == nullptr) return false;
    for (std::uint32_t i = 0u; i < bytes; ++i)
        if (p[i] != static_cast<std::uint8_t>(value >> (8u * (bytes - 1u - i)))) return false;
    return true;
}

bool GuestMemory::KeepForGx(std::uint32_t block, std::uint32_t epoch) noexcept
{
    if (!gx_kept_) return false;
    const std::uint32_t used = gx_kept_->used.load(std::memory_order_relaxed);
    GxKeptBlock* entry = nullptr;
    for (std::uint32_t i = 0u; i < used && entry == nullptr; ++i)
        if (static_cast<std::int32_t>(gx_kept_->entries[i].epoch - gx_guard_finished_) <= 0)
            entry = &gx_kept_->entries[i];
    if (entry == nullptr) {
        if (used == gx_kept_->entries.size()) return false;
        entry = &gx_kept_->entries[used];
    }
    std::array<std::uint8_t, 32> bytes{};
    if (!ReadContiguousMemoryBytes((block & 0x1FFFFFFFu) | 0x80000000u, bytes.data(), 32u))
        return false;
    const std::uint32_t change = entry->change.load(std::memory_order_relaxed);
    entry->change.store(change + 1u, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    entry->block = block & 0x1FFFFFFFu;
    entry->epoch = epoch;
    entry->bytes = bytes;
    entry->change.store(change + 2u, std::memory_order_release);
    if (entry == &gx_kept_->entries[used < 64u ? used : 63u] && used < 64u)
        gx_kept_->used.store(used + 1u, std::memory_order_release);
    // Visible to the other core before the store that follows.
    std::atomic_thread_fence(std::memory_order_seq_cst);
    ++gx_guard_kept_;
    return true;
}

void GuestMemory::PatchForGxSlow(std::uint32_t address, std::uint8_t* bytes,
                                 std::size_t length, std::uint32_t epoch) const noexcept
{
    const std::uint32_t begin = address & 0x1FFFFFFFu;
    const std::uint32_t end = begin + static_cast<std::uint32_t>(length);
    const std::uint32_t used = gx_kept_->used.load(std::memory_order_acquire);
    // Of several versions of a block the oldest that is new enough counts, so
    // apply the newest first: write in order of falling epoch.
    std::uint32_t limit = 0x7FFFFFFFu;
    for (;;) {
        std::uint32_t best = 0u;
        bool found = false;
        // All entries of one epoch are applied in a pass of their own.
        for (std::uint32_t i = 0u; i < used; ++i) {
            const GxKeptBlock& entry = gx_kept_->entries[i];
            const std::uint32_t change = entry.change.load(std::memory_order_acquire);
            if ((change & 1u) != 0u) continue; // its store has not happened yet
            const std::uint32_t at = entry.block, ahead = entry.epoch - epoch;
            if (ahead >= limit || at >= end || at + 32u <= begin) continue;
            if (found && ahead <= best) continue;
            std::atomic_thread_fence(std::memory_order_acquire);
            if (entry.change.load(std::memory_order_relaxed) != change) {
                --i; // rewritten meanwhile: look again
                continue;
            }
            found = true;
            best = ahead;
        }
        if (!found) return;
        // Everything with this epoch.
        for (std::uint32_t i = 0u; i < used; ++i) {
            const GxKeptBlock& entry = gx_kept_->entries[i];
            const std::uint32_t change = entry.change.load(std::memory_order_acquire);
            if ((change & 1u) != 0u || entry.epoch - epoch != best || entry.block >= end ||
                entry.block + 32u <= begin)
                continue;
            const auto copy = entry.bytes;
            const std::uint32_t at = entry.block;
            std::atomic_thread_fence(std::memory_order_acquire);
            if (entry.change.load(std::memory_order_relaxed) != change) continue;
            for (std::uint32_t n = 0u; n < 32u; ++n)
                if (at + n >= begin && at + n < end) bytes[at + n - begin] = copy[n];
        }
        limit = best;
    }
}

void GuestMemory::WaitForGxSlow(std::uint32_t address, std::size_t length) noexcept
{
    if (gx_lines_.empty() || length == 0u) return;
    const std::uint32_t last = address + static_cast<std::uint32_t>(length) - 1u;
    for (std::uint32_t at = address;;) {
        const std::uint32_t line = GxLine(at);
        if (line == kNoGxLine) return;
        const std::uint32_t end = std::min(last, at | (DirectLines::kBytes - 1u));
        GxGuardLine& guard = gx_lines_[line];
        if (static_cast<std::int32_t>(guard.epoch - gx_guard_finished_) > 0) {
            std::uint32_t hit = guard.blocks & GxBlocks(at, end);
            // A small store keeps the old contents for the picture being drawn.
            // The game may then use the block as it likes.
            for (std::uint32_t kept = 0u; hit != 0u && length <= 64u && kept < 3u; ++kept) {
                const std::uint32_t bit = hit & (0u - hit);
                std::uint32_t number = 0u;
                while ((bit >> number) != 1u) ++number;
                if (!KeepForGx((at & ~(DirectLines::kBytes - 1u)) + number * 32u, guard.epoch))
                    break;
                guard.blocks &= ~bit;
                hit &= ~bit;
            }
            if (hit != 0u) {
                ++gx_guard_waits_;
                GxFinished(gx_wait_(gx_wait_context_, guard.epoch));
            }
        }
        if (end == last) return;
        at = end + 1u;
    }
}

bool GuestMemory::ReadContiguousMemoryBytes(
    std::uint32_t address, std::uint8_t* destination,
    std::size_t length) const noexcept
{
    if (destination == nullptr && length != 0u) return false;
    if (!IsContiguousMemoryRange(address, length)) return false;

    std::uint64_t cursor = address;
    std::size_t copied = 0u;
    const std::uint64_t end = static_cast<std::uint64_t>(address) + length;
    while (cursor < end) {
        const MemoryRegion* region = Find(
            static_cast<std::uint32_t>(cursor), 1u);
        if (region == nullptr) return false;
        const std::size_t chunk = static_cast<std::size_t>(
            std::min(end, region->end()) - cursor);
        const std::size_t offset =
            static_cast<std::size_t>(cursor - region->base);
        if (!region->bytes.ReadBytes(offset, destination + copied, chunk))
            return false;
        cursor += chunk;
        copied += chunk;
    }
    return true;
}

bool GuestMemory::WriteContiguousMemoryBytes(
    std::uint32_t address, const std::uint8_t* source,
    std::size_t length) noexcept
{
    if (source == nullptr && length != 0u) return false;
    if (!IsContiguousMemoryRange(address, length)) return false;
    WaitForGx(address, length);

    // Allocate/detach all sparse pages before changing guest bytes so a failed
    // cross-region store cannot leave a partially committed value.
    std::uint64_t cursor = address;
    const std::uint64_t end = static_cast<std::uint64_t>(address) + length;
    while (cursor < end) {
        MemoryRegion* region = Find(static_cast<std::uint32_t>(cursor), 1u);
        if (region == nullptr) return false;
        const std::size_t chunk = static_cast<std::size_t>(
            std::min(end, region->end()) - cursor);
        const std::size_t offset =
            static_cast<std::size_t>(cursor - region->base);
        if (!region->bytes.PrepareWritableRange(offset, chunk)) return false;
        cursor += chunk;
    }

    cursor = address;
    std::size_t copied = 0u;
    while (cursor < end) {
        MemoryRegion* region = Find(static_cast<std::uint32_t>(cursor), 1u);
        if (region == nullptr) return false;
        const std::size_t chunk = static_cast<std::size_t>(
            std::min(end, region->end()) - cursor);
        const std::size_t offset =
            static_cast<std::size_t>(cursor - region->base);
        if (!region->bytes.WriteBytes(offset, source + copied, chunk))
            return false;
        cursor += chunk;
        copied += chunk;
    }
    return true;
}

bool GuestMemory::ZeroContiguousMemoryBytes(
    std::uint32_t address, std::size_t length) noexcept
{
    if (!IsContiguousMemoryRange(address, length)) return false;
    WaitForGx(address, length);

    // Preserve sparse zero pages: only detach pages which already contain data.
    std::uint64_t cursor = address;
    const std::uint64_t end = static_cast<std::uint64_t>(address) + length;
    while (cursor < end) {
        MemoryRegion* region = Find(static_cast<std::uint32_t>(cursor), 1u);
        if (region == nullptr) return false;
        const std::size_t chunk = static_cast<std::size_t>(
            std::min(end, region->end()) - cursor);
        const std::size_t offset =
            static_cast<std::size_t>(cursor - region->base);
        if (!region->bytes.PrepareZeroRange(offset, chunk)) return false;
        cursor += chunk;
    }

    cursor = address;
    while (cursor < end) {
        MemoryRegion* region = Find(static_cast<std::uint32_t>(cursor), 1u);
        if (region == nullptr) return false;
        const std::size_t chunk = static_cast<std::size_t>(
            std::min(end, region->end()) - cursor);
        const std::size_t offset =
            static_cast<std::size_t>(cursor - region->base);
        if (!region->bytes.ZeroRange(offset, chunk)) return false;
        cursor += chunk;
    }
    return true;
}

namespace {
constexpr std::uint32_t kWiiIpcPpcMsg = 0xCD000000u;
constexpr std::uint32_t kWiiIpcPpcCtrl = 0xCD000004u;
constexpr std::uint32_t kWiiIpcArmMsg = 0xCD000008u;
constexpr std::uint32_t kWiiIpcPpcIrqFlag = 0xCD000030u;
constexpr std::uint32_t kWiiIpcPpcIrqMask = 0xCD000034u;
constexpr std::uint32_t kWiiIpcPpcIrqBit = 1u << 30; // Hollywood IRQ 30
constexpr std::uint32_t kPiIntCause = 0xCC003000u;
constexpr std::uint32_t kPiIntMask = 0xCC003004u;
constexpr std::uint32_t kPiWiiSi = 1u << 3;       // PI SI interrupt source
constexpr std::uint32_t kPiWiiDsp = 1u << 6;      // PI DSP interrupt source
constexpr std::uint32_t kPiWiiVi = 1u << 8;       // PI VI interrupt source
constexpr std::uint32_t kPiWiiPeToken = 1u << 9;  // PI PE token source
constexpr std::uint32_t kPiWiiPeFinish = 1u << 10; // PI PE finish source
constexpr std::uint32_t kPiWiiIpc = 0x00004000u; // PI external interrupt source
constexpr std::uint32_t kWiiViBase = 0xCC002000u;
constexpr std::uint32_t kWiiAiControl = 0xCD006C00u;
constexpr std::uint32_t kWiiAiSampleCount = 0xCD006C08u;
constexpr std::uint32_t kAiPlay = 0x01u;
constexpr std::uint32_t kAiRate48k = 0x02u;
constexpr std::uint32_t kAiInterrupt = 0x08u;
constexpr std::uint32_t kAiSampleCountReset = 0x20u;
constexpr std::uint64_t kWiiTimebaseHz = 60750000u;
constexpr std::uint32_t kWiiViVCount = kWiiViBase + 0x2Cu;
constexpr std::uint32_t kWiiViDiBase = kWiiViBase + 0x30u;
constexpr std::uint32_t kWiiDspControlStatus = 0xCC00500Au;
// Pixel Engine PE_ISR (PE register 5, 0xCC00100A). Bits 0/1 enable the PE token
// and PE finish interrupts; bits 2/3 are the corresponding status flags and
// are acknowledged by writing one (retail __GXPEInit writes |= 0xF).
constexpr std::uint32_t kWiiPeIsr = 0xCC00100Au;
constexpr std::uint16_t kWiiPeIsrEnableMask = 0x0003u;
constexpr std::uint16_t kWiiPeIsrStatusMask = 0x000Cu;
constexpr std::uint16_t kWiiPeTokenEnable = 0x0001u;
constexpr std::uint16_t kWiiPeFinishEnable = 0x0002u;
constexpr std::uint16_t kWiiPeTokenStatus = 0x0004u;
constexpr std::uint16_t kWiiPeFinishStatus = 0x0008u;
constexpr std::uint32_t kWiiPeTokenValue = 0xCC00100Eu;
constexpr std::uint16_t kWiiDspAidInt = 0x0008u;
constexpr std::uint16_t kWiiDspAidIntMask = 0x0010u;
constexpr std::uint16_t kWiiDspArInt = 0x0020u;
constexpr std::uint16_t kWiiDspArIntMask = 0x0040u;
constexpr std::uint16_t kWiiDspDspInt = 0x0080u;
constexpr std::uint16_t kWiiDspDspIntMask = 0x0100u;
constexpr std::uint16_t kWiiViStatus = 0x8000u;
constexpr std::uint16_t kWiiViEnable = 0x1000u;
constexpr std::uint64_t kWiiNtscFrameUnits = 60750000ull;
constexpr std::uint32_t kWiiNtscFrameNumerator = 1001u;
constexpr std::uint32_t kWiiNtscLines = 525u;
// DR-151: 525 lines are one progressive picture (59.94 a second) but two
// interlaced fields (29.97 pairs a second), with a retrace interrupt in each.
// Counting them at 59.94 in both modes gave an interlaced game 120 a second.
constexpr std::uint32_t kWiiViControl = 0xCC002000u; // timing, then control
constexpr std::uint32_t kWiiViProgressive = 0x0004u;
constexpr std::uint32_t kWiiSiComcsr = 0xCD006434u;
constexpr std::uint32_t kSiTcint = 1u << 31;
constexpr std::uint32_t kSiTcintMask = 1u << 30;
constexpr std::uint32_t kSiRdstint = 1u << 28;
constexpr std::uint32_t kSiRdstintMask = 1u << 27;
constexpr std::uint32_t kIpcX1 = 1u << 0;
constexpr std::uint32_t kIpcY2 = 1u << 1;
constexpr std::uint32_t kIpcY1 = 1u << 2;
constexpr std::uint32_t kIpcX2 = 1u << 3;
constexpr std::uint32_t kIpcIY1 = 1u << 4;
constexpr std::uint32_t kIpcIY2 = 1u << 5;
constexpr std::uint32_t kIpcPpcWritable = kIpcX1 | kIpcX2 | kIpcIY1 | kIpcIY2;
constexpr std::uint32_t kIpcPpcWriteOneToClear = kIpcY1 | kIpcY2;

std::uint32_t ReadBe32(const MemoryRegion* region,
                       std::uint32_t address) noexcept
{
    if (!region || address < region->base ||
        static_cast<std::uint64_t>(address) + 4u > region->end())
        return 0u;
    const std::size_t at = address - region->base;
    if (const std::uint8_t* p = region->bytes.DirectRead(at, 4u))
        return (static_cast<std::uint32_t>(p[0]) << 24) |
               (static_cast<std::uint32_t>(p[1]) << 16) |
               (static_cast<std::uint32_t>(p[2]) << 8) | p[3];
    return (static_cast<std::uint32_t>(region->bytes[at]) << 24) |
           (static_cast<std::uint32_t>(region->bytes[at + 1]) << 16) |
           (static_cast<std::uint32_t>(region->bytes[at + 2]) << 8) |
           region->bytes[at + 3];
}

void WriteBe32(MemoryRegion* region, std::uint32_t address,
               std::uint32_t value) noexcept
{
    if (!region || address < region->base ||
        static_cast<std::uint64_t>(address) + 4u > region->end())
        return;
    const std::size_t at = address - region->base;
    region->bytes[at] = static_cast<std::uint8_t>(value >> 24);
    region->bytes[at + 1] = static_cast<std::uint8_t>(value >> 16);
    region->bytes[at + 2] = static_cast<std::uint8_t>(value >> 8);
    region->bytes[at + 3] = static_cast<std::uint8_t>(value);
}
} // namespace

namespace {
std::atomic_flag busy = ATOMIC_FLAG_INIT;
} // namespace

bool GuestBytes::EnsureWritablePage(std::size_t page_index) noexcept
{
    if (!sparse_ || page_index >= pages_.size()) return false;
    // Version 3.0: texture copies are written by the core that draws while the
    // game runs, so two threads can come here for one page.
    if (pages_[page_index] && pages_[page_index].use_count() == 1) return true;
    struct Guard {
        Guard() noexcept { while (busy.test_and_set(std::memory_order_acquire)) {} }
        ~Guard() { busy.clear(std::memory_order_release); }
    };
    const Guard guard;
    try {
        auto& page = pages_[page_index];
        if (!page) {
            auto fresh = std::make_shared<Page>();
            std::atomic_thread_fence(std::memory_order_release);
            page = std::move(fresh);
        }
        else if (!page.unique()) page = std::make_shared<Page>(*page);
        return true;
    } catch (...) {
        return false;
    }
}

std::uint32_t GuestMemory::ReadRawMmio32(std::uint32_t address) const noexcept
{
    auto& line = device_lines_.lines[((address >> 2u) ^ (address >> 10u)) & 63u];
    const std::uint8_t* p = line.host;
    if (line.tag != address || p == nullptr) {
        const std::uint32_t canonical = CanonicalizeHollywoodMirrorAddress(address);
        const MemoryRegion* region = Find(canonical, 4u);
        if (region == nullptr || region->kind != RegionKind::Mmio) return 0u;
        const std::size_t at = canonical - region->base;
        p = region->bytes.DirectRead(at, 4u);
        if (p == nullptr) {
            // Registers nobody wrote have no page yet: give them one, of zeros,
            // so that this is found the short way from now on.
            (void)const_cast<MemoryRegion*>(region)->bytes.PrepareWritableRange(at, 4u);
            p = region->bytes.DirectRead(at, 4u);
        }
        if (p == nullptr) return ReadBe32(region, canonical);
        line = {address, p};
    }
    return (static_cast<std::uint32_t>(p[0]) << 24u) |
           (static_cast<std::uint32_t>(p[1]) << 16u) |
           (static_cast<std::uint32_t>(p[2]) << 8u) | p[3];
}

void GuestMemory::WriteRawMmio32(std::uint32_t address,
                                 std::uint32_t value) noexcept
{
    address = CanonicalizeHollywoodMirrorAddress(address);
    MemoryRegion* region = Find(address, 4u);
    if (region && region->kind == RegionKind::Mmio)
        WriteBe32(region, address, value);
}

void GuestMemory::WriteRawMmio16(std::uint32_t address, std::uint16_t value) noexcept
{
    address = CanonicalizeHollywoodMirrorAddress(address);
    MemoryRegion* region = Find(address, 2u);
    if (!region || region->kind != RegionKind::Mmio) return;
    const std::size_t at = address - region->base;
    region->bytes[at] = static_cast<std::uint8_t>(value >> 8u);
    region->bytes[at + 1u] = static_cast<std::uint8_t>(value);
}

// Wii DSP ARAM DMA runs against MEM2 on Wii. The DMA address registers are
// 26-bit physical offsets; the ARAM-side window is the 64 MiB EXRAM/MEM2
// window already mapped by NativeRuntimeSession at 0x90000000. For the MM9
// boot sequence this copies the 32-byte DSP bootstrap payload from physical
// MEM1 0x01000000 into the start of MEM2, then raises ARINT (CSR bit 5).
void GuestMemory::StartWiiAramDma() noexcept
{
    constexpr std::uint32_t kMmAddr = 0xCC005020u;
    constexpr std::uint32_t kArAddr = 0xCC005024u;
    constexpr std::uint32_t kCount = 0xCC005028u;
    constexpr std::uint32_t kDspCsr = 0xCC00500Au;
    constexpr std::uint32_t kDmaState = 0x0200u;
    constexpr std::uint32_t kDirectionAramToMemory = 0x80000000u;
    constexpr std::uint32_t kAddressMask = 0x03FFFFFFu;
    constexpr std::uint32_t kLengthMask = 0x03FFFFE0u;
    constexpr std::uint32_t kWiiMem2Base = 0x90000000u;
    constexpr std::uint32_t kWiiMem2Size = 0x04000000u;

    const std::uint32_t mm_address = ReadRawMmio32(kMmAddr) & kAddressMask;
    const std::uint32_t ar_address = ReadRawMmio32(kArAddr) & kAddressMask;
    const std::uint32_t count_register = ReadRawMmio32(kCount);
    const std::uint32_t length = count_register & kLengthMask;
    const bool aram_to_memory =
        (count_register & kDirectionAramToMemory) != 0u;

    if (length == 0u || length > kWiiMem2Size ||
        ar_address > kWiiMem2Size - length) {
        std::fprintf(stderr,
                     "MM9_ARAM_DMA_REJECT mm=0x%08x ar=0x%08x len=0x%08x\n",
                     static_cast<unsigned>(mm_address),
                     static_cast<unsigned>(ar_address),
                     static_cast<unsigned>(length));
        return;
    }

    const std::uint32_t aram_window_address = kWiiMem2Base + ar_address;
    const std::uint32_t source = aram_to_memory
        ? aram_window_address : mm_address;
    const std::uint32_t destination = aram_to_memory
        ? mm_address : aram_window_address;
    if (!IsMappedRange(source, length) || !IsMappedRange(destination, length)) {
        std::fprintf(stderr,
                     "MM9_ARAM_DMA_UNMAPPED src=0x%08x dst=0x%08x len=0x%08x\n",
                     static_cast<unsigned>(source),
                     static_cast<unsigned>(destination),
                     static_cast<unsigned>(length));
        return;
    }

    std::uint16_t csr = 0u;
    (void)Read16(kDspCsr, csr);
    WriteRawMmio16(kDspCsr, static_cast<std::uint16_t>(csr | kDmaState));

    // A 32-byte granularity is enforced by CNT_L's 0xffe0 write mask.
    // Perform the data movement synchronously; this is sufficient for the
    // guest's boot-time busy-poll and keeps completion deterministic.
    std::uint8_t byte = 0u;
    bool copied = true;
    for (std::uint32_t offset = 0u; offset < length; ++offset) {
        if (!Read8(source + offset, byte) ||
            !Write8(destination + offset, byte)) {
            copied = false;
            break;
        }
    }

    csr = static_cast<std::uint16_t>(csr & ~kDmaState);
    WriteRawMmio16(kDspCsr, csr);
    if (!copied) {
        std::fprintf(stderr,
                     "MM9_ARAM_DMA_COPY_FAILED src=0x%08x dst=0x%08x len=0x%08x\n",
                     static_cast<unsigned>(source),
                     static_cast<unsigned>(destination),
                     static_cast<unsigned>(length));
        return;
    }

    // The hardware advances both address counters and consumes the transfer
    // length as 32-byte units complete. Reflect the final register state so a
    // later guest read observes the completed DMA rather than the launch args.
    WriteRawMmio32(kMmAddr, (mm_address + length) & kAddressMask);
    WriteRawMmio32(kArAddr, (ar_address + length) & kAddressMask);
    WriteRawMmio32(kCount, count_register & kDirectionAramToMemory);

    wii_dsp_aram_irq_latched_ = true;
    std::fprintf(stderr,
                 "MM9_ARAM_DMA_COMPLETE dir=%s mm=0x%08x ar=0x%08x len=0x%08x ARINT=1\n",
                 aram_to_memory ? "ARAM_TO_MEM" : "MEM_TO_ARAM",
                 static_cast<unsigned>(mm_address),
                 static_cast<unsigned>(ar_address),
                 static_cast<unsigned>(length));
}

bool GuestMemory::WiiIpcPpcInterruptSourceActive() const noexcept
{
    return (ReadRawMmio32(kWiiIpcPpcIrqFlag) &
            ReadRawMmio32(kWiiIpcPpcIrqMask) & kWiiIpcPpcIrqBit) != 0u;
}

bool GuestMemory::WiiSiInterruptSourceActive() const noexcept
{
    const std::uint32_t csr = ReadRawMmio32(kWiiSiComcsr);
    const bool transfer_complete =
        (csr & (kSiTcint | kSiTcintMask)) == (kSiTcint | kSiTcintMask);
    const bool read_status_ready =
        (csr & (kSiRdstint | kSiRdstintMask)) == (kSiRdstint | kSiRdstintMask);
    return transfer_complete || read_status_ready;
}

bool GuestMemory::WiiSiInterruptPending() const noexcept
{
    return WiiSiInterruptSourceActive() &&
           (ReadRawMmio32(kPiIntMask) & kPiWiiSi) != 0u;
}

bool GuestMemory::WiiVideoInterruptSourceActive() const noexcept
{
    constexpr std::uint32_t kBoth =
        static_cast<std::uint32_t>(kWiiViStatus | kWiiViEnable) << 16u;
    for (std::uint32_t i = 0u; i < 4u; ++i)
        if ((ReadRawMmio32(kWiiViDiBase + i * 4u) & kBoth) == kBoth) return true;
    return false;
}

bool GuestMemory::WiiDspInterruptSourceActive() const noexcept
{
    const MemoryRegion* region = Find(kWiiDspControlStatus, 2u);
    if (!region || region->kind != RegionKind::Mmio) return false;
    const std::size_t at = kWiiDspControlStatus - region->base;
    const std::uint16_t control = static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(region->bytes[at]) << 8u) |
        region->bytes[at + 1u]);
    const bool aid = wii_dsp_aid_irq_latched_ &&
                     (control & kWiiDspAidIntMask) != 0u;
    const bool dsp = wii_dsp_mail_irq_latched_ &&
                     (control & kWiiDspDspIntMask) != 0u;
    const bool ar = wii_dsp_aram_irq_latched_ &&
                    (control & kWiiDspArIntMask) != 0u;
    return aid || dsp || ar;
}

void GuestMemory::SignalWiiPeFinish() noexcept
{
    const std::uint32_t isr = ReadRawMmio32(kWiiPeIsr - 2u) & 0xFFFFu;
    WriteRawMmio16(kWiiPeIsr,
                   static_cast<std::uint16_t>(isr | kWiiPeFinishStatus));
}

void GuestMemory::SignalWiiPeToken(std::uint16_t token, bool interrupt) noexcept
{
    WriteRawMmio16(kWiiPeTokenValue, token);
    if (!interrupt) return;
    const std::uint32_t isr = ReadRawMmio32(kWiiPeIsr - 2u) & 0xFFFFu;
    WriteRawMmio16(kWiiPeIsr,
                   static_cast<std::uint16_t>(isr | kWiiPeTokenStatus));
}

std::uint32_t GuestMemory::WiiPeInterruptSources() const noexcept
{
    // PE_ISR is the low half of the word at 0xCC001008.
    const std::uint32_t isr = ReadRawMmio32(kWiiPeIsr - 2u);
    std::uint32_t sources = 0u;
    if ((isr & kWiiPeTokenEnable) != 0u && (isr & kWiiPeTokenStatus) != 0u)
        sources |= kPiWiiPeToken;
    if ((isr & kWiiPeFinishEnable) != 0u && (isr & kWiiPeFinishStatus) != 0u)
        sources |= kPiWiiPeFinish;
    return sources;
}

bool GuestMemory::WiiAnyInterruptPending() const noexcept
{
    const std::uint32_t mask = ReadRawMmio32(kPiIntMask);
    if (mask == 0u) return false;
    return ((mask & kPiWiiIpc) != 0u && WiiIpcPpcInterruptSourceActive()) ||
           ((mask & kPiWiiSi) != 0u && WiiSiInterruptSourceActive()) ||
           ((mask & kPiWiiVi) != 0u && WiiVideoInterruptSourceActive()) ||
           ((mask & kPiWiiDsp) != 0u &&
            (wii_dsp_aid_irq_latched_ || wii_dsp_mail_irq_latched_ ||
             wii_dsp_aram_irq_latched_) && WiiDspInterruptSourceActive()) ||
           ((mask & (kPiWiiPeToken | kPiWiiPeFinish)) != 0u &&
            (WiiPeInterruptSources() & mask) != 0u);
}

bool GuestMemory::WiiPeInterruptPending() const noexcept
{
    return (WiiPeInterruptSources() & ReadRawMmio32(kPiIntMask)) != 0u;
}

bool GuestMemory::WiiVideoInterruptPending() const noexcept
{
    return WiiVideoInterruptSourceActive() &&
           (ReadRawMmio32(kPiIntMask) & kPiWiiVi) != 0u;
}

bool GuestMemory::WiiDspInterruptPending() const noexcept
{
    return WiiDspInterruptSourceActive() &&
           (ReadRawMmio32(kPiIntMask) & kPiWiiDsp) != 0u;
}

void GuestMemory::SetWiiDspAidInterrupt() noexcept
{
    wii_dsp_aid_irq_latched_ = true;
}

void GuestMemory::SetWiiDspMailInterrupt(bool pending) noexcept
{
    wii_dsp_mail_irq_latched_ = pending;
}

void GuestMemory::LatchWiiViLine(std::uint16_t line) noexcept
{
    for (std::uint32_t i = 0; i < 4u; ++i) {
        const std::uint32_t address = kWiiViDiBase + i * 4u;
        const std::uint16_t value = static_cast<std::uint16_t>(ReadRawMmio32(address) >> 16u);
        const std::uint16_t compare = value & 0x03FFu;
        if ((value & kWiiViEnable) != 0u && compare == line)
            WriteRawMmio16(address, static_cast<std::uint16_t>(value | kWiiViStatus));
    }
}

void GuestMemory::AdvanceWiiAiTimebase(
    std::uint32_t elapsed_timebase_ticks) noexcept
{
    const std::uint32_t control = ReadRawMmio32(kWiiAiControl);
    if ((control & kAiPlay) == 0u) return;
    // AISFR selects the streaming sample rate: 0 = 32 kHz, 1 = 48 kHz.
    const std::uint64_t rate = (control & kAiRate48k) != 0u ? 48000u : 32000u;
    wii_ai_phase_units_ += elapsed_timebase_ticks * rate;
    if (wii_ai_phase_units_ < kWiiTimebaseHz) return; // no whole sample yet
    const std::uint32_t samples =
        static_cast<std::uint32_t>(wii_ai_phase_units_ / kWiiTimebaseHz);
    wii_ai_phase_units_ %= kWiiTimebaseHz;
    if (samples != 0u) {
        WriteRawMmio32(kWiiAiSampleCount,
                       ReadRawMmio32(kWiiAiSampleCount) + samples);
    }
}

void GuestMemory::AdvanceWiiVideoTimebase(
    std::uint32_t elapsed_timebase_ticks) noexcept
{
    if (elapsed_timebase_ticks == 0u) return;
    const std::uint32_t units_per_tick =
        (ReadRawMmio32(kWiiViControl) & kWiiViProgressive) != 0u ? 60000u : 30000u;
    // DR-143: most steps stay inside one scanline. The current line is
    // floor(phase * lines / frame), so a comparison replaces two 64-bit
    // software divisions on ARMv6K.
    {
        constexpr std::uint64_t kUnitsPerFrame =
            static_cast<std::uint64_t>(kWiiNtscFrameUnits) * kWiiNtscFrameNumerator;
        const std::uint64_t phase = wii_vi_phase_units_ +
            static_cast<std::uint64_t>(elapsed_timebase_ticks) * units_per_tick;
        if (phase < kUnitsPerFrame &&
            phase * kWiiNtscLines <
                (static_cast<std::uint64_t>(wii_vi_current_line_) + 1u) *
                    kUnitsPerFrame) {
            wii_vi_phase_units_ = phase;
            return;
        }
    }
    constexpr std::uint64_t kFrameUnits =
        static_cast<std::uint64_t>(kWiiNtscFrameUnits) * kWiiNtscFrameNumerator;
    std::uint64_t remaining_units =
        static_cast<std::uint64_t>(elapsed_timebase_ticks) * units_per_tick;
    while (remaining_units != 0u) {
        const std::uint64_t to_frame = kFrameUnits - wii_vi_phase_units_;
        const std::uint64_t step = remaining_units < to_frame ? remaining_units : to_frame;
        const std::uint64_t old_phase = wii_vi_phase_units_;
        const std::uint64_t new_phase = old_phase + step;
        const std::uint16_t old_line = static_cast<std::uint16_t>(
            (old_phase * kWiiNtscLines) / kFrameUnits);
        const std::uint16_t new_line = static_cast<std::uint16_t>(
            (new_phase * kWiiNtscLines) / kFrameUnits);
        for (std::uint16_t line = static_cast<std::uint16_t>(old_line + 1u);
             line <= new_line && line < kWiiNtscLines; ++line)
            LatchWiiViLine(line);
        remaining_units -= step;
        if (new_phase >= kFrameUnits) {
            wii_vi_phase_units_ = 0u;
            ++wii_vi_frame_count_;
            LatchWiiViLine(0u);
            wii_vi_current_line_ = 0u;
        } else {
            wii_vi_phase_units_ = new_phase;
            wii_vi_current_line_ = new_line;
        }
    }
}

void GuestMemory::RefreshWiiIpcInterrupt() noexcept
{
    const std::uint32_t ctrl = ReadRawMmio32(kWiiIpcPpcCtrl);
    const bool y1_irq = (ctrl & (kIpcY1 | kIpcIY1)) == (kIpcY1 | kIpcIY1);
    const bool y2_irq = (ctrl & (kIpcY2 | kIpcIY2)) == (kIpcY2 | kIpcIY2);
    if (y1_irq || y2_irq) {
        const std::uint32_t flags = ReadRawMmio32(kWiiIpcPpcIrqFlag);
        WriteRawMmio32(kWiiIpcPpcIrqFlag, flags | kWiiIpcPpcIrqBit);
    }
}

bool GuestMemory::TakeWiiIpcRequest(std::uint32_t& request_address) noexcept
{
    const std::uint32_t ctrl = ReadRawMmio32(kWiiIpcPpcCtrl);
    if ((ctrl & kIpcX1) == 0u || wii_ipc_request_claimed_)
        return false;
    request_address = ReadRawMmio32(kWiiIpcPpcMsg);
    wii_ipc_request_claimed_ = true;
    return true;
}

bool GuestMemory::AcknowledgeWiiIpcRequest() noexcept
{
    std::uint32_t ctrl = ReadRawMmio32(kWiiIpcPpcCtrl);
    if ((ctrl & kIpcX1) == 0u)
        return false;
    ctrl = (ctrl & ~kIpcX1) | kIpcY2;
    WriteRawMmio32(kWiiIpcPpcCtrl, ctrl);
    wii_ipc_request_claimed_ = false;
    RefreshWiiIpcInterrupt();
    return true;
}

bool GuestMemory::PostWiiIpcReply(std::uint32_t reply_address) noexcept
{
    const MemoryRegion* arm_msg = Find(kWiiIpcArmMsg, 4u);
    const MemoryRegion* ppc_ctrl = Find(kWiiIpcPpcCtrl, 4u);
    if (arm_msg == nullptr || ppc_ctrl == nullptr ||
        arm_msg->kind != RegionKind::Mmio || ppc_ctrl->kind != RegionKind::Mmio)
        return false;
    WriteRawMmio32(kWiiIpcArmMsg, reply_address);
    const std::uint32_t ctrl = ReadRawMmio32(kWiiIpcPpcCtrl) | kIpcY1;
    WriteRawMmio32(kWiiIpcPpcCtrl, ctrl);
    RefreshWiiIpcInterrupt();
    return true;
}

bool GuestMemory::WiiIpcInterruptPending() const noexcept
{
    const std::uint32_t pi_mask = ReadRawMmio32(kPiIntMask);
    return WiiIpcPpcInterruptSourceActive() && (pi_mask & kPiWiiIpc) != 0u;
}

void GuestMemory::RecordExiWrite(std::uint32_t address,
                                 std::uint32_t value) const noexcept
{
    if (address < 0xCD006800u || address >= 0xCD006840u)
        return;
    exi_write_trace_[exi_write_next_] = ExiMmioWrite{address, value};
    exi_write_next_ = (exi_write_next_ + 1u) % kExiWriteTraceCapacity;
    if (exi_write_count_ < kExiWriteTraceCapacity)
        ++exi_write_count_;
}

std::size_t GuestMemory::CopyRecentExiWrites(
    ExiMmioWrite* destination, std::size_t capacity) const noexcept
{
    if (destination == nullptr || capacity == 0u)
        return 0u;
    const std::size_t count = exi_write_count_ < capacity
        ? exi_write_count_ : capacity;
    const std::size_t first =
        (exi_write_next_ + kExiWriteTraceCapacity - count) %
        kExiWriteTraceCapacity;
    for (std::size_t i = 0; i < count; ++i)
        destination[i] = exi_write_trace_[(first + i) % kExiWriteTraceCapacity];
    return count;
}

void GuestMemory::RecordExiAccess(std::uint32_t guest_pc,
                                  const std::uint32_t* gpr,
                                  std::uint32_t lr, bool write,
                                  std::uint32_t address,
                                  std::uint32_t value) const noexcept
{
    constexpr std::uint32_t kExiBase = 0xCD006800u;
    constexpr std::uint32_t kExiBankSize = 0x40u;
    constexpr std::uint32_t kExiChannelStride = 0x14u;
    if (address < kExiBase || address >= kExiBase + kExiBankSize)
        return;

    const std::uint32_t channel = (address - kExiBase) / kExiChannelStride;
    if (channel >= 3u) return;
    const std::uint32_t channel_base = kExiBase + channel * kExiChannelStride;
    ExiMmioAccess event{};
    event.guest_pc = guest_pc;
    event.address = address;
    event.value = value;
    event.write = write;
    event.lr = lr;
    if (gpr != nullptr) {
        for (std::size_t i = 0; i < event.gpr.size(); ++i)
            event.gpr[i] = gpr[i];

        // EXIImm's EABI buffer argument is passed in r4. Capture its first
        // big-endian word when it points into mapped guest memory.
        event.buffer_address = gpr[4];
        if (event.buffer_address != 0u)
            event.buffer_word_valid = Read32(event.buffer_address, event.buffer_word);

        // Also sample two words in the current stack frame. This is diagnostic
        // only and deliberately performs reads, never writes, to guest memory.
        if (gpr[1] <= 0xFFFFFFF3u) {
            event.stack_address = gpr[1] + 8u;
            const bool first_ok = Read32(event.stack_address, event.stack_word0);
            const bool second_ok = Read32(event.stack_address + 4u, event.stack_word1);
            event.stack_words_valid = first_ok && second_ok;
        }
    }
    (void)Read32(channel_base, event.csr);
    (void)Read32(channel_base + 0x0Cu, event.cr);
    (void)Read32(channel_base + 0x10u, event.data);

    exi_access_trace_[exi_access_next_] = event;
    exi_access_next_ = (exi_access_next_ + 1u) % kExiAccessTraceCapacity;
    if (exi_access_count_ < kExiAccessTraceCapacity)
        ++exi_access_count_;
}

std::size_t GuestMemory::CopyRecentExiAccesses(
    ExiMmioAccess* destination, std::size_t capacity) const noexcept
{
    if (destination == nullptr || capacity == 0u) return 0u;
    const std::size_t count = exi_access_count_ < capacity
        ? exi_access_count_ : capacity;
    const std::size_t first =
        (exi_access_next_ + kExiAccessTraceCapacity - count) %
        kExiAccessTraceCapacity;
    for (std::size_t i = 0; i < count; ++i)
        destination[i] = exi_access_trace_[(first + i) % kExiAccessTraceCapacity];
    return count;
}

bool GuestMemory::Read8(std::uint32_t address, std::uint8_t& value) const noexcept
{
    if (const std::uint8_t* p = RamRead(address, 1u)) {
        value = p[0];
        return true;
    }
    std::uint32_t canonical = 0u;
    if (!CanonicalizeWiiMem1Address(address, 1u, canonical)) return false;

    canonical = CanonicalizeHollywoodMirrorAddress(canonical);
    const MemoryRegion* region = Find(canonical, 1);
    if (!region) return false;
    value = region->bytes[canonical - region->base];
    return true;
}

bool GuestMemory::Read16(std::uint32_t address, std::uint16_t& value) const noexcept
{
    if (const std::uint8_t* p = RamRead(address, 2u)) {
        value = static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8u) | p[1]);
        return true;
    }
    std::uint32_t canonical = 0u;
    if (!CanonicalizeWiiMem1Address(address, 2u, canonical)) return false;

    canonical = CanonicalizeHollywoodMirrorAddress(canonical);
    const MemoryRegion* region = Find(canonical, 2);
    if (!region) {
        std::uint8_t bytes[2]{};
        if (!ReadContiguousMemoryBytes(canonical, bytes, sizeof(bytes)))
            return false;
        value = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(bytes[0]) << 8u) | bytes[1]);
        return true;
    }
    if (region->kind == RegionKind::Mmio && canonical == kWiiViVCount) {
        value = wii_vi_current_line_;
        return true;
    }
    if (region->kind == RegionKind::Mmio && canonical == kWiiDspControlStatus) {
        const std::size_t at = canonical - region->base;
        value = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(region->bytes[at]) << 8u) |
            region->bytes[at + 1u]);
        if (wii_dsp_aid_irq_latched_) value |= kWiiDspAidInt;
        if (wii_dsp_aram_irq_latched_) value |= kWiiDspArInt;
        if (wii_dsp_mail_irq_latched_) value |= kWiiDspDspInt;
        return true;
    }

    // PATCH42: DSP boot-ROM mailbox reads
    // DSP_MBOX_OUT_H (0xCC005004) exposes bit 15 while a message is pending;
    // reading DSP_MBOX_OUT_L (0xCC005006) consumes it and clears that bit.
    constexpr std::uint32_t kDspMailboxOutHigh = 0xCC005004u;
    constexpr std::uint32_t kDspMailboxOutLow = 0xCC005006u;
    if (region->kind == RegionKind::Mmio && address == kDspMailboxOutHigh) {
        if (dsp_boot_mail_pending_) {
            value = static_cast<std::uint16_t>(dsp_boot_mail_ >> 16);
            // PATCH43: DSP mailbox diagnostics (first eight reads only).
            static unsigned dsp_mailbox_hi_trace_count = 0u;
            if (dsp_mailbox_hi_trace_count < 8u) {
                std::fprintf(stderr,
                             "MM9_DSP_MBOX_HI_READ index=%u pending=%u value=0x%04x mail=0x%08x\n",
                             dsp_mailbox_hi_trace_count,
                             1u,
                             static_cast<unsigned>(value),
                             static_cast<unsigned>(dsp_boot_mail_));
            }
            ++dsp_mailbox_hi_trace_count;
            return true;
        }
        if (wii_dsp_mail_read_sink_ != nullptr &&
            wii_dsp_mail_read_sink_(wii_dsp_mail_context_, canonical, value))
            return true;
        value = static_cast<std::uint16_t>(dsp_boot_mail_ >> 16);
        value = static_cast<std::uint16_t>(value & 0x7FFFu);
        return true;
    }
    if (region->kind == RegionKind::Mmio && address == kDspMailboxOutLow) {
        if (dsp_boot_mail_pending_) {
            value = static_cast<std::uint16_t>(dsp_boot_mail_);
            dsp_boot_mail_ &= 0x7FFFFFFFu;
            dsp_boot_mail_pending_ = false;
            return true;
        }
        if (wii_dsp_mail_read_sink_ != nullptr &&
            wii_dsp_mail_read_sink_(wii_dsp_mail_context_, canonical, value))
            return true;
        value = static_cast<std::uint16_t>(dsp_boot_mail_);
        return true;
    }
    if (region->kind == RegionKind::Mmio &&
        wii_dsp_mail_read_sink_ != nullptr &&
        wii_dsp_mail_read_sink_(wii_dsp_mail_context_, canonical, value)) {
        return true;
    }
    if (region->kind == RegionKind::Mmio &&
        wii_dsp_audio_read_sink_ != nullptr &&
        wii_dsp_audio_read_sink_(wii_dsp_audio_context_, canonical, value)) {
        return true;
    }
    const std::size_t at = canonical - region->base;
    value = (static_cast<std::uint16_t>(region->bytes[at]) << 8) |
            region->bytes[at + 1];
    return true;
}

bool GuestMemory::Read32(std::uint32_t address, std::uint32_t& value) const noexcept
{
    if (const std::uint8_t* p = RamRead(address, 4u)) {
        value = (static_cast<std::uint32_t>(p[0]) << 24u) |
                (static_cast<std::uint32_t>(p[1]) << 16u) |
                (static_cast<std::uint32_t>(p[2]) << 8u) | p[3];
        return true;
    }
    // DSP mailbox OUT is a 32-bit high/low pair. Route a word read through
    // the same halfword callbacks used by the PPC 16-bit access path so the
    // HLE can provide the pending mail and consume it on the low-half read.
    constexpr std::uint32_t kDspMailboxOutHigh = 0xCC005004u;
    if (address == kDspMailboxOutHigh) {
        std::uint16_t high = 0u;
        std::uint16_t low = 0u;
        if (!Read16(kDspMailboxOutHigh, high) ||
            !Read16(kDspMailboxOutHigh + 2u, low))
            return false;
        value = (static_cast<std::uint32_t>(high) << 16u) | low;
        return true;
    }

    std::uint32_t canonical = 0u;
    if (!CanonicalizeWiiMem1Address(address, 4u, canonical)) return false;

    canonical = CanonicalizeHollywoodMirrorAddress(canonical);
    const MemoryRegion* region = Find(canonical, 4);
    if (!region) {
        std::uint8_t bytes[4]{};
        if (!ReadContiguousMemoryBytes(canonical, bytes, sizeof(bytes)))
            return false;
        value = (static_cast<std::uint32_t>(bytes[0]) << 24u) |
                (static_cast<std::uint32_t>(bytes[1]) << 16u) |
                (static_cast<std::uint32_t>(bytes[2]) << 8u) |
                static_cast<std::uint32_t>(bytes[3]);
        return true;
    }
    value = ReadBe32(region, canonical);
    if (region->kind == RegionKind::Mmio && canonical == kPiIntCause) {
        // PI source bits are derived from their device status registers.
        // The cause register reports asserted sources independently of the
        // PI mask; the mask controls delivery to the PPC external interrupt.
        if (WiiIpcPpcInterruptSourceActive())
            value |= kPiWiiIpc;
        else
            value &= ~kPiWiiIpc;
        if (WiiSiInterruptSourceActive())
            value |= kPiWiiSi;
        else
            value &= ~kPiWiiSi;
        if (WiiDspInterruptSourceActive())
            value |= kPiWiiDsp;
        else
            value &= ~kPiWiiDsp;
        if (WiiVideoInterruptSourceActive())
            value |= kPiWiiVi;
        else
            value &= ~kPiWiiVi;
        value = (value & ~(kPiWiiPeToken | kPiWiiPeFinish)) |
                WiiPeInterruptSources();
    }
    return true;
}

bool GuestMemory::Read64(std::uint32_t address, std::uint64_t& value) const noexcept
{    std::uint32_t canonical = 0u;
    if (!CanonicalizeWiiMem1Address(address, 8u, canonical)) return false;

    canonical = CanonicalizeHollywoodMirrorAddress(canonical);
    const MemoryRegion* region = Find(canonical, 8);
    if (!region) {
        std::uint8_t bytes[8]{};
        if (!ReadContiguousMemoryBytes(canonical, bytes, sizeof(bytes)))
            return false;
        value = 0u;
        for (std::uint8_t byte : bytes)
            value = (value << 8u) | byte;
        return true;
    }
    const std::size_t at = canonical - region->base;
    value = (static_cast<std::uint64_t>(region->bytes[at]) << 56) |
            (static_cast<std::uint64_t>(region->bytes[at + 1]) << 48) |
            (static_cast<std::uint64_t>(region->bytes[at + 2]) << 40) |
            (static_cast<std::uint64_t>(region->bytes[at + 3]) << 32) |
            (static_cast<std::uint64_t>(region->bytes[at + 4]) << 24) |
            (static_cast<std::uint64_t>(region->bytes[at + 5]) << 16) |
            (static_cast<std::uint64_t>(region->bytes[at + 6]) << 8) |
            region->bytes[at + 7];
    return true;
}

bool GuestMemory::RouteWiiGpFifoWrite(
    std::uint32_t address, const std::uint8_t* bytes,
    std::size_t length) noexcept
{
    constexpr std::uint32_t kWiiGpFifoAddress = 0xCC008000u;
    if (address != kWiiGpFifoAddress || wii_gp_fifo_sink_ == nullptr ||
        (bytes == nullptr && length != 0u))
        return false;
    FlushGp();
    wii_gp_fifo_sink_(wii_gp_fifo_context_, bytes, length);
    return true;
}

bool GuestMemory::Write8(std::uint32_t address, std::uint8_t value) noexcept
{
    if (gx_guard_newest_ != gx_guard_finished_ && StoresSame(address, value, 1u)) return true;
    if (std::uint8_t* p = RamWrite(address, 1u)) {
        p[0] = value;
        return true;
    }
    if (address == 0xCC008000u)
        return RouteWiiGpFifoWrite(address, &value, 1u);
    std::uint32_t canonical = 0u;
    if (!CanonicalizeWiiMem1Address(address, 1u, canonical)) return false;

    canonical = CanonicalizeHollywoodMirrorAddress(canonical);
    MemoryRegion* region = Find(canonical, 1);
    if (!region) return false;
    return region->bytes.WriteByte(canonical - region->base, value);
}

bool GuestMemory::Write16(std::uint32_t address, std::uint16_t value) noexcept
{
    if (gx_guard_newest_ != gx_guard_finished_ && StoresSame(address, value, 2u)) return true;
    if (std::uint8_t* p = RamWrite(address, 2u)) {
        p[0] = static_cast<std::uint8_t>(value >> 8u);
        p[1] = static_cast<std::uint8_t>(value);
        return true;
    }
    if (address == 0xCC008000u) {
        const std::uint8_t bytes[2] = {
            static_cast<std::uint8_t>(value >> 8u),
            static_cast<std::uint8_t>(value)
        };
        return RouteWiiGpFifoWrite(address, bytes, sizeof(bytes));
    }
    std::uint32_t canonical = 0u;
    if (!CanonicalizeWiiMem1Address(address, 2u, canonical)) return false;
    const std::uint16_t guest_write_value = value;
    const bool dsp_reset_requested =
        address == 0xCC00500Au && (value & 0x0001u) != 0u;
    const bool vi_di_register = canonical >= kWiiViDiBase &&
        canonical < kWiiViDiBase + 0x10u && ((canonical - kWiiViDiBase) % 4u) == 0u;
    if (vi_di_register) {
        canonical = CanonicalizeHollywoodMirrorAddress(canonical);
        MemoryRegion* vi_region = Find(canonical, 2u);
        if (!vi_region || vi_region->kind != RegionKind::Mmio) return false;
        const std::size_t vi_at = canonical - vi_region->base;
        const std::uint16_t previous = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(vi_region->bytes[vi_at]) << 8u) |
            vi_region->bytes[vi_at + 1u]);
        // VI_DI INT is cleared by writing zero (write-zero-to-clear), as the
        // retail OS handler does after reading each 16-bit register. Preserve
        // a latched status only when the guest writes it back as one; ordinary
        // compare and interrupt-enable fields remain guest writable.
        const std::uint16_t next = static_cast<std::uint16_t>(
            (value & ~kWiiViStatus) | (previous & kWiiViStatus & value));
        WriteRawMmio16(canonical, next);
        return true;
    }
    if (canonical == kWiiPeIsr) {
        MemoryRegion* pe_region = Find(canonical, 2u);
        if (!pe_region || pe_region->kind != RegionKind::Mmio) return false;
        const std::size_t pe_at = canonical - pe_region->base;
        const std::uint16_t previous = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(pe_region->bytes[pe_at]) << 8u) |
            pe_region->bytes[pe_at + 1u]);
        // Enable bits are guest writable; status flags are write-one-to-clear
        // and a write can never set a flag.
        const std::uint16_t next = static_cast<std::uint16_t>(
            (value & kWiiPeIsrEnableMask) |
            (previous & kWiiPeIsrStatusMask & ~value));
        WriteRawMmio16(canonical, next);
        return true;
    }

    // PATCH41B: Wii DSP reset-request completion
    // DSP_CONTROL_STATUS.RES (bit 0) is a reset request/status bit. The MM9
    // startup path requests DSP reset and then polls until RES reads as clear.
    // With no DSP core in this HLE runtime, complete this one request at the
    // MMIO write boundary. Preserve every other written control bit.
    constexpr std::uint32_t kDspControlStatusAddress = 0xCC00500Au;
    constexpr std::uint16_t kDspResetBit = 0x0001u;
    if (address == kDspControlStatusAddress && (value & kDspResetBit) != 0u) {
        value = static_cast<std::uint16_t>(value & ~kDspResetBit);
    }
    if (address == kDspControlStatusAddress) {
        // AIDINT, ARINT and DSPINT are sticky status latches acknowledged by
        // writing one. Their live values are maintained separately from the
        // writable mask/control bits in the register backing.
        constexpr std::uint16_t kDspW1cStatusMask = 0x00A8u;
        value = static_cast<std::uint16_t>(value & ~kDspW1cStatusMask);
    }

    canonical = CanonicalizeHollywoodMirrorAddress(canonical);
    MemoryRegion* region = Find(canonical, 2);
    if (!region) {
        const std::uint8_t output[2] = {
            static_cast<std::uint8_t>(value >> 8u),
            static_cast<std::uint8_t>(value)
        };
        return WriteContiguousMemoryBytes(canonical, output, sizeof(output));
    }
    if (region->kind == RegionKind::Mmio) {
        // DSP ARAM DMA registers: upper address halves are 10-bit, lower
        // halves are 32-byte aligned, and writing CNT_L starts the transfer.
        if (address == 0xCC005020u || address == 0xCC005024u ||
            address == 0xCC005028u)
            value &= (address == 0xCC005028u) ? 0x83FFu : 0x03FFu;
        else if (address == 0xCC005022u || address == 0xCC005026u ||
                 address == 0xCC00502Au)
            value &= 0xFFE0u;
    }
    const std::size_t at = canonical - region->base;
    if (region->kind == RegionKind::Mmio && canonical == kDspControlStatusAddress) {
        // DR-142: count acknowledgements of interrupts that were really raised.
        WiiDspControlTrace& trace = wii_dsp_control_trace_;
        if ((guest_write_value & kWiiDspAidInt) != 0u && wii_dsp_aid_irq_latched_) ++trace.aid_acks;
        if ((guest_write_value & kWiiDspArInt) != 0u && wii_dsp_aram_irq_latched_) ++trace.aram_acks;
        if ((guest_write_value & kWiiDspDspInt) != 0u && wii_dsp_mail_irq_latched_) ++trace.mail_acks;
        if ((guest_write_value & kWiiDspAidInt) != 0u) wii_dsp_aid_irq_latched_ = false;
        if ((guest_write_value & kWiiDspArInt) != 0u) wii_dsp_aram_irq_latched_ = false;
        if ((guest_write_value & kWiiDspDspInt) != 0u) wii_dsp_mail_irq_latched_ = false;
        if (dsp_reset_requested) wii_dsp_aram_irq_latched_ = false;
    }
    // PATCH44: DSP boot-ROM restart on HALT release
    // The bundled DSP reference restarts the boot ROM when software changes
    // DSP_CONTROL_STATUS from HALT=1 to HALT=0 while the boot ROM is active.
    // Capture the transition before the 16-bit register backing is updated.
    constexpr std::uint16_t kDspHaltBit = 0x0004u;
    const std::uint16_t previous_dsp_control =
        static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(region->bytes[at]) << 8) |
            region->bytes[at + 1]);
    const bool dsp_unhalt_requested =
        region->kind == RegionKind::Mmio &&
        address == kDspControlStatusAddress &&
        (previous_dsp_control & kDspHaltBit) != 0u &&
        (value & kDspHaltBit) == 0u;
    if (region->kind == RegionKind::Mmio && canonical == kDspControlStatusAddress) {
        // DR-142: a healthy audio stream writes this register continuously, so
        // record and log only real control changes and reset requests.
        WiiDspControlTrace& trace = wii_dsp_control_trace_;
        const std::uint16_t state = static_cast<std::uint16_t>(
            guest_write_value & ~(kWiiDspAidInt | kWiiDspArInt | kWiiDspDspInt));
        ++trace.writes;
        trace.last_value = guest_write_value;
        if (dsp_reset_requested) ++trace.resets;
        if (dsp_unhalt_requested) ++trace.unhalts;
        const bool changed = trace.state_changes == 0u ||
            trace.states[(trace.state_changes - 1u) % trace.kStateCapacity] != state;
        if (changed) {
            trace.states[trace.state_changes % trace.kStateCapacity] = state;
            ++trace.state_changes;
        }
        if ((changed || dsp_reset_requested) && trace.state_changes <= 64u) {
            std::fprintf(stderr,
                         "MM9_DSP_CONTROL_STATE n=%llu write=%llu value=0x%04x reset=%u unhalt=%u\n",
                         static_cast<unsigned long long>(trace.state_changes),
                         static_cast<unsigned long long>(trace.writes),
                         static_cast<unsigned>(guest_write_value),
                         dsp_reset_requested ? 1u : 0u,
                         dsp_unhalt_requested ? 1u : 0u);
        }
    }
    const std::uint8_t output[2] = {
        static_cast<std::uint8_t>(value >> 8),
        static_cast<std::uint8_t>(value)
    };
    if (!region->bytes.WriteBytes(at, output, sizeof(output))) return false;

    // PATCH42: DSP boot-ROM ready response
    // The boot ROM reports ready with 0x8071FEED after reset OR when the
    // guest releases HALT. The CPU consumes it via OUT_H followed by OUT_L.
    // Later microcode mail and audio execution remain outside this patch.
    if (region->kind == RegionKind::Mmio &&
        address == kDspControlStatusAddress &&
        (dsp_reset_requested || dsp_unhalt_requested)) {
        dsp_boot_mail_ = 0x8071FEEDu;
        dsp_boot_mail_pending_ = true;
    }
    if (region->kind == RegionKind::Mmio &&
        canonical >= 0xCC005030u && canonical <= 0xCC005036u &&
        wii_dsp_audio_write_sink_ != nullptr) {
        wii_dsp_audio_write_sink_(wii_dsp_audio_context_, canonical, value);
    }
    if (region->kind == RegionKind::Mmio && wii_dsp_mail_write_sink_ != nullptr) {
        if (address == 0xCC005000u || address == 0xCC005002u ||
            (address == kDspControlStatusAddress &&
             (dsp_reset_requested || dsp_unhalt_requested))) {
            wii_dsp_mail_write_sink_(wii_dsp_mail_context_, address, value);
        }
    }
    if (region->kind == RegionKind::Mmio && address == 0xCC00502Au)
        StartWiiAramDma();
    return true;
}

void GuestMemory::EnsureExi0IplInitialized() noexcept
{
    if (exi0_ipl_initialized_) return;
    exi0_ipl_sram_.fill(0u);
    // Match the project's GC3DS IPL defaults: NTSC, English, stereo.
    exi0_ipl_sram_[0x11] = 0x00u;
    exi0_ipl_sram_[0x12] = 0x00u;
    exi0_ipl_sram_[0x13] = 0x2Cu;

    std::uint16_t sum = 0u;
    std::uint16_t inverse_sum = 0u;
    for (std::size_t i = 0x0Cu; i < 0x14u; i += 2u) {
        const std::uint16_t word = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(exi0_ipl_sram_[i]) << 8) |
            exi0_ipl_sram_[i + 1u]);
        sum = static_cast<std::uint16_t>(sum + word);
        inverse_sum = static_cast<std::uint16_t>(inverse_sum +
            static_cast<std::uint16_t>(~word));
    }
    exi0_ipl_sram_[0] = static_cast<std::uint8_t>(sum >> 8);
    exi0_ipl_sram_[1] = static_cast<std::uint8_t>(sum);
    exi0_ipl_sram_[2] = static_cast<std::uint8_t>(inverse_sum >> 8);
    exi0_ipl_sram_[3] = static_cast<std::uint8_t>(inverse_sum);
    exi0_ipl_initialized_ = true;
}

void GuestMemory::ResetExi0IplSelection() noexcept
{
    exi0_ipl_command_ = 0u;
    exi0_ipl_position_ = 0u;
}

std::uint8_t GuestMemory::TransferExi0IplByte(std::uint8_t outgoing,
                                              bool writing) noexcept
{
    EnsureExi0IplInitialized();
    const std::uint32_t position = exi0_ipl_position_++;
    if (position < 4u) {
        if (writing)
            exi0_ipl_command_ = (exi0_ipl_command_ << 8) | outgoing;
        return 0u;
    }

    const std::uint32_t command = exi0_ipl_command_ & 0x7FFFFFFFu;
    const std::uint32_t data_index = position - 4u;
    constexpr std::uint32_t kIplRtc = 0x20000000u;
    constexpr std::uint32_t kIplSram = 0x20000100u;
    constexpr std::uint32_t kIplSramEnd = kIplSram + 0x40u * 64u;
    constexpr std::uint32_t kIplUart = 0x20010000u;

    if ((command & ~0xFFu) == kIplRtc) {
        if (writing || data_index >= 4u) return 0u;
        return static_cast<std::uint8_t>(
            exi0_ipl_rtc_seconds_ >> (24u - 8u * data_index));
    }

    if (command >= kIplSram && command < kIplSramEnd) {
        const std::uint32_t offset = ((command - kIplSram) >> 6);
        const std::size_t at = static_cast<std::size_t>((data_index + offset) & 63u);
        if (writing) {
            exi0_ipl_sram_[at] = outgoing;
            return 0u;
        }
        return exi0_ipl_sram_[at];
    }

    if ((command & 0x7FFFFF00u) == kIplUart) {
        // UART output is intentionally consumed without host-side printing;
        // the guest-visible EXI transfer still completes with zero input.
        return 0u;
    }

    // IPL ROM bytes are unavailable in this HLE environment. Unknown commands
    // and ROM reads return zero, matching the in-tree GC3DS EXI reference.
    return 0u;
}

void GuestMemory::TransferExi0IplImmediate(std::uint32_t control) noexcept
{
    constexpr std::uint32_t kExiDataAddress = 0xCD006810u;
    MemoryRegion* data_region = Find(kExiDataAddress, 4u);
    if (data_region == nullptr) return;

    const std::size_t data_at = kExiDataAddress - data_region->base;
    std::uint32_t outgoing_word =
        (static_cast<std::uint32_t>(data_region->bytes[data_at]) << 24) |
        (static_cast<std::uint32_t>(data_region->bytes[data_at + 1u]) << 16) |
        (static_cast<std::uint32_t>(data_region->bytes[data_at + 2u]) << 8) |
        static_cast<std::uint32_t>(data_region->bytes[data_at + 3u]);

    const std::uint32_t transfer_type = (control >> 2) & 3u;
    const unsigned byte_count = static_cast<unsigned>(((control >> 4) & 3u) + 1u);
    std::uint32_t incoming_word = 0u;
    for (unsigned i = 0; i < byte_count; ++i) {
        const std::uint8_t outgoing = static_cast<std::uint8_t>(
            outgoing_word >> (24u - 8u * i));
        const std::uint8_t incoming = TransferExi0IplByte(
            outgoing, transfer_type != 0u);
        incoming_word |= static_cast<std::uint32_t>(incoming) << (24u - 8u * i);
    }

    // Type 1 is write-only. Types 0 (read) and 2 (read/write) return device
    // bytes through EXI0DATA, as the hardware's full-duplex shifter does.
    if (transfer_type != 1u) {
        data_region->bytes[data_at] = static_cast<std::uint8_t>(incoming_word >> 24);
        data_region->bytes[data_at + 1u] = static_cast<std::uint8_t>(incoming_word >> 16);
        data_region->bytes[data_at + 2u] = static_cast<std::uint8_t>(incoming_word >> 8);
        data_region->bytes[data_at + 3u] = static_cast<std::uint8_t>(incoming_word);
    }
}

void GuestMemory::SetWiiPadState(std::size_t port,
                                  const WiiPadState& state) noexcept
{
    if (port < wii_pad_states_.size())
        wii_pad_states_[port] = state;
}

bool GuestMemory::StartWiiSiTransfer(std::uint32_t guest_value) noexcept
{
    constexpr std::uint32_t kSiBase = 0xCD006400u;
    constexpr std::uint32_t kSiComcsr = kSiBase + 0x34u;
    constexpr std::uint32_t kSiSisr = kSiBase + 0x38u;
    constexpr std::uint32_t kSiIoBuffer = kSiBase + 0x80u;
    constexpr std::uint32_t kTcint = 0x80000000u;
    constexpr std::uint32_t kTcintMask = 0x40000000u;
    constexpr std::uint32_t kComerr = 0x20000000u;
    constexpr std::uint32_t kRdstint = 0x10000000u;
    constexpr std::uint32_t kRdstintMask = 0x08000000u;
    constexpr std::uint32_t kOutLengthMask = 0x007F0000u;
    constexpr std::uint32_t kInLengthMask = 0x00007F00u;
    constexpr std::uint32_t kChannelMask = 0x00000006u;
    constexpr std::uint32_t kStart = 0x00000001u;
    constexpr std::uint32_t kStatusMask = kTcint | kComerr | kRdstint;
    constexpr std::uint32_t kParameterMask = kTcintMask | kRdstintMask |
        kOutLengthMask | kInLengthMask | kChannelMask;

    MemoryRegion* si_region = Find(kSiComcsr, 4u);
    MemoryRegion* io_region = Find(kSiIoBuffer, 0x80u);
    if (si_region == nullptr || io_region == nullptr ||
        si_region->kind != RegionKind::Mmio || io_region->kind != RegionKind::Mmio)
        return false;

    const std::uint32_t previous = ReadRawMmio32(kSiComcsr);
    std::uint32_t next = (previous & kStatusMask) |
                         (guest_value & kParameterMask);
    // TCINT and RDSTINT are write-one-to-clear status bits.
    if ((guest_value & kTcint) != 0u)
        next &= ~kTcint;
    if ((guest_value & kRdstint) != 0u)
        next &= ~kRdstint;

    if ((guest_value & kStart) == 0u) {
        WriteRawMmio32(kSiComcsr, next);
        return true;
    }

    ++wii_si_stats_.transfers;
    const std::uint32_t channel = (guest_value & kChannelMask) >> 1u;
    std::uint32_t out_length = (guest_value & kOutLengthMask) >> 16u;
    std::uint32_t in_length = (guest_value & kInLengthMask) >> 8u;
    if (out_length == 0u) out_length = 0x80u;
    if (in_length == 0u) in_length = 0x80u;

    std::array<std::uint8_t, 0x80u> packet{};
    const std::size_t io_offset = static_cast<std::size_t>(kSiIoBuffer - io_region->base);
    for (std::uint32_t i = 0; i < out_length && i < packet.size(); ++i)
        packet[i] = io_region->bytes[io_offset + i];

    const WiiPadState& pad = wii_pad_states_[channel];
    bool success = out_length >= 1u && out_length <= packet.size() &&
                   in_length <= packet.size() && pad.connected;
    std::size_t response_length = 0u;
    const std::uint8_t command = packet[0];

    if (success) {
        const std::uint16_t buttons =
            static_cast<std::uint16_t>(pad.buttons | 0x0080u); // PAD_USE_ORIGIN
        const auto write_button_and_main_stick = [&]() noexcept {
            packet[0] = static_cast<std::uint8_t>(buttons >> 8u);
            packet[1] = static_cast<std::uint8_t>(buttons);
            packet[2] = pad.stick_x;
            packet[3] = pad.stick_y;
        };
        const auto write_mode5 = [&]() noexcept {
            write_button_and_main_stick();
            packet[4] = pad.cstick_x;
            packet[5] = pad.cstick_y;
            packet[6] = pad.trigger_left;
            packet[7] = pad.trigger_right;
            packet[8] = pad.analog_a;
            packet[9] = pad.analog_b;
        };

        switch (command) {
        case 0x00u: // SI status / device identification
        case 0xFFu: // SI reset / device identification
            packet[0] = 0x09u; // Standard GameCube controller ID: 0x090000
            packet[1] = 0x00u;
            packet[2] = 0x00u;
            response_length = 3u;
            ++wii_si_stats_.status_commands;
            break;
        case 0x40u: { // Direct controller poll: command, report mode, rumble
            if (out_length < 3u) {
                success = false;
                ++wii_si_stats_.unsupported_commands;
                break;
            }
            const std::uint8_t requested_mode = packet[1];
            write_button_and_main_stick();
            const std::uint8_t mode =
                requested_mode <= 4u ? requested_mode : 0u;
            switch (mode) {
            case 0u:
                packet[4] = pad.cstick_x;
                packet[5] = pad.cstick_y;
                packet[6] = static_cast<std::uint8_t>(
                    ((pad.trigger_left >> 4u) << 4u) | (pad.trigger_right >> 4u));
                packet[7] = static_cast<std::uint8_t>(
                    ((pad.analog_a >> 4u) << 4u) | (pad.analog_b >> 4u));
                break;
            case 1u:
                packet[4] = static_cast<std::uint8_t>(
                    ((pad.cstick_x >> 4u) << 4u) | (pad.cstick_y >> 4u));
                packet[5] = pad.trigger_left;
                packet[6] = pad.trigger_right;
                packet[7] = static_cast<std::uint8_t>(
                    ((pad.analog_a >> 4u) << 4u) | (pad.analog_b >> 4u));
                break;
            case 2u:
                packet[4] = static_cast<std::uint8_t>(
                    ((pad.cstick_x >> 4u) << 4u) | (pad.cstick_y >> 4u));
                packet[5] = static_cast<std::uint8_t>(
                    ((pad.trigger_left >> 4u) << 4u) | (pad.trigger_right >> 4u));
                packet[6] = pad.analog_a;
                packet[7] = pad.analog_b;
                break;
            case 3u:
                packet[4] = pad.cstick_x;
                packet[5] = pad.cstick_y;
                packet[6] = pad.trigger_left;
                packet[7] = pad.trigger_right;
                break;
            case 4u:
                packet[4] = pad.cstick_x;
                packet[5] = pad.cstick_y;
                packet[6] = pad.analog_a;
                packet[7] = pad.analog_b;
                break;
            default:
                break;
            }
            response_length = 8u;
            ++wii_si_stats_.direct_commands;
            break;
        }
        case 0x41u: // Read controller origin (Mode 5, ten bytes)
            write_mode5();
            response_length = 10u;
            ++wii_si_stats_.origin_commands;
            break;
        case 0x42u: // Calibrate controller; three-byte request, Mode 5 reply
        case 0x43u: // Long poll; three-byte request, Mode 5 reply
            if (out_length < 3u) {
                success = false;
                ++wii_si_stats_.unsupported_commands;
                break;
            }
            write_mode5();
            response_length = 10u;
            ++wii_si_stats_.origin_commands;
            break;
        case 0x4Eu: // Set game ID; no reply payload
            response_length = 0u;
            break;
        default:
            success = false;
            ++wii_si_stats_.unsupported_commands;
            break;
        }
    } else if (!pad.connected) {
        ++wii_si_stats_.no_response_errors;
    } else {
        ++wii_si_stats_.unsupported_commands;
    }

    // The SI transfer buffer is shared for outgoing and incoming bytes. Fill
    // the requested receive span deterministically, then copy the device reply.
    if (in_length <= packet.size()) {
        for (std::uint32_t i = 0; i < in_length; ++i)
            io_region->bytes[io_offset + i] = 0u;
        const std::size_t copy_length = success
            ? std::min<std::size_t>(response_length, in_length) : 0u;
        for (std::size_t i = 0; i < copy_length; ++i)
            io_region->bytes[io_offset + i] = packet[i];
    }

    // Mirror the first eight reply bytes into the per-channel input registers
    // used by the SI status/polling view (three 32-bit words per channel).
    const std::uint32_t channel_base = kSiBase + channel * 0x0Cu;
    const auto read_be_word = [&](std::size_t offset) noexcept {
        return (static_cast<std::uint32_t>(packet[offset]) << 24u) |
               (static_cast<std::uint32_t>(packet[offset + 1u]) << 16u) |
               (static_cast<std::uint32_t>(packet[offset + 2u]) << 8u) |
               static_cast<std::uint32_t>(packet[offset + 3u]);
    };
    WriteRawMmio32(channel_base + 4u, success ? read_be_word(0u) : 0u);
    WriteRawMmio32(channel_base + 8u, success ? read_be_word(4u) : 0u);

    std::uint32_t sisr = ReadRawMmio32(kSiSisr);
    const unsigned status_shift = static_cast<unsigned>((3u - channel) * 8u);
    const std::uint32_t channel_error_mask = 0x0Fu << status_shift;
    sisr &= ~channel_error_mask;
    if (!success) {
        const std::uint32_t error_code = pad.connected ? 0x04u : 0x08u;
        sisr |= error_code << status_shift;
        next |= kComerr;
    } else {
        next &= ~kComerr;
    }
    WriteRawMmio32(kSiSisr, sisr);

    // The controller transfer is synchronous in this HLE path: completion is
    // visible immediately, TSTART clears, and TCINT latches for SDK polling.
    next &= ~kStart;
    next |= kTcint;
    WriteRawMmio32(kSiComcsr, next);
    return true;
}

bool GuestMemory::Write32(std::uint32_t address, std::uint32_t value) noexcept
{
    if (gx_guard_newest_ != gx_guard_finished_ && StoresSame(address, value, 4u)) return true;
    if (std::uint8_t* p = RamWrite(address, 4u)) {
        p[0] = static_cast<std::uint8_t>(value >> 24u);
        p[1] = static_cast<std::uint8_t>(value >> 16u);
        p[2] = static_cast<std::uint8_t>(value >> 8u);
        p[3] = static_cast<std::uint8_t>(value);
        return true;
    }
    if (address == 0xCC008000u) {
        const std::uint8_t bytes[4] = {
            static_cast<std::uint8_t>(value >> 24u),
            static_cast<std::uint8_t>(value >> 16u),
            static_cast<std::uint8_t>(value >> 8u),
            static_cast<std::uint8_t>(value)
        };
        return RouteWiiGpFifoWrite(address, bytes, sizeof(bytes));
    }
    // DSP mailbox IN is a 32-bit high/low pair. Preserve the hardware order
    // by forwarding the upper and lower halves through Write16; the low-half
    // callback is where the HLE receives the complete 32-bit mail.
    constexpr std::uint32_t kDspMailboxInHigh = 0xCC005000u;
    if (address == kDspMailboxInHigh) {
        return Write16(kDspMailboxInHigh,
                       static_cast<std::uint16_t>(value >> 16u)) &&
               Write16(kDspMailboxInHigh + 2u,
                       static_cast<std::uint16_t>(value));
    }

    if (address >= 0xCC005020u && address <= 0xCC005028u &&
        ((address - 0xCC005020u) & 3u) == 0u) {
        return Write16(address, static_cast<std::uint16_t>(value >> 16u)) &&
               Write16(address + 2u, static_cast<std::uint16_t>(value));
    }
    std::uint32_t canonical = 0u;
    if (!CanonicalizeWiiMem1Address(address, 4u, canonical)) return false;

    canonical = CanonicalizeHollywoodMirrorAddress(canonical);
    MemoryRegion* region = Find(canonical, 4);
    if (!region) {
        const std::uint8_t output[4] = {
            static_cast<std::uint8_t>(value >> 24u),
            static_cast<std::uint8_t>(value >> 16u),
            static_cast<std::uint8_t>(value >> 8u),
            static_cast<std::uint8_t>(value)
        };
        return WriteContiguousMemoryBytes(canonical, output, sizeof(output));
    }

    if (region->kind != RegionKind::Mmio) {
        if (std::uint8_t* p =
                region->bytes.DirectWrite(canonical - region->base, 4u)) {
            p[0] = static_cast<std::uint8_t>(value >> 24u);
            p[1] = static_cast<std::uint8_t>(value >> 16u);
            p[2] = static_cast<std::uint8_t>(value >> 8u);
            p[3] = static_cast<std::uint8_t>(value);
            return true;
        }
    }
    if (region->kind == RegionKind::Mmio) {
        constexpr std::uint32_t kSiComcsrAddress = 0xCD006434u;
        constexpr std::uint32_t kSiSisrAddress = 0xCD006438u;
        if (canonical == kSiComcsrAddress)
            return StartWiiSiTransfer(value);
        if (canonical == kSiSisrAddress) {
            const std::uint32_t previous = ReadRawMmio32(kSiSisrAddress);
            WriteRawMmio32(kSiSisrAddress, previous & ~value);
            return true;
        }
        if (canonical == kWiiIpcPpcCtrl) {
            const std::uint32_t previous = ReadRawMmio32(kWiiIpcPpcCtrl);
            std::uint32_t next = (previous & ~kIpcPpcWritable) |
                                 (value & kIpcPpcWritable);
            // Y1/Y2 are status bits on the PPC view and are cleared by W1C.
            next &= ~(value & kIpcPpcWriteOneToClear);
            WriteRawMmio32(kWiiIpcPpcCtrl, next);
            if ((next & kIpcX1) == 0u)
                wii_ipc_request_claimed_ = false;

            // Dolphin's register model confirms that a write acknowledging
            // Y1/Y2 can itself latch IRQ30 when the corresponding IY bit is
            // enabled. The status/IRQ flag remains latched until W1C.
            const bool ack_y1 = (value & kIpcY1) != 0u &&
                                (next & kIpcIY1) != 0u;
            const bool ack_y2 = (value & kIpcY2) != 0u &&
                                (next & kIpcIY2) != 0u;
            if (ack_y1 || ack_y2) {
                const std::uint32_t flags = ReadRawMmio32(kWiiIpcPpcIrqFlag);
                WriteRawMmio32(kWiiIpcPpcIrqFlag, flags | kWiiIpcPpcIrqBit);
            }
            RefreshWiiIpcInterrupt();
            return true;
        }
        if (canonical == kWiiIpcPpcIrqFlag) {
            const std::uint32_t flags = ReadRawMmio32(kWiiIpcPpcIrqFlag);
            WriteRawMmio32(kWiiIpcPpcIrqFlag, flags & ~value);
            RefreshWiiIpcInterrupt();
            return true;
        }
        if (canonical == kWiiAiControl) {
            // SCRESET is a strobe that zeroes the sample counter and reads
            // back as zero.
            if ((value & kAiSampleCountReset) != 0u) {
                wii_ai_phase_units_ = 0u;
                if (Find(kWiiAiSampleCount, 4u) != nullptr)
                    WriteRawMmio32(kWiiAiSampleCount, 0u);
            }
            // AIINT (bit 3) is write-one-to-clear. The AI interrupt itself is
            // not raised yet.
            std::uint32_t next = value & ~(kAiSampleCountReset | kAiInterrupt);
            const std::uint32_t previous = ReadBe32(region, canonical);
            next |= previous & kAiInterrupt & ~value;
            WriteRawMmio32(kWiiAiControl, next);
            return true;
        }
        if (canonical == kWiiIpcPpcIrqMask) {
            WriteRawMmio32(kWiiIpcPpcIrqMask, value);
            RefreshWiiIpcInterrupt();
            return true;
        }
        if (canonical == kPiIntCause) {
            const std::uint32_t cause = ReadRawMmio32(kPiIntCause);
            WriteRawMmio32(kPiIntCause, cause & ~value);
            return true;
        }
    }

    // MM9's observed EXI transactions use immediate mode. Keep the generic
    // guest-memory backing for other MMIO, but apply the controller semantics
    // that are supported by the current trace evidence:
    // CSR status is write-one-to-clear, EXI0 ROMDIS is sticky until reset, and
    // an immediate write completes by clearing TSTART and setting TCINT.
    constexpr std::uint32_t kExiBase = 0xCD006800u;
    constexpr std::uint32_t kExiBankSize = 0x40u;
    constexpr std::uint32_t kExiChannelStride = 0x14u;
    constexpr std::uint32_t kExiCsrStatusMask = 0x0000080Au; // EXTINT, TCINT, EXIINT
    constexpr std::uint32_t kExiCsrWritableMask = 0x000007F5u;
    constexpr std::uint32_t kExiCsrDevicePresent = 0x00001000u; // read-only EXT
    constexpr std::uint32_t kExi0RomDisable = 0x00002000u;
    constexpr std::uint32_t kExiCsrTransferComplete = 0x00000008u;
    constexpr std::uint32_t kExiCrStart = 0x00000001u;
    constexpr std::uint32_t kExiCrDma = 0x00000002u;
    constexpr std::uint32_t kExiCrTransferTypeMask = 0x0000000Cu;
    // Read transfers are handled by transfer_type == 0 below.
    constexpr std::uint32_t kExiCrTransferTypeWrite = 0x00000004u;
    constexpr std::uint32_t kExiCrLengthMask = 0x00000030u;
    constexpr std::uint32_t kExiCrLengthFourBytes = 0x00000030u;
    constexpr std::uint32_t kExiCsrChipSelectMask = 0x00000380u;
    constexpr std::uint32_t kExi0ChipSelect1 = 0x00000100u;
    constexpr std::uint32_t kExi0ChipSelect2 = 0x00000200u;
    constexpr std::uint32_t kExiUnconnectedBusValue = 0xFFFFFFFFu;

    const std::uint32_t guest_value = value;
    const bool is_exi = region->kind == RegionKind::Mmio &&
        canonical >= kExiBase && canonical < kExiBase + kExiBankSize;
    if (is_exi) {
        const std::uint32_t offset = address - kExiBase;
        const std::uint32_t channel = offset / kExiChannelStride;
        const std::uint32_t channel_offset = offset % kExiChannelStride;
        std::uint32_t previous = 0u;

        if (channel < 3u && channel_offset == 0u) {
            (void)Read32(address, previous);
            // CSR status bits clear only when software writes a one. Ordinary
            // configuration bits are replaced by the new value; EXT is RO.
            // EXI0[ROMDIS] is a one-way latch until the next global reset.
            value = previous & ~(guest_value & kExiCsrStatusMask);
            value = (value & ~kExiCsrWritableMask) |
                    (guest_value & kExiCsrWritableMask);
            value = (value & ~kExiCsrDevicePresent) |
                    (previous & kExiCsrDevicePresent);
            if (channel == 0u)
                value |= (previous | guest_value) & kExi0RomDisable;
            if (channel == 0u &&
                (previous & kExiCsrChipSelectMask) !=
                    (value & kExiCsrChipSelectMask)) {
                ResetExi0IplSelection();
                if ((value & kExiCsrChipSelectMask) == kExi0ChipSelect1)
                    EnsureExi0IplInitialized();
            }
        } else if (channel < 3u && channel_offset == 0x0Cu) {
            // Handle the observed immediate-mode write (0x15) and the next
            // observed read (0x31). The read selects channel-0 CS2, which is
            // the GameCube serial-port-1 select and is unused on retail Wii.
            // With no peripheral driving MISO, the input bus is high; report
            // 0xFFFFFFFF for this four-byte read. Do not generalize this
            // response to the internal CS1 device, memory cards, other read
            // lengths, or DMA until their protocols are observed.
            const bool starts_immediate =
                (guest_value & kExiCrStart) != 0u &&
                (guest_value & kExiCrDma) == 0u;
            const bool starts_dma =
                (guest_value & (kExiCrStart | kExiCrDma)) ==
                    (kExiCrStart | kExiCrDma);
            bool transfer_completed = false;
            const std::uint32_t transfer_type =
                (guest_value & kExiCrTransferTypeMask) >> 2;
            if (starts_dma && channel == 0u && transfer_type <= 1u) {
                // __OSInitSram uses EXI0 CS1 DMA after sending the immediate
                // SRAM command. MAR contains a physical MEM1/MEM2 address;
                // translate it to the guest effective-address window and
                // require the whole DMA range to be mapped before transfer.
                std::uint32_t csr_value = 0u;
                std::uint32_t mar = 0u;
                std::uint32_t length = 0u;
                const bool have_registers =
                    Read32(kExiBase, csr_value) &&
                    Read32(kExiBase + 0x04u, mar) &&
                    Read32(kExiBase + 0x08u, length);
                if (have_registers &&
                    (csr_value & kExiCsrChipSelectMask) == kExi0ChipSelect1 &&
                    length != 0u && length <= 0x10000u) {
                    const bool mem2 = (mar & 0x10000000u) != 0u;
                    const std::uint32_t physical_offset = mar & 0x03FFFFFFu;
                    const std::uint32_t guest_address =
                        (mem2 ? 0x90000000u : 0x80000000u) + physical_offset;
                    MemoryRegion* dma_region = Find(guest_address, length);
                    if (dma_region != nullptr) {
                        const std::size_t dma_at = guest_address - dma_region->base;
                        if (transfer_type == 0u &&
                            !dma_region->bytes.PrepareWritableRange(dma_at, length))
                            return false;
                        for (std::uint32_t i = 0; i < length; ++i) {
                            if (transfer_type == 0u) {
                                const std::uint8_t incoming =
                                    TransferExi0IplByte(0u, false);
                                if (!dma_region->bytes.WriteByte(dma_at + i,
                                                                 incoming))
                                    return false;
                            } else {
                                (void)TransferExi0IplByte(
                                    dma_region->bytes.ReadByte(dma_at + i), true);
                            }
                        }
                        value = guest_value & ~kExiCrStart;
                        transfer_completed = true;
                    }
                }
            } else if (starts_immediate && channel == 0u &&
                (guest_value & kExiCrTransferTypeMask) != 0x0Cu) {
                const std::uint32_t csr_address = kExiBase;
                std::uint32_t csr_value = 0u;
                const std::uint32_t selected_cs =
                    Read32(csr_address, csr_value) ?
                    (csr_value & kExiCsrChipSelectMask) : 0u;
                if (selected_cs == kExi0ChipSelect1) {
                    TransferExi0IplImmediate(guest_value);
                    value = guest_value & ~kExiCrStart;
                    transfer_completed = true;
                } else if (transfer_type == 1u) {
                    value = guest_value & ~kExiCrStart;
                    transfer_completed = true;
                } else if (selected_cs == kExi0ChipSelect2 &&
                           transfer_type == 0u &&
                           (guest_value & kExiCrLengthMask) == kExiCrLengthFourBytes) {
                    const std::uint32_t data_address = kExiBase + 0x10u;
                    MemoryRegion* data_region = Find(data_address, 4u);
                    if (data_region) {
                        const std::size_t data_at = data_address - data_region->base;
                        for (unsigned i = 0; i < 4; ++i)
                            data_region->bytes[data_at + i] = static_cast<std::uint8_t>(
                                kExiUnconnectedBusValue >> (24u - 8u * i));
                        value = guest_value & ~kExiCrStart;
                        transfer_completed = true;
                    }
                }
            } else if (starts_immediate &&
                       (guest_value & kExiCrTransferTypeMask) == kExiCrTransferTypeWrite) {
                value = guest_value & ~kExiCrStart;
                transfer_completed = true;
            }

            if (transfer_completed) {
                const std::uint32_t csr_address =
                    kExiBase + channel * kExiChannelStride;
                MemoryRegion* csr_region = Find(csr_address, 4u);
                if (csr_region) {
                    const std::size_t csr_at = csr_address - csr_region->base;
                    std::uint32_t csr_value = 0u;
                    for (unsigned i = 0; i < 4; ++i)
                        csr_value = (csr_value << 8) | csr_region->bytes[csr_at + i];
                    csr_value |= kExiCsrTransferComplete;
                    for (unsigned i = 0; i < 4; ++i)
                        csr_region->bytes[csr_at + i] = static_cast<std::uint8_t>(
                            csr_value >> (24u - 8u * i));
                }
            }
        }
    }

    const std::size_t at = canonical - region->base;
    const std::uint8_t output[4] = {
        static_cast<std::uint8_t>(value >> 24u),
        static_cast<std::uint8_t>(value >> 16u),
        static_cast<std::uint8_t>(value >> 8u),
        static_cast<std::uint8_t>(value)
    };
    if (!region->bytes.WriteBytes(at, output, sizeof(output))) return false;
    if (region->kind == RegionKind::Mmio) {
        RecordExiWrite(address, guest_value);
        if (wii_dsp_audio_write_sink_ != nullptr) {
            const std::uint32_t hi_address = canonical;
            const std::uint32_t lo_address = canonical + 2u;
            if (hi_address >= 0xCC005030u && hi_address <= 0xCC005036u)
                wii_dsp_audio_write_sink_(wii_dsp_audio_context_, hi_address,
                    static_cast<std::uint16_t>(value >> 16u));
            if (lo_address >= 0xCC005030u && lo_address <= 0xCC005036u)
                wii_dsp_audio_write_sink_(wii_dsp_audio_context_, lo_address,
                    static_cast<std::uint16_t>(value));
        }
    }
    return true;
}

bool GuestMemory::Write64(std::uint32_t address, std::uint64_t value) noexcept
{
    if (gx_guard_newest_ != gx_guard_finished_ && StoresSame(address, value, 8u)) return true;
    if (address == 0xCC008000u) {
        const std::uint8_t bytes[8] = {
            static_cast<std::uint8_t>(value >> 56u),
            static_cast<std::uint8_t>(value >> 48u),
            static_cast<std::uint8_t>(value >> 40u),
            static_cast<std::uint8_t>(value >> 32u),
            static_cast<std::uint8_t>(value >> 24u),
            static_cast<std::uint8_t>(value >> 16u),
            static_cast<std::uint8_t>(value >> 8u),
            static_cast<std::uint8_t>(value)
        };
        return RouteWiiGpFifoWrite(address, bytes, sizeof(bytes));
    }
    std::uint32_t canonical = 0u;
    if (!CanonicalizeWiiMem1Address(address, 8u, canonical)) return false;

    canonical = CanonicalizeHollywoodMirrorAddress(canonical);
    MemoryRegion* region = Find(canonical, 8);
    const std::uint8_t output[8] = {
        static_cast<std::uint8_t>(value >> 56u),
        static_cast<std::uint8_t>(value >> 48u),
        static_cast<std::uint8_t>(value >> 40u),
        static_cast<std::uint8_t>(value >> 32u),
        static_cast<std::uint8_t>(value >> 24u),
        static_cast<std::uint8_t>(value >> 16u),
        static_cast<std::uint8_t>(value >> 8u),
        static_cast<std::uint8_t>(value)
    };
    if (!region)
        return WriteContiguousMemoryBytes(canonical, output, sizeof(output));
    const std::size_t at = canonical - region->base;
    return region->bytes.WriteBytes(at, output, sizeof(output));
}

bool GuestMemory::ZeroCacheBlock32(std::uint32_t address) noexcept
{
    address = CanonicalizeHollywoodMirrorAddress(address);
    const std::uint32_t block = address & ~std::uint32_t{31u};
    std::uint32_t canonical_block = 0u;
    if (!CanonicalizeWiiMem1Address(block, 32u, canonical_block)) return false;
    MemoryRegion* region = Find(canonical_block, 32u);
    if (!region)
        return ZeroContiguousMemoryBytes(canonical_block, 32u);
    const std::size_t offset =
        static_cast<std::size_t>(canonical_block - region->base);
    return region->bytes.ZeroRange(offset, 32u);
}

bool GuestMemory::ZeroCacheBlocks32(std::uint32_t address,
                                    std::uint32_t count) noexcept
{
    if (count == 0u) return true;
    if (count > 0x04000000u) return false;
    const std::uint32_t begin = address & ~std::uint32_t{31u};
    const std::size_t length = static_cast<std::size_t>(count) * 32u;
    std::uint32_t canonical = 0u;
    return CanonicalizeWiiMem1Address(begin, length, canonical) &&
           ZeroContiguousMemoryBytes(canonical, length);
}

} // namespace double_rock::runtime
