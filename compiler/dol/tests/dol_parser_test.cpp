#include "double_rock/dol_image.hpp"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {
void PutBE32(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v)
{
    b[at] = static_cast<std::uint8_t>(v >> 24);
    b[at + 1] = static_cast<std::uint8_t>(v >> 16);
    b[at + 2] = static_cast<std::uint8_t>(v >> 8);
    b[at + 3] = static_cast<std::uint8_t>(v);
}

std::vector<std::uint8_t> ValidDol()
{
    std::vector<std::uint8_t> b(0x10C, 0);
    PutBE32(b, 0x00, 0x100);       // text[0] file offset
    PutBE32(b, 0x1C, 0x108);       // data[0] file offset
    PutBE32(b, 0x48, 0x80004000);  // text[0] load address
    PutBE32(b, 0x64, 0x80005000);  // data[0] load address
    PutBE32(b, 0x90, 8);           // text[0] size
    PutBE32(b, 0xAC, 4);           // data[0] size
    PutBE32(b, 0xD8, 0x80006000);  // BSS address
    PutBE32(b, 0xDC, 0x100);       // BSS size
    PutBE32(b, 0xE0, 0x80004000);  // entry point
    return b;
}

int failures = 0;
void Check(bool condition, const char* label)
{
    std::printf("[%s] %s\n", condition ? "PASS" : "FAIL", label);
    if (!condition) ++failures;
}

bool Rejects(std::vector<std::uint8_t> bytes)
{
    double_rock::dol::Image image;
    std::string error;
    return !double_rock::dol::Parse(bytes.data(), bytes.size(), image, error) &&
           !error.empty();
}
} // namespace

int main()
{
    using double_rock::dol::Image;
    std::string error;
    Image image;
    auto good = ValidDol();

    Check(double_rock::dol::Parse(good.data(), good.size(), image, error),
          "accepts a valid synthetic DOL");
    Check(image.sections.size() == 2 && image.text_section_count() == 1 &&
          image.data_section_count() == 1, "extracts text and data sections");
    Check(image.entry_point == 0x80004000 && image.bss.address == 0x80006000 &&
          image.bss.size == 0x100, "extracts entry point and BSS");
    Check(image.loaded_file_bytes() == 12, "totals loaded section bytes");

    Check(Rejects(std::vector<std::uint8_t>(0xFF, 0)),
          "rejects a truncated header");

    auto past_eof = good;
    PutBE32(past_eof, 0x90, 0x1000);
    Check(Rejects(past_eof), "rejects section data extending past EOF");

    auto header_alias = good;
    PutBE32(header_alias, 0x00, 0xFC);
    Check(Rejects(header_alias), "rejects sections that point into the header");

    auto address_wrap = good;
    PutBE32(address_wrap, 0x48, 0xFFFFFFFC);
    PutBE32(address_wrap, 0x90, 8);
    Check(Rejects(address_wrap), "rejects guest-address overflow");

    auto overlap_memory = good;
    PutBE32(overlap_memory, 0x64, 0x80004004);
    Check(Rejects(overlap_memory), "rejects overlapping guest sections");

    auto overlap_file = good;
    PutBE32(overlap_file, 0x1C, 0x104);
    Check(Rejects(overlap_file), "rejects overlapping file ranges");

    auto overlap_bss_data = good;
    PutBE32(overlap_bss_data, 0xD8, 0x80005002);
    Check(double_rock::dol::Parse(overlap_bss_data.data(), overlap_bss_data.size(),
                                  image, error),
          "accepts BSS overlapping an initialized data section");

    auto overlap_bss_text = good;
    PutBE32(overlap_bss_text, 0xD8, 0x80004004);
    Check(Rejects(overlap_bss_text), "rejects BSS overlapping executable text");

    auto bad_entry = good;
    PutBE32(bad_entry, 0xE0, 0x80005000);
    Check(Rejects(bad_entry), "requires the entry point to be in text");

    std::printf("\n%d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
