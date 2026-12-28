#include "double_rock/dol_image.hpp"

#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {
void PrintHex(std::uint32_t value)
{
    std::cout << "0x" << std::uppercase << std::hex << std::setw(8)
              << std::setfill('0') << value << std::dec;
}

bool ReadFile(const std::string& path, std::vector<std::uint8_t>& bytes)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        std::cerr << "error: cannot open '" << path << "'\n";
        return false;
    }
    input.seekg(0, std::ios::end);
    const std::streamoff length = input.tellg();
    if (length < 0) {
        std::cerr << "error: cannot determine file size\n";
        return false;
    }
    if (static_cast<unsigned long long>(length) > 0xFFFFFFFFull) {
        std::cerr << "error: DOL file exceeds 32-bit file-offset limits\n";
        return false;
    }
    input.seekg(0, std::ios::beg);
    bytes.assign(std::istreambuf_iterator<char>(input), {});
    if (!input.eof() && input.fail()) {
        std::cerr << "error: failed while reading input file\n";
        return false;
    }
    return true;
}

void Usage(const char* program)
{
    std::cerr << "Usage: " << program << " [--json] <input.dol>\n";
}
} // namespace

int main(int argc, char** argv)
{
    bool json = false;
    std::string path;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--json") json = true;
        else if (path.empty()) path = arg;
        else { Usage(argv[0]); return 2; }
    }
    if (path.empty()) { Usage(argv[0]); return 2; }

    std::vector<std::uint8_t> bytes;
    if (!ReadFile(path, bytes)) return 1;

    double_rock::dol::Image image;
    std::string error;
    if (!double_rock::dol::Parse(bytes.data(), bytes.size(), image, error)) {
        std::cerr << "DOL_INVALID: " << error << "\n";
        return 1;
    }

    if (json) {
        std::cout << "{\n  \"file_size\": " << image.file_size
                  << ",\n  \"entry_point\": \"0x" << std::hex << std::uppercase
                  << image.entry_point << std::dec << "\",\n"
                  << "  \"text_sections\": " << image.text_section_count()
                  << ",\n  \"data_sections\": " << image.data_section_count()
                  << ",\n  \"loaded_bytes\": " << image.loaded_file_bytes()
                  << ",\n  \"bss_address\": \"0x" << std::hex << std::uppercase
                  << image.bss.address << "\",\n  \"bss_size\": "
                  << std::dec << image.bss.size << ",\n  \"sections\": [\n";
        for (std::size_t i = 0; i < image.sections.size(); ++i) {
            const auto& s = image.sections[i];
            std::cout << "    {\"kind\": \""
                      << double_rock::dol::SectionKindName(s.kind)
                      << "\", \"index\": " << static_cast<unsigned>(s.index)
                      << ", \"file_offset\": " << s.file_offset
                      << ", \"load_address\": \"0x" << std::hex << std::uppercase
                      << s.load_address << "\", \"size\": " << std::dec << s.size
                      << "}" << (i + 1 == image.sections.size() ? "\n" : ",\n");
        }
        std::cout << "  ]\n}\n";
    } else {
        std::cout << "DOL_VALID\nfile_size=" << image.file_size
                  << "\nentry_point=";
        PrintHex(image.entry_point);
        std::cout << "\ntext_sections=" << image.text_section_count()
                  << "\ndata_sections=" << image.data_section_count()
                  << "\nloaded_bytes=" << image.loaded_file_bytes()
                  << "\nbss_address=";
        PrintHex(image.bss.address);
        std::cout << "\nbss_size=" << image.bss.size << "\n";
        for (const auto& s : image.sections) {
            std::cout << double_rock::dol::SectionKindName(s.kind)
                      << '[' << static_cast<unsigned>(s.index) << "] file=";
            PrintHex(s.file_offset);
            std::cout << " load=";
            PrintHex(s.load_address);
            std::cout << " size=" << s.size << "\n";
        }
    }
    return 0;
}
