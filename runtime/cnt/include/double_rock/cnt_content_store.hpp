#ifndef DOUBLE_ROCK_CNT_CONTENT_STORE_HPP
#define DOUBLE_ROCK_CNT_CONTENT_STORE_HPP

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace double_rock {
namespace cnt {

enum class Result {
    Ok = 0,
    InvalidArgument,
    IoError,
    InvalidTmd,
    TitleIdMismatch,
    DuplicateContentId,
    DuplicateContentIndex,
    NotMounted,
    ContentNotFound,
    UnsupportedContentType,
    OptionalContentDisabled,
    ContentFileMissing,
    ContentSizeMismatch,
    InvalidHandle,
    OffsetOutOfRange,
    ReadError
};

const char* result_name(Result result);

struct ContentRecord {
    std::uint32_t content_id;
    std::uint16_t index;
    std::uint16_t type;
    std::uint64_t size;
    std::uint8_t sha1[20];
};

// A file-backed implementation of the content-index lookup/read operations
// needed by the game's CNT content path. It consumes already-extracted APP
// files; it does not decrypt WAD content or emulate the full Nintendo CNT ABI.
class ContentStore {
public:
    typedef std::uint32_t Handle;

    ContentStore();
    ~ContentStore();

    ContentStore(const ContentStore&) = delete;
    ContentStore& operator=(const ContentStore&) = delete;

    // Mount an extracted title. TMD records are mapped by their content index;
    // the matching file is <content-id-as-8-hex-digits>.app in app_directory.
    // expected_title_id == 0 disables the title-ID equality check.
    Result mount(const std::string& tmd_path,
                 const std::string& app_directory,
                 std::uint64_t expected_title_id);
    void unmount();

    bool mounted() const;
    std::uint64_t title_id() const;
    std::size_t content_count() const;
    const ContentRecord* find_by_index(std::uint16_t index) const;
    const ContentRecord* record_at(std::size_t ordinal) const;

    // Optional DLC records (TMD type 0x4001) are only exposed when explicitly
    // enabled by the caller. Normal records (0x0001) are always eligible.
    Result open(std::uint16_t content_index,
                bool allow_optional_dlc,
                Handle* out_handle);
    Result content_size(Handle handle, std::uint64_t* out_size) const;
    Result read(Handle handle,
                std::uint64_t offset,
                void* destination,
                std::size_t requested,
                std::size_t* out_read);
    Result close(Handle handle);

private:
    struct OpenFile {
        Handle handle;
        std::FILE* file;
        std::uint64_t size;
    };

    std::string app_directory_;
    std::uint64_t title_id_;
    bool mounted_;
    Handle next_handle_;
    std::vector<ContentRecord> records_;
    std::vector<OpenFile> open_files_;

    OpenFile* find_open(Handle handle);
    const OpenFile* find_open(Handle handle) const;
    Handle allocate_handle();
};

} // namespace cnt
} // namespace double_rock

#endif
