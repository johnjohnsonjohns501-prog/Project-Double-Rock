#include "double_rock/cnt_guest_api.hpp"

#include <algorithm>
#include <climits>
#include <limits>
#include <utility>

namespace double_rock {
namespace cnt {
namespace {
const std::size_t kMaxArchiveBytes = 64u * 1024u * 1024u;
const std::size_t kMaxGuestPathBytes = 4096u;
const std::int32_t kGuestFailure = -1;

bool AddAddress(std::uint32_t base, std::size_t offset, std::uint32_t* result) {
    if (result == NULL || offset > std::numeric_limits<std::uint32_t>::max() - base)
        return false;
    *result = base + static_cast<std::uint32_t>(offset);
    return true;
}

constexpr std::uint32_t kMm9FileCountOffset = 0x2028u;
constexpr std::uint32_t kMm9FileNamesOffset = 0x2430u;
constexpr std::uint32_t kMm9FileNameStride = 0x50u;
constexpr std::uint32_t kMm9FileNameCapacity = 0x100u;
constexpr std::uint32_t kMm9DirEntryTypeOffset = 0x08u;
constexpr std::uint32_t kMm9DirEntryNameOffset = 0x0Cu;
} // namespace

GuestCntApi::GuestCntApi(ContentStore& store, const GuestMemoryAccess& memory)
    : store_(store), memory_(memory), initialized_(false) {}

void GuestCntApi::set_result(std::uint32_t gpr[32], std::int32_t result) {
    gpr[3] = static_cast<std::uint32_t>(result);
}

void GuestCntApi::reset() {
    file_infos_.clear();
    directory_handles_.clear();
    content_handles_.clear();
    initialized_ = false;
}

GuestCntApi::ContentHandle* GuestCntApi::find_content_handle(std::uint32_t address) {
    for (std::size_t i = 0; i < content_handles_.size(); ++i)
        if (content_handles_[i].guest_address == address) return &content_handles_[i];
    return NULL;
}

const GuestCntApi::ContentHandle* GuestCntApi::find_content_handle(
    std::uint32_t address) const {
    for (std::size_t i = 0; i < content_handles_.size(); ++i)
        if (content_handles_[i].guest_address == address) return &content_handles_[i];
    return NULL;
}

GuestCntApi::FileInfo* GuestCntApi::find_file_info(std::uint32_t address) {
    for (std::size_t i = 0; i < file_infos_.size(); ++i)
        if (file_infos_[i].guest_address == address) return &file_infos_[i];
    return NULL;
}

const GuestCntApi::FileInfo* GuestCntApi::find_file_info(std::uint32_t address) const {
    for (std::size_t i = 0; i < file_infos_.size(); ++i)
        if (file_infos_[i].guest_address == address) return &file_infos_[i];
    return NULL;
}

GuestCntApi::DirectoryHandle* GuestCntApi::find_directory_handle(
    std::uint32_t address) {
    for (std::size_t i = 0; i < directory_handles_.size(); ++i)
        if (directory_handles_[i].guest_address == address)
            return &directory_handles_[i];
    return NULL;
}

const GuestCntApi::DirectoryHandle* GuestCntApi::find_directory_handle(
    std::uint32_t address) const {
    for (std::size_t i = 0; i < directory_handles_.size(); ++i)
        if (directory_handles_[i].guest_address == address)
            return &directory_handles_[i];
    return NULL;
}

void GuestCntApi::erase_files_for_content_handle(std::uint32_t address) {
    file_infos_.erase(std::remove_if(file_infos_.begin(), file_infos_.end(),
        [address](const FileInfo& info) {
            return info.content_handle_address == address;
        }), file_infos_.end());
    directory_handles_.erase(std::remove_if(directory_handles_.begin(),
        directory_handles_.end(), [address](const DirectoryHandle& directory) {
            return directory.content_handle_address == address;
        }), directory_handles_.end());
}

bool GuestCntApi::read_guest_string(std::uint32_t address,
                                    std::string* value) const {
    if (value == NULL || address == 0u || memory_.read == NULL) return false;
    std::string parsed;
    parsed.reserve(64u);
    for (std::size_t i = 0; i < kMaxGuestPathBytes; ++i) {
        std::uint32_t current = 0;
        if (!AddAddress(address, i, &current)) return false;
        char c = 0;
        if (!memory_.read(memory_.context, current, &c, 1u)) return false;
        if (c == '\0') {
            if (parsed.empty()) return false;
            *value = parsed;
            return true;
        }
        parsed.push_back(c);
    }
    return false;
}

bool GuestCntApi::read_guest_u32(std::uint32_t address,
                                 std::uint32_t* value) const {
    if (value == NULL || memory_.read == NULL) return false;
    std::uint8_t bytes[4] = {};
    if (!memory_.read(memory_.context, address, bytes, sizeof(bytes))) return false;
    *value = (static_cast<std::uint32_t>(bytes[0]) << 24u) |
             (static_cast<std::uint32_t>(bytes[1]) << 16u) |
             (static_cast<std::uint32_t>(bytes[2]) << 8u) |
             static_cast<std::uint32_t>(bytes[3]);
    return true;
}

bool GuestCntApi::write_guest_u32(std::uint32_t address,
                                  std::uint32_t value) const {
    if (memory_.write == NULL) return false;
    const std::uint8_t bytes[4] = {
        static_cast<std::uint8_t>(value >> 24u),
        static_cast<std::uint8_t>(value >> 16u),
        static_cast<std::uint8_t>(value >> 8u),
        static_cast<std::uint8_t>(value)};
    return memory_.write(memory_.context, address, bytes, sizeof(bytes));
}

bool GuestCntApi::load_archive(ContentStore& store,
                               std::uint16_t content_index,
                               U8Archive* archive, std::string& error) {
    if (archive == NULL) {
        error = "U8 archive output is null";
        return false;
    }
    ContentStore::Handle handle = 0;
    Result result = store.open(content_index, true, &handle);
    if (result != Result::Ok) {
        error = std::string("CNT content open failed: ") + result_name(result);
        return false;
    }

    std::uint64_t size = 0;
    result = store.content_size(handle, &size);
    if (result != Result::Ok || size < 0x20u || size > kMaxArchiveBytes ||
        size > std::numeric_limits<std::size_t>::max()) {
        store.close(handle);
        error = "CNT APP size is invalid or exceeds the U8 archive limit";
        return false;
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    std::size_t got = 0;
    result = store.read(handle, 0u, &bytes[0], bytes.size(), &got);
    const Result close_result = store.close(handle);
    if (result != Result::Ok || got != bytes.size() || close_result != Result::Ok) {
        error = "CNT APP could not be read completely";
        return false;
    }
    return archive->parse(bytes, error);
}

bool GuestCntApi::dispatch(GuestCntCall call, std::uint32_t gpr[32],
                           std::string& error) {
    error.clear();
    if (gpr == NULL) {
        error = "PowerPC GPR array is null";
        return false;
    }
    switch (call) {
    case GuestCntCall::Init:
        // CNTInit in the MM9 image is guarded by a one-time global flag. Keep
        // an already-live host handle table intact on repeated calls.
        if (!initialized_) {
            reset();
            initialized_ = true;
        }
        set_result(gpr, 0);
        return true;

    case GuestCntCall::InitHandle:
    case GuestCntCall::InitHandleTitle: {
        const bool dlc = call == GuestCntCall::InitHandleTitle;
        const std::uint32_t content_index_arg = dlc ? gpr[5] : gpr[3];
        const std::uint32_t guest_handle_address = dlc ? gpr[6] : gpr[4];
        const std::uint64_t title =
            (static_cast<std::uint64_t>(gpr[3]) << 32u) | gpr[4];
        if (dlc && (dlc_store_ == NULL || !dlc_store_->mounted() ||
                    dlc_store_->title_id() != title)) {
            set_result(gpr, kGuestFailure);
            error = "CNTInitHandleTitle names a title that is not available";
            return true;
        }
        ContentStore& store = dlc ? *dlc_store_ : store_;
        if (!initialized_ || guest_handle_address == 0u || content_index_arg > 0xFFFFu ||
            !store.mounted()) {
            set_result(gpr, kGuestFailure);
            error = "CNTInitHandle has invalid state, pointer, or content index";
            return true;
        }
        const ContentRecord* record = store.find_by_index(
            static_cast<std::uint16_t>(content_index_arg));
        if (record == NULL || (record->type != 0x0001u && record->type != 0x4001u &&
                               record->type != 0x8001u)) {
            set_result(gpr, kGuestFailure);
            error = "CNTInitHandle content index is absent or has an unsupported TMD type";
            return true;
        }
        U8Archive archive;
        if (!load_archive(store, static_cast<std::uint16_t>(content_index_arg), &archive, error)) {
            set_result(gpr, kGuestFailure);
            return true;
        }
        erase_files_for_content_handle(guest_handle_address);
        ContentHandle* existing = find_content_handle(guest_handle_address);
        if (existing != NULL) {
            existing->content_index = static_cast<std::uint16_t>(content_index_arg);
            existing->archive = std::move(archive);
        } else {
            content_handles_.push_back(ContentHandle{
                guest_handle_address, static_cast<std::uint16_t>(content_index_arg),
                std::move(archive)});
        }
        if (dlc) ++dlc_handles_opened_;
        set_result(gpr, 0);
        return true;
    }

    case GuestCntCall::OpenDir: {
        const std::uint32_t guest_handle_address = gpr[3];
        // Retail MM9 (0x800AAFCC) passes the directory path in r4, "." for
        // the archive root. It is not an fopen-style mode string.
        const std::uint32_t path_address = gpr[4];
        const std::uint32_t guest_directory_address = gpr[5];
        const ContentHandle* handle = find_content_handle(guest_handle_address);
        std::string path;
        std::uint32_t name_slot = 0u;
        std::vector<U8Archive::DirectoryEntry> entries;
        const std::uint32_t count_address = file_table_ + kMm9FileCountOffset;
        if (!initialized_ || handle == NULL || guest_directory_address == 0u ||
            (guest_directory_address & 3u) != 0u ||
            !read_guest_string(path_address, &path) ||
            !read_guest_u32(count_address, &name_slot) ||
            name_slot >= kMm9FileNameCapacity ||
            !handle->archive.list_directory(path == "." ? "" : path, &entries)) {
            // The retail caller treats zero as an open failure (it tests
            // `CNTOpenDir(...) == 0`), so preserve that boolean ABI here.
            set_result(gpr, 0);
            error = "CNTOpenDir received an invalid handle, path, directory, or file table";
            return true;
        }
        directory_handles_.erase(std::remove_if(directory_handles_.begin(),
            directory_handles_.end(), [guest_directory_address](
                const DirectoryHandle& directory) {
                return directory.guest_address == guest_directory_address;
            }), directory_handles_.end());
        directory_handles_.push_back(DirectoryHandle{
            guest_directory_address, guest_handle_address, entries, 0u, name_slot});
        // Retail MM9 treats zero as open failure and any nonzero value as success.
        set_result(gpr, 1);
        return true;
    }

    case GuestCntCall::ReadDir: {
        const std::uint32_t guest_directory_address = gpr[3];
        const std::uint32_t guest_entry_address = gpr[4];
        DirectoryHandle* directory = find_directory_handle(guest_directory_address);
        if (directory == NULL || guest_entry_address == 0u ||
            (guest_entry_address & 3u) != 0u) {
            set_result(gpr, 0);
            error = "CNTReadDir received an unknown directory or invalid entry pointer";
            return true;
        }
        if (directory->cursor >= directory->entries.size()) {
            set_result(gpr, 0);
            return true;
        }
        const U8Archive::DirectoryEntry& entry =
            directory->entries[directory->cursor++];
        const std::uint32_t type = entry.is_directory ? 1u : 0u;
        std::uint32_t name_pointer = 0u;
        if (!entry.is_directory) {
            if (entry.name.size() >= kMm9FileNameStride) {
                set_result(gpr, 0);
                error = "CNTReadDir encountered a filename too long for MM9's 0x50-byte table";
                return true;
            }
            if (directory->name_slot + 1u >= kMm9FileNameCapacity) {
                // The retail caller checks n+1 against 0x100 immediately after
                // seeing a regular-file entry, before dereferencing ent.name.
                name_pointer = 0u;
            } else {
                const std::uint64_t slot_offset =
                    static_cast<std::uint64_t>(directory->name_slot) * kMm9FileNameStride;
                const std::uint64_t name_address64 =
                    static_cast<std::uint64_t>(file_table_) +
                    kMm9FileNamesOffset + slot_offset;
                if (name_address64 > std::numeric_limits<std::uint32_t>::max()) {
                    set_result(gpr, 0);
                    error = "CNTReadDir filename address overflows guest memory";
                    return true;
                }
                name_pointer = static_cast<std::uint32_t>(name_address64);
                std::vector<char> name(entry.name.begin(), entry.name.end());
                name.push_back('\0');
                if (memory_.write == NULL ||
                    !memory_.write(memory_.context, name_pointer,
                                   name.data(), name.size())) {
                    set_result(gpr, 0);
                    error = "CNTReadDir could not write the filename into MM9's file table";
                    return true;
                }
                ++directory->name_slot;
            }
        }
        std::uint32_t type_address = 0u;
        std::uint32_t name_address = 0u;
        if (!AddAddress(guest_entry_address, kMm9DirEntryTypeOffset, &type_address) ||
            !AddAddress(guest_entry_address, kMm9DirEntryNameOffset, &name_address) ||
            !write_guest_u32(type_address, type) ||
            !write_guest_u32(name_address, name_pointer)) {
            set_result(gpr, 0);
            error = "CNTReadDir could not write the guest directory entry";
            return true;
        }
        set_result(gpr, 1);
        return true;
    }

    case GuestCntCall::CloseDir: {
        const std::uint32_t guest_directory_address = gpr[3];
        const std::size_t old_size = directory_handles_.size();
        directory_handles_.erase(std::remove_if(directory_handles_.begin(),
            directory_handles_.end(), [guest_directory_address](
                const DirectoryHandle& directory) {
                return directory.guest_address == guest_directory_address;
            }), directory_handles_.end());
        // Like DVDCloseDir: nonzero on success, zero on failure.
        set_result(gpr, directory_handles_.size() != old_size ? 1 : 0);
        if (directory_handles_.size() == old_size)
            error = "CNTCloseDir received an unknown directory handle";
        return true;
    }

    case GuestCntCall::Open: {
        const std::uint32_t guest_handle_address = gpr[3];
        const std::uint32_t filename_address = gpr[4];
        const std::uint32_t file_info_address = gpr[5];
        ContentHandle* handle = find_content_handle(guest_handle_address);
        std::string path;
        if (!initialized_ || handle == NULL || file_info_address == 0u ||
            !read_guest_string(filename_address, &path)) {
            set_result(gpr, kGuestFailure);
            error = "CNTOpen received an invalid handle, path, or CNTFileInfo pointer";
            return true;
        }
        std::uint64_t size = 0;
        if (!handle->archive.file_size(path, &size) || size > UINT32_MAX) {
            file_infos_.erase(std::remove_if(file_infos_.begin(), file_infos_.end(),
                [file_info_address](const FileInfo& info) {
                    return info.guest_address == file_info_address;
                }), file_infos_.end());
            set_result(gpr, kGuestFailure);
            error = "CNTOpen could not find the requested U8 member";
            return true;
        }
        file_infos_.erase(std::remove_if(file_infos_.begin(), file_infos_.end(),
            [file_info_address](const FileInfo& info) {
                return info.guest_address == file_info_address;
            }), file_infos_.end());
        file_infos_.push_back(FileInfo{file_info_address, guest_handle_address, path, size, 0u});
        set_result(gpr, 0);
        return true;
    }

    case GuestCntCall::GetLength: {
        const FileInfo* info = find_file_info(gpr[3]);
        gpr[3] = info == NULL ? 0u : static_cast<std::uint32_t>(info->size);
        if (info == NULL) error = "CNTGetLength received an unknown CNTFileInfo pointer";
        return true;
    }

    case GuestCntCall::Read:
    case GuestCntCall::ReadSequential: {
        const std::uint32_t file_info_address = gpr[3];
        const std::uint32_t destination_address = gpr[4];
        const std::uint32_t requested = gpr[5];
        FileInfo* info = find_file_info(file_info_address);
        const ContentHandle* handle = info == NULL ? NULL :
            find_content_handle(info->content_handle_address);
        if (info == NULL || handle == NULL || memory_.write == NULL ||
            (requested != 0u && destination_address == 0u)) {
            set_result(gpr, kGuestFailure);
            error = "CNTRead received an invalid file, buffer, or memory callback";
            return true;
        }
        // The generic API variant accepts an explicit byte offset in r6. The
        // MM9 retail entry at 0x801E27AC instead advances the file-info cursor
        // and does not consume r6; the bridge uses ReadSequential for that ABI.
        const std::uint64_t offset = call == GuestCntCall::Read
            ? static_cast<std::uint64_t>(gpr[6]) : info->read_offset;
        if (offset > info->size) {
            set_result(gpr, kGuestFailure);
            error = "CNTRead offset exceeds file length";
            return true;
        }
        const std::uint64_t remaining = info->size - offset;
        const std::size_t amount = remaining < requested
            ? static_cast<std::size_t>(remaining) : static_cast<std::size_t>(requested);
        if (amount == 0u) {
            set_result(gpr, 0);
            return true;
        }
        std::vector<std::uint8_t> temporary(amount);
        std::size_t got = 0;
        if (!handle->archive.read_file(info->path, offset, &temporary[0], amount,
                                       &got, error) || got != amount ||
            !memory_.write(memory_.context, destination_address, &temporary[0], got)) {
            set_result(gpr, kGuestFailure);
            if (error.empty()) error = "CNTRead could not write all bytes to guest memory";
            return true;
        }
        if (call == GuestCntCall::ReadSequential)
            info->read_offset += got;
        set_result(gpr, static_cast<std::int32_t>(got));
        return true;
    }

    case GuestCntCall::CloseHandle: {
        const std::uint32_t guest_handle_address = gpr[3];
        std::vector<ContentHandle>::iterator it = std::find_if(
            content_handles_.begin(), content_handles_.end(),
            [guest_handle_address](const ContentHandle& handle) {
                return handle.guest_address == guest_handle_address;
            });
        if (it == content_handles_.end()) {
            set_result(gpr, kGuestFailure);
            error = "CNTCloseHandle received an unknown CNTHandle pointer";
            return true;
        }
        erase_files_for_content_handle(guest_handle_address);
        content_handles_.erase(it);
        set_result(gpr, 0);
        return true;
    }

    case GuestCntCall::Close: {
        const std::uint32_t file_info_address = gpr[3];
        const std::size_t old_size = file_infos_.size();
        file_infos_.erase(std::remove_if(file_infos_.begin(), file_infos_.end(),
            [file_info_address](const FileInfo& info) {
                return info.guest_address == file_info_address;
            }), file_infos_.end());
        const bool closed = file_infos_.size() != old_size;
        set_result(gpr, closed ? 0 : kGuestFailure);
        if (!closed) error = "CNTClose received an unknown CNTFileInfo pointer";
        return true;
    }
    }
    error = "unknown CNT API call identifier";
    return false;
}

} // namespace cnt
} // namespace double_rock
