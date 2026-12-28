#ifndef DOUBLE_ROCK_CNT_GUEST_API_HPP
#define DOUBLE_ROCK_CNT_GUEST_API_HPP

#include "double_rock/cnt_content_store.hpp"
#include "double_rock/u8_archive.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace double_rock {
namespace cnt {

// Minimal guest-memory contract so the CNT HLE stays independent of the
// compiler's concrete GuestMemory implementation. Callbacks must transfer
// exactly `length` bytes or return false.
struct GuestMemoryAccess {
    void* context;
    bool (*read)(void* context, std::uint32_t address,
                 void* destination, std::size_t length);
    bool (*write)(void* context, std::uint32_t address,
                  const void* source, std::size_t length);
};

enum class GuestCntCall {
    Init,
    InitHandle,
    OpenDir,
    ReadDir,
    CloseDir,
    Open,
    GetLength,
    Read,
    ReadSequential,
    Close,
    CloseHandle,
    InitHandleTitle // DLC: title ID in r3:r4, then index and handle
};

// HLE compatibility layer for the CNT calls shown in Nintendo's WiiWare
// tutorial. Call identity is supplied by the caller (e.g. a later function
// hook); PowerPC EABI integer arguments are read from r3-r6 and results written
// to r3. CNTHandle/CNTFileInfo are treated as opaque guest addresses: no
// undocumented Nintendo structure layout is assumed or overwritten.
class GuestCntApi {
public:
    GuestCntApi(ContentStore& store, const GuestMemoryAccess& memory);

    // Returns false only for an unknown/invalid call configuration. A
    // recognized call always writes its result to gpr[3] (or zero for void
    // CNTInit) and returns true, including guest-visible operation failures.
    bool dispatch(GuestCntCall call, std::uint32_t gpr[32], std::string& error);

    // DR-152: the title's extracted DLC, or null when there is none. Must
    // outlive this object.
    void set_dlc_store(ContentStore* store) noexcept { dlc_store_ = store; }
    // Address of the game's own table of opened files.
    void set_file_table(std::uint32_t address) noexcept { file_table_ = address; }
    std::uint32_t dlc_handles_opened() const noexcept { return dlc_handles_opened_; }

    void reset();
    bool initialized() const noexcept { return initialized_; }
    std::size_t content_handle_count() const noexcept { return content_handles_.size(); }
    std::size_t file_info_count() const noexcept { return file_infos_.size(); }
    std::size_t directory_handle_count() const noexcept { return directory_handles_.size(); }

private:
    struct ContentHandle {
        std::uint32_t guest_address;
        std::uint16_t content_index;
        U8Archive archive;
    };
    struct FileInfo {
        std::uint32_t guest_address;
        std::uint32_t content_handle_address;
        std::string path;
        std::uint64_t size;
        std::uint64_t read_offset;
    };
    struct DirectoryHandle {
        std::uint32_t guest_address;
        std::uint32_t content_handle_address;
        std::vector<U8Archive::DirectoryEntry> entries;
        std::size_t cursor;
        std::uint32_t name_slot;
    };

    ContentStore& store_;
    ContentStore* dlc_store_{nullptr};
    std::uint32_t file_table_{0x80383E70u}; // MM9
    std::uint32_t dlc_handles_opened_{0u};
    GuestMemoryAccess memory_;
    bool initialized_;
    std::vector<ContentHandle> content_handles_;
    std::vector<FileInfo> file_infos_;
    std::vector<DirectoryHandle> directory_handles_;

    ContentHandle* find_content_handle(std::uint32_t guest_address);
    const ContentHandle* find_content_handle(std::uint32_t guest_address) const;
    FileInfo* find_file_info(std::uint32_t guest_address);
    const FileInfo* find_file_info(std::uint32_t guest_address) const;
    DirectoryHandle* find_directory_handle(std::uint32_t guest_address);
    const DirectoryHandle* find_directory_handle(std::uint32_t guest_address) const;
    bool read_guest_string(std::uint32_t address, std::string* value) const;
    bool read_guest_u32(std::uint32_t address, std::uint32_t* value) const;
    bool write_guest_u32(std::uint32_t address, std::uint32_t value) const;
    bool load_archive(ContentStore& store, std::uint16_t content_index, U8Archive* archive,
                      std::string& error);
    void erase_files_for_content_handle(std::uint32_t guest_address);
    static void set_result(std::uint32_t gpr[32], std::int32_t result);
};

} // namespace cnt
} // namespace double_rock

#endif
