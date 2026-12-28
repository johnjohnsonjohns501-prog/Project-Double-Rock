#include "double_rock/cnt_content_store.hpp"

#include <climits>
#include <cstdio>
#include <cstring>
#include <limits>
#include <set>
#include <vector>

namespace double_rock {
namespace cnt {
namespace {

const std::size_t kMaxTmdContents = 512;
const std::size_t kTmdRecordSize = 0x24;
const std::uint32_t kSigRsa4096 = 0x00010000u;
const std::uint32_t kSigRsa2048 = 0x00010001u;
const std::uint32_t kSigEcdsa = 0x00010002u;

bool read_file(const std::string& path, std::vector<std::uint8_t>* out) {
    if (out == NULL) return false;
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == NULL) return false;
    if (std::fseek(file, 0, SEEK_END) != 0) {
        std::fclose(file);
        return false;
    }
    const long end = std::ftell(file);
    if (end < 0 || std::fseek(file, 0, SEEK_SET) != 0) {
        std::fclose(file);
        return false;
    }
    out->resize(static_cast<std::size_t>(end));
    const std::size_t got = out->empty() ? 0 : std::fread(&(*out)[0], 1, out->size(), file);
    const bool ok = got == out->size() && std::ferror(file) == 0;
    std::fclose(file);
    return ok;
}

std::uint16_t read_be16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) | p[1]);
}

std::uint32_t read_be32(const std::uint8_t* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) |
           (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) |
           static_cast<std::uint32_t>(p[3]);
}

std::uint64_t read_be64(const std::uint8_t* p) {
    return (static_cast<std::uint64_t>(read_be32(p)) << 32) | read_be32(p + 4);
}

bool parse_tmd(const std::vector<std::uint8_t>& bytes,
               std::uint64_t* title_id,
               std::vector<ContentRecord>* records,
               Result* failure) {
    if (title_id == NULL || records == NULL || failure == NULL || bytes.size() < 4) {
        if (failure) *failure = Result::InvalidTmd;
        return false;
    }

    const std::uint32_t signature = read_be32(&bytes[0]);
    std::size_t payload = 0;
    switch (signature) {
        case kSigRsa4096: payload = 0x240; break;
        case kSigRsa2048: payload = 0x140; break;
        case kSigEcdsa: payload = 0x080; break;
        default:
            *failure = Result::InvalidTmd;
            return false;
    }

    // TMD payload fields: title ID at +0x4c, content count at +0x9e,
    // and 0x24-byte content records beginning at +0xa4.
    const std::size_t header_end = payload + 0xA4;
    if (bytes.size() < header_end) {
        *failure = Result::InvalidTmd;
        return false;
    }
    const std::uint64_t parsed_title_id = read_be64(&bytes[payload + 0x4C]);
    const std::uint16_t count = read_be16(&bytes[payload + 0x9E]);
    if (count > kMaxTmdContents ||
        static_cast<std::uint64_t>(header_end) +
            static_cast<std::uint64_t>(count) * kTmdRecordSize > bytes.size()) {
        *failure = Result::InvalidTmd;
        return false;
    }

    std::set<std::uint32_t> content_ids;
    std::set<std::uint16_t> content_indices;
    std::vector<ContentRecord> parsed;
    parsed.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i) {
        const std::size_t offset = header_end + static_cast<std::size_t>(i) * kTmdRecordSize;
        const std::uint8_t* row = &bytes[offset];
        ContentRecord item;
        item.content_id = read_be32(row);
        item.index = read_be16(row + 4);
        item.type = read_be16(row + 6);
        item.size = read_be64(row + 8);
        std::memcpy(item.sha1, row + 16, sizeof(item.sha1));
        if (!content_ids.insert(item.content_id).second) {
            *failure = Result::DuplicateContentId;
            return false;
        }
        if (!content_indices.insert(item.index).second) {
            *failure = Result::DuplicateContentIndex;
            return false;
        }
        parsed.push_back(item);
    }

    *title_id = parsed_title_id;
    records->swap(parsed);
    *failure = Result::Ok;
    return true;
}

std::string content_filename(std::uint32_t content_id) {
    char name[16];
    std::snprintf(name, sizeof(name), "%08x.app", static_cast<unsigned int>(content_id));
    return std::string(name);
}

} // namespace

const char* result_name(Result result) {
    switch (result) {
        case Result::Ok: return "OK";
        case Result::InvalidArgument: return "INVALID_ARGUMENT";
        case Result::IoError: return "IO_ERROR";
        case Result::InvalidTmd: return "INVALID_TMD";
        case Result::TitleIdMismatch: return "TITLE_ID_MISMATCH";
        case Result::DuplicateContentId: return "DUPLICATE_CONTENT_ID";
        case Result::DuplicateContentIndex: return "DUPLICATE_CONTENT_INDEX";
        case Result::NotMounted: return "NOT_MOUNTED";
        case Result::ContentNotFound: return "CONTENT_NOT_FOUND";
        case Result::UnsupportedContentType: return "UNSUPPORTED_CONTENT_TYPE";
        case Result::OptionalContentDisabled: return "OPTIONAL_CONTENT_DISABLED";
        case Result::ContentFileMissing: return "CONTENT_FILE_MISSING";
        case Result::ContentSizeMismatch: return "CONTENT_SIZE_MISMATCH";
        case Result::InvalidHandle: return "INVALID_HANDLE";
        case Result::OffsetOutOfRange: return "OFFSET_OUT_OF_RANGE";
        case Result::ReadError: return "READ_ERROR";
    }
    return "UNKNOWN_RESULT";
}

ContentStore::ContentStore()
    : title_id_(0), mounted_(false), next_handle_(1) {}

ContentStore::~ContentStore() {
    unmount();
}

Result ContentStore::mount(const std::string& tmd_path,
                           const std::string& app_directory,
                           std::uint64_t expected_title_id) {
    if (tmd_path.empty() || app_directory.empty()) return Result::InvalidArgument;

    std::vector<std::uint8_t> tmd;
    if (!read_file(tmd_path, &tmd)) return Result::IoError;

    std::uint64_t parsed_title_id = 0;
    std::vector<ContentRecord> parsed_records;
    Result parse_failure = Result::InvalidTmd;
    if (!parse_tmd(tmd, &parsed_title_id, &parsed_records, &parse_failure))
        return parse_failure;
    if (expected_title_id != 0 && parsed_title_id != expected_title_id)
        return Result::TitleIdMismatch;

    // Commit only after the new TMD has been fully validated. A failed mount
    // leaves an already-mounted title and its open handles intact.
    for (std::size_t i = 0; i < open_files_.size(); ++i)
        if (open_files_[i].file != NULL) std::fclose(open_files_[i].file);
    open_files_.clear();
    records_.swap(parsed_records);
    app_directory_ = app_directory;
    title_id_ = parsed_title_id;
    mounted_ = true;
    return Result::Ok;
}

void ContentStore::unmount() {
    for (std::size_t i = 0; i < open_files_.size(); ++i) {
        if (open_files_[i].file != NULL) std::fclose(open_files_[i].file);
    }
    open_files_.clear();
    records_.clear();
    app_directory_.clear();
    title_id_ = 0;
    mounted_ = false;
}

bool ContentStore::mounted() const { return mounted_; }
std::uint64_t ContentStore::title_id() const { return title_id_; }
std::size_t ContentStore::content_count() const { return records_.size(); }

const ContentRecord* ContentStore::find_by_index(std::uint16_t index) const {
    for (std::size_t i = 0; i < records_.size(); ++i)
        if (records_[i].index == index) return &records_[i];
    return NULL;
}

const ContentRecord* ContentStore::record_at(std::size_t ordinal) const {
    return ordinal < records_.size() ? &records_[ordinal] : NULL;
}

ContentStore::OpenFile* ContentStore::find_open(Handle handle) {
    for (std::size_t i = 0; i < open_files_.size(); ++i)
        if (open_files_[i].handle == handle) return &open_files_[i];
    return NULL;
}

const ContentStore::OpenFile* ContentStore::find_open(Handle handle) const {
    for (std::size_t i = 0; i < open_files_.size(); ++i)
        if (open_files_[i].handle == handle) return &open_files_[i];
    return NULL;
}

ContentStore::Handle ContentStore::allocate_handle() {
    for (std::uint64_t attempts = 0; attempts < std::numeric_limits<Handle>::max(); ++attempts) {
        Handle candidate = next_handle_++;
        if (candidate == 0) candidate = next_handle_++;
        if (find_open(candidate) == NULL) return candidate;
    }
    return 0;
}

Result ContentStore::open(std::uint16_t content_index,
                          bool allow_optional_dlc,
                          Handle* out_handle) {
    if (out_handle == NULL) return Result::InvalidArgument;
    *out_handle = 0;
    if (!mounted_) return Result::NotMounted;

    const ContentRecord* item = find_by_index(content_index);
    if (item == NULL) return Result::ContentNotFound;
    if (item->type == 0x4001 && !allow_optional_dlc)
        return Result::OptionalContentDisabled;
    // 0x8001 marks a normal content that NAND may share between titles. An
    // extracted WAD still carries it as an ordinary file.
    if (item->type != 0x0001 && item->type != 0x4001 && item->type != 0x8001)
        return Result::UnsupportedContentType;

    std::string path = app_directory_;
    if (!path.empty() && path[path.size() - 1] != '/' && path[path.size() - 1] != '\\')
        path += '/';
    path += content_filename(item->content_id);

    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == NULL) return Result::ContentFileMissing;
    if (std::fseek(file, 0, SEEK_END) != 0) {
        std::fclose(file);
        return Result::IoError;
    }
    const long end = std::ftell(file);
    if (end < 0 || std::fseek(file, 0, SEEK_SET) != 0) {
        std::fclose(file);
        return Result::IoError;
    }
    if (static_cast<std::uint64_t>(end) != item->size) {
        std::fclose(file);
        return Result::ContentSizeMismatch;
    }

    const Handle handle = allocate_handle();
    if (handle == 0) {
        std::fclose(file);
        return Result::IoError;
    }
    OpenFile opened;
    opened.handle = handle;
    opened.file = file;
    opened.size = item->size;
    open_files_.push_back(opened);
    *out_handle = handle;
    return Result::Ok;
}

Result ContentStore::content_size(Handle handle, std::uint64_t* out_size) const {
    if (out_size == NULL) return Result::InvalidArgument;
    *out_size = 0;
    const OpenFile* opened = find_open(handle);
    if (opened == NULL) return Result::InvalidHandle;
    *out_size = opened->size;
    return Result::Ok;
}

Result ContentStore::read(Handle handle,
                          std::uint64_t offset,
                          void* destination,
                          std::size_t requested,
                          std::size_t* out_read) {
    if (out_read == NULL || (requested != 0 && destination == NULL))
        return Result::InvalidArgument;
    *out_read = 0;
    OpenFile* opened = find_open(handle);
    if (opened == NULL) return Result::InvalidHandle;
    if (offset > opened->size) return Result::OffsetOutOfRange;
    if (requested == 0 || offset == opened->size) return Result::Ok;
    if (offset > static_cast<std::uint64_t>(LONG_MAX)) return Result::OffsetOutOfRange;

    const std::uint64_t remaining = opened->size - offset;
    const std::size_t amount = remaining < requested
        ? static_cast<std::size_t>(remaining) : requested;
    if (std::fseek(opened->file, static_cast<long>(offset), SEEK_SET) != 0)
        return Result::ReadError;
    const std::size_t got = std::fread(destination, 1, amount, opened->file);
    *out_read = got;
    if (got != amount && std::ferror(opened->file)) return Result::ReadError;
    return Result::Ok;
}

Result ContentStore::close(Handle handle) {
    for (std::size_t i = 0; i < open_files_.size(); ++i) {
        if (open_files_[i].handle == handle) {
            const int rc = std::fclose(open_files_[i].file);
            open_files_.erase(open_files_.begin() + static_cast<std::ptrdiff_t>(i));
            return rc == 0 ? Result::Ok : Result::IoError;
        }
    }
    return Result::InvalidHandle;
}

} // namespace cnt
} // namespace double_rock
