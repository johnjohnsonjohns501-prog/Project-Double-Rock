#include "double_rock/dol_image.hpp"

#include <algorithm>
#include <array>
#include <limits>

namespace double_rock::dol {
namespace {
constexpr std::size_t kHeaderSize = 0x100;
constexpr std::size_t kTextCount = 7;
constexpr std::size_t kDataCount = 11;
constexpr std::uint64_t kAddressSpaceEnd = 0x100000000ull;

std::uint32_t ReadBE32(const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint32_t>(p[0]) << 24) |
           (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) |
            static_cast<std::uint32_t>(p[3]);
}

bool RangesOverlap(std::uint64_t a0, std::uint64_t a1,
                   std::uint64_t b0, std::uint64_t b1) noexcept
{
    return a0 < b1 && b0 < a1;
}

bool ValidateRange(std::uint32_t address, std::uint32_t length,
                   const char* label, std::string& error)
{
    const std::uint64_t end = static_cast<std::uint64_t>(address) + length;
    if (end > kAddressSpaceEnd) {
        error = std::string(label) + " wraps the 32-bit guest address space";
        return false;
    }
    return true;
}
} // namespace

std::uint64_t Section::file_end() const noexcept
{
    return static_cast<std::uint64_t>(file_offset) + size;
}

std::uint64_t Section::memory_end() const noexcept
{
    return static_cast<std::uint64_t>(load_address) + size;
}

std::uint64_t BssRegion::end() const noexcept
{
    return static_cast<std::uint64_t>(address) + size;
}

std::size_t Image::text_section_count() const noexcept
{
    return static_cast<std::size_t>(std::count_if(
        sections.begin(), sections.end(),
        [](const Section& s) { return s.kind == SectionKind::Text; }));
}

std::size_t Image::data_section_count() const noexcept
{
    return sections.size() - text_section_count();
}

std::uint64_t Image::loaded_file_bytes() const noexcept
{
    std::uint64_t total = 0;
    for (const Section& section : sections)
        total += section.size;
    return total;
}

const char* SectionKindName(SectionKind kind) noexcept
{
    return kind == SectionKind::Text ? "text" : "data";
}

bool Parse(const std::uint8_t* bytes, std::size_t size,
           Image& image, std::string& error)
{
    image = Image{};
    error.clear();

    if (bytes == nullptr) {
        error = "input buffer is null";
        return false;
    }
    if (size < kHeaderSize) {
        error = "file is shorter than the 0x100-byte DOL header";
        return false;
    }

    Image parsed{};
    parsed.file_size = size;
    parsed.bss.address = ReadBE32(bytes + 0xD8);
    parsed.bss.size = ReadBE32(bytes + 0xDC);
    parsed.entry_point = ReadBE32(bytes + 0xE0);

    if (!ValidateRange(parsed.bss.address, parsed.bss.size, "BSS", error))
        return false;

    const auto add_sections = [&](SectionKind kind, std::size_t count,
                                  std::size_t offsets_at,
                                  std::size_t addresses_at,
                                  std::size_t sizes_at) -> bool {
        for (std::size_t i = 0; i < count; ++i) {
            const std::uint32_t offset = ReadBE32(bytes + offsets_at + i * 4);
            const std::uint32_t address = ReadBE32(bytes + addresses_at + i * 4);
            const std::uint32_t length = ReadBE32(bytes + sizes_at + i * 4);
            if (length == 0)
                continue;

            const std::string label = std::string(SectionKindName(kind)) +
                                      " section " + std::to_string(i);
            if (offset < kHeaderSize) {
                error = label + " begins inside the DOL header";
                return false;
            }
            const std::uint64_t file_end =
                static_cast<std::uint64_t>(offset) + length;
            if (file_end > size) {
                error = label + " extends past end of file";
                return false;
            }
            if (!ValidateRange(address, length, label.c_str(), error))
                return false;

            parsed.sections.push_back(Section{
                kind, static_cast<std::uint8_t>(i), offset, address, length
            });
        }
        return true;
    };

    // DOL header arrays are grouped by type: all text first, then all data.
    if (!add_sections(SectionKind::Text, kTextCount, 0x00, 0x48, 0x90) ||
        !add_sections(SectionKind::Data, kDataCount, 0x1C, 0x64, 0xAC))
        return false;

    if (parsed.sections.empty()) {
        error = "DOL contains no non-empty loadable sections";
        return false;
    }

    for (std::size_t i = 0; i < parsed.sections.size(); ++i) {
        const Section& a = parsed.sections[i];
        for (std::size_t j = i + 1; j < parsed.sections.size(); ++j) {
            const Section& b = parsed.sections[j];
            if (RangesOverlap(a.file_offset, a.file_end(),
                              b.file_offset, b.file_end())) {
                error = "DOL section file ranges overlap (" +
                        std::string(SectionKindName(a.kind)) +
                        std::to_string(a.index) + " and " +
                        SectionKindName(b.kind) + std::to_string(b.index) + ")";
                return false;
            }
            if (RangesOverlap(a.load_address, a.memory_end(),
                              b.load_address, b.memory_end())) {
                error = "DOL section guest-memory ranges overlap (" +
                        std::string(SectionKindName(a.kind)) +
                        std::to_string(a.index) + " and " +
                        SectionKindName(b.kind) + std::to_string(b.index) + ")";
                return false;
            }
        }
        // DOL BSS may span initialized data subsections (notably .sdata and
        // .sdata2). Those loaded data bytes take precedence; the runtime maps
        // zero-filled BSS only into uncovered gaps. Overlap with executable
        // text is not valid and remains a hard error.
        if (parsed.bss.size != 0 && a.executable() &&
            RangesOverlap(a.load_address, a.memory_end(),
                          parsed.bss.address, parsed.bss.end())) {
            error = "BSS overlaps executable text section " +
                    std::to_string(a.index);
            return false;
        }
    }

    const bool entry_in_text = std::any_of(
        parsed.sections.begin(), parsed.sections.end(),
        [&parsed](const Section& section) {
            return section.executable() &&
                   parsed.entry_point >= section.load_address &&
                   static_cast<std::uint64_t>(parsed.entry_point) < section.memory_end();
        });
    if (!entry_in_text) {
        error = "entry point is not inside a non-empty text section";
        return false;
    }

    image = std::move(parsed);
    return true;
}

} // namespace double_rock::dol
