#ifndef DOUBLE_ROCK_U8_ARCHIVE_HPP
#define DOUBLE_ROCK_U8_ARCHIVE_HPP

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace double_rock {
namespace cnt {

// Bounded reader for Nintendo U8 archives. Paths are relative to the archive
// root and use '/' separators. The archive bytes remain owned by this object.
class U8Archive {
public:
    struct DirectoryEntry {
        std::string name;
        bool is_directory;
    };

    bool parse(const std::vector<std::uint8_t>& bytes, std::string& error);
    bool read_file(const std::string& path, std::uint64_t offset,
                   void* destination, std::size_t requested,
                   std::size_t* out_read, std::string& error) const;
    bool file_size(const std::string& path, std::uint64_t* out_size) const;
    bool contains(const std::string& path) const;
    bool list_directory(const std::string& path,
                        std::vector<DirectoryEntry>* entries) const;
    std::size_t file_count() const noexcept { return files_.size(); }
    std::size_t archive_size() const noexcept { return bytes_.size(); }

private:
    struct FileEntry {
        std::uint32_t offset;
        std::uint32_t size;
    };

    std::vector<std::uint8_t> bytes_;
    std::map<std::string, FileEntry> files_;
    std::set<std::string> directories_;
};

} // namespace cnt
} // namespace double_rock

#endif
