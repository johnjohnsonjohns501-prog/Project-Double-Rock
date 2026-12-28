#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace double_rock::dol {

enum class SectionKind : std::uint8_t { Text, Data };

struct Section {
    SectionKind kind{};
    std::uint8_t index{};
    std::uint32_t file_offset{};
    std::uint32_t load_address{};
    std::uint32_t size{};

    std::uint64_t file_end() const noexcept;
    std::uint64_t memory_end() const noexcept;
    bool executable() const noexcept { return kind == SectionKind::Text; }
};

struct BssRegion {
    std::uint32_t address{};
    std::uint32_t size{};
    std::uint64_t end() const noexcept;
};

struct Image {
    std::vector<Section> sections;
    BssRegion bss;
    std::uint32_t entry_point{};
    std::uint64_t file_size{};

    std::size_t text_section_count() const noexcept;
    std::size_t data_section_count() const noexcept;
    std::uint64_t loaded_file_bytes() const noexcept;
};

// Parses the fixed 0x100-byte big-endian DOL header and validates every
// non-empty section before exposing its file and guest-memory ranges.
bool Parse(const std::uint8_t* bytes, std::size_t size,
           Image& image, std::string& error);

const char* SectionKindName(SectionKind kind) noexcept;

} // namespace double_rock::dol
