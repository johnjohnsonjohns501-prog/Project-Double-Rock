#include "double_rock/u8_archive.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <set>

namespace double_rock {
namespace cnt {
namespace {
const std::uint32_t kU8Magic = 0x55AA382Du;
const std::size_t kHeaderSize = 0x20u;
const std::size_t kNodeSize = 12u;
const std::size_t kMaxNodes = 100000u;

std::uint32_t ReadBe32(const std::uint8_t* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) |
           (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) |
           static_cast<std::uint32_t>(p[3]);
}

bool RangeFits(std::uint64_t offset, std::uint64_t length,
               std::uint64_t limit) {
    return offset <= limit && length <= limit - offset;
}

bool ReadName(const std::vector<std::uint8_t>& bytes,
              std::size_t strings_begin, std::size_t strings_end,
              std::uint32_t name_offset, std::string* name) {
    if (name == NULL || strings_begin > strings_end ||
        !RangeFits(static_cast<std::uint64_t>(strings_begin) + name_offset,
                   1u, strings_end)) return false;
    const std::size_t begin = strings_begin + name_offset;
    std::size_t end = begin;
    while (end < strings_end && bytes[end] != 0) ++end;
    if (end == strings_end) return false;
    name->assign(reinterpret_cast<const char*>(&bytes[begin]), end - begin);
    return true;
}

bool NormalizePath(const std::string& input, std::string* output) {
    if (output == NULL || input.empty() || input.size() > 4096u) return false;
    std::string path;
    path.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size() && (input[i] == '/' || input[i] == '\\')) ++i;
    for (; i < input.size(); ++i) {
        const char c = input[i] == '\\' ? '/' : input[i];
        if (c == '\0') return false;
        path.push_back(c);
    }
    while (!path.empty() && path[path.size() - 1] == '/') path.erase(path.size() - 1);
    if (path.empty()) return false;
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t slash = path.find('/', start);
        const std::size_t end = slash == std::string::npos ? path.size() : slash;
        const std::string part = path.substr(start, end - start);
        if (part.empty() || part == "." || part == "..") return false;
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    *output = path;
    return true;
}

// Normalizes a single node name that may itself hold a relative subpath.
// Benign components are dropped: empty ones ("a//b", trailing '/') and "." ones
// ("./a"). ".." is always rejected, as is NUL. `*out` may come back empty when
// the name consisted only of benign components (for example the name "."),
// which callers treat as an alias of the parent directory.
bool NormalizeNodeName(const std::string& name, std::string* out) {
    if (out == NULL || name.size() > 4096u) return false;
    std::string result;
    std::size_t start = 0;
    while (start <= name.size()) {
        std::size_t end = start;
        while (end < name.size() && name[end] != '/' && name[end] != '\\') ++end;
        const std::string part = name.substr(start, end - start);
        if (part.find('\0') != std::string::npos || part == "..") return false;
        if (!part.empty() && part != ".") {
            if (!result.empty()) result.push_back('/');
            result += part;
        }
        if (end == name.size()) break;
        start = end + 1;
    }
    *out = result;
    return true;
}

// Printable, bounded rendering of an untrusted name for error messages.
std::string DescribeName(const std::string& name) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    const std::size_t limit = std::min<std::size_t>(name.size(), 48u);
    for (std::size_t i = 0; i < limit; ++i) {
        const unsigned char c = static_cast<unsigned char>(name[i]);
        if (c >= 0x20u && c < 0x7Fu && c != '"') {
            out.push_back(static_cast<char>(c));
        } else {
            out += "\\x";
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 15u]);
        }
    }
    if (name.size() > limit) out += "...";
    return out;
}

struct DirectoryFrame {
    std::uint32_t node_index;
    std::uint32_t end_index;
    std::string path;
};
} // namespace

bool U8Archive::parse(const std::vector<std::uint8_t>& bytes,
                      std::string& error) {
    if (bytes.size() < kHeaderSize || ReadBe32(&bytes[0]) != kU8Magic) {
        error = "invalid U8 archive header or magic";
        return false;
    }
    const std::uint32_t root_offset = ReadBe32(&bytes[4]);
    const std::uint32_t header_size = ReadBe32(&bytes[8]);
    const std::uint32_t data_offset = ReadBe32(&bytes[12]);
    if (root_offset < kHeaderSize || !RangeFits(root_offset, kNodeSize, bytes.size()) ||
        header_size < kNodeSize || !RangeFits(root_offset, header_size, bytes.size()) ||
        data_offset > bytes.size()) {
        error = "U8 archive offsets are outside the input buffer";
        return false;
    }

    const std::uint32_t root_word = ReadBe32(&bytes[root_offset]);
    const bool root_is_directory = (root_word >> 24) == 1u;
    const std::uint32_t root_name_offset = root_word & 0x00FFFFFFu;
    const std::uint32_t root_parent = ReadBe32(&bytes[root_offset + 4u]);
    const std::uint32_t node_count = ReadBe32(&bytes[root_offset + 8u]);
    if (!root_is_directory || root_name_offset != 0u || root_parent != 0u ||
        node_count == 0u || node_count > kMaxNodes) {
        error = "U8 root node or node count is invalid";
        return false;
    }

    const std::uint64_t node_bytes = static_cast<std::uint64_t>(node_count) * kNodeSize;
    const std::uint64_t strings_begin64 = static_cast<std::uint64_t>(root_offset) + node_bytes;
    const std::uint64_t strings_end64 = static_cast<std::uint64_t>(root_offset) + header_size;
    if (!RangeFits(root_offset, node_bytes, static_cast<std::uint64_t>(root_offset) + header_size) ||
        strings_begin64 > strings_end64 || strings_end64 > bytes.size()) {
        error = "U8 node table or string table is truncated";
        return false;
    }
    const std::size_t strings_begin = static_cast<std::size_t>(strings_begin64);
    const std::size_t strings_end = static_cast<std::size_t>(strings_end64);

    std::vector<DirectoryFrame> stack;
    stack.push_back(DirectoryFrame{0u, node_count, std::string()});
    std::map<std::string, FileEntry> parsed_files;
    std::set<std::string> parsed_directories;
    std::set<std::string> all_paths;

    for (std::uint32_t index = 1u; index < node_count; ++index) {
        while (stack.size() > 1u && index >= stack.back().end_index)
            stack.pop_back();
        if (stack.empty()) {
            error = "U8 directory nesting is malformed";
            return false;
        }
        const std::uint64_t node_offset64 = static_cast<std::uint64_t>(root_offset) +
                                            static_cast<std::uint64_t>(index) * kNodeSize;
        if (!RangeFits(node_offset64, kNodeSize, bytes.size())) {
            error = "U8 node entry is truncated";
            return false;
        }
        const std::size_t node_offset = static_cast<std::size_t>(node_offset64);
        const std::uint32_t word0 = ReadBe32(&bytes[node_offset]);
        const std::uint32_t node_type = word0 >> 24;
        if (node_type > 1u) {
            error = "U8 node has an unsupported type";
            return false;
        }
        const bool is_directory = node_type == 1u;
        const std::uint32_t name_offset = word0 & 0x00FFFFFFu;
        const std::uint32_t word1 = ReadBe32(&bytes[node_offset + 4u]);
        const std::uint32_t word2 = ReadBe32(&bytes[node_offset + 8u]);
        std::string name;
        if (!ReadName(bytes, strings_begin, strings_end, name_offset, &name) ||
            name.empty()) {
            error = "U8 node has an invalid or unterminated name at node " +
                    std::to_string(index);
            return false;
        }
        // Some Nintendo U8 archives store a relative subpath in a single node
        // name rather than splitting every component into directory nodes.
        // Accept those names, but normalize the complete path and reject
        // absolute paths, empty components, and '.'/'..' traversal segments.
        if (name[0] == '/' || name[0] == '\\') {
            error = "U8 node name is absolute at node " + std::to_string(index);
            return false;
        }
        std::string relative;
        if (!NormalizeNodeName(name, &relative)) {
            error = "U8 node has an unsafe or malformed relative path at node " +
                    std::to_string(index) + " (name \"" + DescribeName(name) + "\")";
            return false;
        }
        // A directory whose name has no real components (for example ".")
        // aliases its parent: it contributes no path segment of its own.
        const bool alias_of_parent = relative.empty();
        if (alias_of_parent && !is_directory) {
            error = "U8 file node has no usable name at node " +
                    std::to_string(index) + " (name \"" + DescribeName(name) + "\")";
            return false;
        }
        const std::string path = alias_of_parent ? stack.back().path
            : (stack.back().path.empty() ? relative : stack.back().path + "/" + relative);
        if (!alias_of_parent && !all_paths.insert(path).second) {
            error = "U8 archive contains duplicate paths";
            return false;
        }

        if (is_directory) {
            if (!path.empty()) parsed_directories.insert(path);
            const std::uint32_t parent_index = word1;
            const std::uint32_t end_index = word2;
            if (parent_index != stack.back().node_index || end_index <= index ||
                end_index > node_count || end_index > stack.back().end_index) {
                error = "U8 directory parent or end index is invalid";
                return false;
            }
            stack.push_back(DirectoryFrame{index, end_index, path});
        } else {
            const std::uint32_t file_offset = word1;
            const std::uint32_t file_size = word2;
            if ((file_size != 0u && file_offset < data_offset) ||
                !RangeFits(file_offset, file_size, bytes.size())) {
                error = "U8 file data range is outside the archive";
                return false;
            }
            parsed_files.insert(std::make_pair(path, FileEntry{file_offset, file_size}));
        }
    }

    bytes_ = bytes;
    files_.swap(parsed_files);
    directories_.swap(parsed_directories);
    error.clear();
    return true;
}

bool U8Archive::file_size(const std::string& path,
                          std::uint64_t* out_size) const {
    if (out_size == NULL) return false;
    *out_size = 0;
    std::string normalized;
    if (!NormalizePath(path, &normalized)) return false;
    const std::map<std::string, FileEntry>::const_iterator it = files_.find(normalized);
    if (it == files_.end()) return false;
    *out_size = it->second.size;
    return true;
}

bool U8Archive::contains(const std::string& path) const {
    std::uint64_t ignored = 0;
    return file_size(path, &ignored);
}

bool U8Archive::list_directory(const std::string& path,
                               std::vector<DirectoryEntry>* entries) const {
    if (entries == NULL) return false;

    std::string normalized;
    if (path.empty() || path == "/") {
        normalized.clear();
    } else if (!NormalizePath(path, &normalized)) {
        return false;
    }

    const std::string prefix = normalized.empty() ? std::string()
                                                    : normalized + "/";
    if (!normalized.empty()) {
        bool is_directory = directories_.find(normalized) != directories_.end();
        if (!is_directory) {
            for (const auto& file : files_) {
                if (file.first.compare(0u, prefix.size(), prefix) == 0) {
                    is_directory = true;
                    break;
                }
            }
        }
        if (!is_directory) {
            for (const auto& directory : directories_) {
                if (directory.compare(0u, prefix.size(), prefix) == 0) {
                    is_directory = true;
                    break;
                }
            }
        }
        if (!is_directory) return false;
    }

    std::map<std::string, bool> children;
    const auto add_child = [&children, &prefix](const std::string& full_path,
                                                bool is_directory) {
        if (full_path.compare(0u, prefix.size(), prefix) != 0) return;
        const std::string remainder = full_path.substr(prefix.size());
        if (remainder.empty()) return;
        const std::size_t slash = remainder.find('/');
        if (slash == std::string::npos) {
            children[remainder] = is_directory;
        } else {
            children[remainder.substr(0u, slash)] = true;
        }
    };

    for (const auto& directory : directories_)
        add_child(directory, true);
    for (const auto& file : files_)
        add_child(file.first, false);

    std::vector<DirectoryEntry> result;
    result.reserve(children.size());
    for (const auto& child : children)
        result.push_back(DirectoryEntry{child.first, child.second});
    entries->swap(result);
    return true;
}

bool U8Archive::read_file(const std::string& path, std::uint64_t offset,
                          void* destination, std::size_t requested,
                          std::size_t* out_read, std::string& error) const {
    if (out_read == NULL || (requested != 0u && destination == NULL)) {
        error = "invalid U8 read arguments";
        return false;
    }
    *out_read = 0;
    std::string normalized;
    if (!NormalizePath(path, &normalized)) {
        error = "invalid U8 member path";
        return false;
    }
    const std::map<std::string, FileEntry>::const_iterator it = files_.find(normalized);
    if (it == files_.end()) {
        error = "U8 member was not found";
        return false;
    }
    const FileEntry& entry = it->second;
    if (offset > entry.size) {
        error = "U8 member read offset exceeds file length";
        return false;
    }
    if (requested == 0u || offset == entry.size) {
        error.clear();
        return true;
    }
    const std::uint64_t remaining = static_cast<std::uint64_t>(entry.size) - offset;
    const std::size_t amount = remaining < requested
        ? static_cast<std::size_t>(remaining) : requested;
    const std::uint64_t source_offset = static_cast<std::uint64_t>(entry.offset) + offset;
    if (!RangeFits(source_offset, amount, bytes_.size())) {
        error = "U8 member data range is invalid";
        return false;
    }
    std::memcpy(destination, &bytes_[static_cast<std::size_t>(source_offset)], amount);
    *out_read = amount;
    error.clear();
    return true;
}

} // namespace cnt
} // namespace double_rock
