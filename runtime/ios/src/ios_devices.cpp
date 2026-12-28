#include "double_rock/ios_devices.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace double_rock {
namespace ios {
namespace {

constexpr std::uint32_t kWiiDiStatusRegister = 0xCD006000u;
constexpr std::uint32_t kWiiDiCoverRegister = 0xCD006004u;
constexpr std::uint32_t kWiiDiCommandBuffer0 = 0xCD006008u;
constexpr std::uint32_t kWiiDiCommandBuffer1 = 0xCD00600Cu;
constexpr std::uint32_t kWiiDiControlRegister = 0xCD00601Cu;
constexpr std::uint32_t kWiiDiImmediateBuffer = 0xCD006020u;
constexpr std::uint32_t kWiiDiCoverInterruptBit = 1u << 2u;
constexpr std::uint32_t kWiiHollywoodVideoDimming = 0xCD00001Cu;
constexpr std::uint32_t kWiiHollywoodVideoRegister20 = 0xCD000020u;
constexpr std::uint32_t kWiiHollywoodVideoRegister28 = 0xCD000028u;

void StoreBe16(std::vector<std::uint8_t>& bytes, std::size_t offset,
               std::uint16_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value >> 8u);
    bytes[offset + 1u] = static_cast<std::uint8_t>(value);
}


// A virtual US-region Wii setting.txt. This is deliberately a deterministic
// emulator identity, not an identity copied from or claimed to be a physical
// console. The 256-byte rotating-XOR encoding matches the Wii NAND format.
std::vector<std::uint8_t> MakeMm9SettingTxt() {
    std::vector<std::uint8_t> bytes(256u, 0u);
    std::size_t position = 0u;
    std::uint32_t key = 0x73B5DBFAu;
    const auto write_byte = [&](char value) {
        bytes[position++] = static_cast<std::uint8_t>(value) ^
                            static_cast<std::uint8_t>(key);
        key = (key << 1u) | (key >> 31u);
    };
    const std::array<std::string, 8> lines{{
        "AREA=USA\r\n", "MODEL=RVL-001(USA)\r\n", "DVD=0\r\n",
        "MPCH=0x7FFE\r\n", "CODE=LU\r\n", "SERNO=000000001\r\n",
        "VIDEO=NTSC\r\n", "GAME=US\r\n"}};
    for (const std::string& line : lines) {
        for (;;) {
            if (position + line.size() > bytes.size())
                return {};
            const std::size_t line_start = position;
            const std::uint32_t saved_key = key;
            bool encoded_nul = false;
            for (char c : line) {
                write_byte(c);
                encoded_nul = encoded_nul || bytes[position - 1u] == 0u;
            }
            if (!encoded_nul)
                break;
            position = line_start;
            key = saved_key;
            write_byte('\n');
        }
    }
    return bytes;
}

// Minimal, structurally valid SCv0 with the core display/language and remote
// defaults MM9 asks for during OS/IOS startup. Entry offsets and the 39-slot
// name lookup table follow the documented Wii SYSCONF layout.
std::vector<std::uint8_t> MakeMm9Sysconf() {
    struct Entry {
        const char* name;
        std::uint8_t type;
        std::vector<std::uint8_t> value;
        std::size_t lookup_index;
    };
    std::vector<Entry> entries;
    const auto add_byte = [&entries](const char* name, std::uint8_t value,
                                     std::size_t lookup) {
        entries.push_back(Entry{name, 3u, {value}, lookup});
    };
    const auto add_bool = [&entries](const char* name, bool value,
                                     std::size_t lookup) {
        entries.push_back(Entry{name, 7u,
            {static_cast<std::uint8_t>(value ? 1u : 0u)}, lookup});
    };
    const auto add_long = [&entries](const char* name, std::uint32_t value,
                                     std::size_t lookup) {
        std::vector<std::uint8_t> bytes(4u);
        bytes[0] = static_cast<std::uint8_t>(value >> 24u);
        bytes[1] = static_cast<std::uint8_t>(value >> 16u);
        bytes[2] = static_cast<std::uint8_t>(value >> 8u);
        bytes[3] = static_cast<std::uint8_t>(value);
        entries.push_back(Entry{name, 5u, std::move(bytes), lookup});
    };
    add_byte("IPL.LNG", 1u, 27u);   // English
    add_bool("IPL.AR", true, 37u);
    add_bool("IPL.PGS", true, 24u);
    add_bool("IPL.E60", true, 32u);
    add_bool("IPL.SSV", false, 23u);
    add_byte("IPL.SND", 1u, 21u);
    add_byte("BT.BAR", 1u, 5u);
    add_bool("BT.MOT", true, 6u);
    add_byte("BT.SPKV", 0x58u, 7u);
    add_long("BT.SENS", 3u, 8u);

    std::vector<std::uint8_t> bytes(0x4000u, 0u);
    bytes[0] = 'S'; bytes[1] = 'C'; bytes[2] = 'v'; bytes[3] = '0';
    StoreBe16(bytes, 4u, static_cast<std::uint16_t>(entries.size()));
    const std::size_t offsets_start = 6u;
    std::size_t cursor = offsets_start + 2u * (entries.size() + 1u);
    std::array<std::uint16_t, 39u> lookup{};
    for (std::size_t i = 0u; i < entries.size(); ++i) {
        const Entry& entry = entries[i];
        const std::size_t name_length = std::strlen(entry.name);
        if (name_length == 0u || name_length > 32u ||
            cursor + 1u + name_length + entry.value.size() >= 0x3FAEu)
            return {};
        StoreBe16(bytes, offsets_start + i * 2u,
                  static_cast<std::uint16_t>(cursor));
        bytes[cursor++] = static_cast<std::uint8_t>(
            (entry.type << 5u) | static_cast<std::uint8_t>(name_length - 1u));
        std::copy(entry.name, entry.name + name_length, bytes.begin() +
                  static_cast<std::ptrdiff_t>(cursor));
        cursor += name_length;
        std::copy(entry.value.begin(), entry.value.end(), bytes.begin() +
                  static_cast<std::ptrdiff_t>(cursor));
        cursor += entry.value.size();
        lookup[entry.lookup_index] = static_cast<std::uint16_t>(
            offsets_start + i * 2u);
    }
    StoreBe16(bytes, offsets_start + entries.size() * 2u,
              static_cast<std::uint16_t>(cursor));
    constexpr std::size_t lookup_offset = 0x3FAEu;
    for (std::size_t i = 0u; i < lookup.size(); ++i)
        StoreBe16(bytes, lookup_offset + i * 2u, lookup[i]);
    bytes[0x3FFCu] = 'S'; bytes[0x3FFDu] = 'C';
    bytes[0x3FFEu] = 'e'; bytes[0x3FFFu] = 'd';
    return bytes;
}

class StmImmediate final : public IosDevice {
public:
    IosResult Ioctl(IosMemory& memory, std::uint32_t command,
                    std::uint32_t in_buffer, std::uint32_t in_length,
                    std::uint32_t out_buffer, std::uint32_t out_length) override {
        switch (command) {
        case kStmIdle:
        case kStmWakeup:
            return IosResult::Ok();
        case kStmVideoDimming: {
            // STM_VIDimming consumes seven big-endian words in a 0x20-byte
            // input buffer and returns the three original register values
            // plus a flags word in a 0x20-byte output buffer.
            if (in_buffer == 0u || out_buffer == 0u ||
                (in_buffer & 3u) != 0u || (out_buffer & 3u) != 0u ||
                in_length < 0x20u || out_length < 0x20u)
                return IosResult::Ok(kIosEInvalid);

            std::array<std::uint32_t, 7u> input{};
            for (std::size_t i = 0u; i < input.size(); ++i) {
                if (!memory.Read32(in_buffer + static_cast<std::uint32_t>(i * 4u),
                                   input[i]))
                    return IosResult::Ok(kIosEInvalid);
            }

            std::array<std::uint32_t, 3u> original{};
            constexpr std::array<std::uint32_t, 3u> registers{{
                kWiiHollywoodVideoDimming, kWiiHollywoodVideoRegister20,
                kWiiHollywoodVideoRegister28}};
            for (std::size_t i = 0u; i < registers.size(); ++i) {
                if (!memory.guest().Read32(registers[i], original[i]))
                    return IosResult::Ok(kIosEInvalid);
            }

            std::uint32_t flags = 0u;
            for (std::size_t i = 0u; i < registers.size(); ++i) {
                const std::uint32_t mask = input[4u + i];
                const std::uint32_t updated =
                    (original[i] & mask) | (input[i] & ~mask);
                if (!memory.guest().Write32(registers[i], updated))
                    return IosResult::Ok(kIosEInvalid);
                if (mask != 0xFFFFFFFFu)
                    flags |= 1u << i;
            }

            for (std::size_t i = 0u; i < original.size(); ++i) {
                if (!memory.Write32(out_buffer + static_cast<std::uint32_t>(i * 4u),
                                    original[i]))
                    return IosResult::Ok(kIosEInvalid);
            }
            if (!memory.Write32(out_buffer + 12u, flags))
                return IosResult::Ok(kIosEInvalid);
            return IosResult::Ok();
        }
        default:
            return IosResult::Ok(kIosEInvalid);
        }
    }
};

class StmEventHook final : public IosDevice {
public:
    IosResult Ioctl(IosMemory&, std::uint32_t command, std::uint32_t, std::uint32_t,
                    std::uint32_t, std::uint32_t) override {
        if (command == kStmHookEvent) return IosResult::Pending();
        if (command == kStmUnhookEvent) return IosResult::Ok();
        return IosResult::Ok(kIosEInvalid);
    }
};

// Stateful /dev/di implementation for the observed MM9 startup commands.
// All DI commands use a 0x20-byte, 4-byte-aligned command block. The inquiry
// response is a documented virtual Wii-drive profile, not a claimed physical
// console identity. Commands that need unavailable disc contents remain
// unsupported.
class DiDevice final : public IosDevice {
public:
    IosResult Ioctl(IosMemory& memory, std::uint32_t command,
                    std::uint32_t in_buffer, std::uint32_t in_length,
                    std::uint32_t out_buffer, std::uint32_t out_length) override {
        if (in_buffer == 0u || (in_buffer & 3u) != 0u || in_length != 0x20u)
            return IosResult::Ok(kDiUnsupportedCommand);

        std::array<std::uint8_t, 0x20u> request{};
        if (!memory.ReadBytes(in_buffer, request.data(), request.size()))
            return IosResult::Ok(-1);
        if (request[0] != static_cast<std::uint8_t>(command))
            return IosResult::Ok(kDiUnsupportedCommand);

        switch (command) {
        case kDiIoctlInquiry: {
            if (out_buffer == 0u || (out_buffer & 3u) != 0u)
                return IosResult::Ok(kDiUnsupportedCommand);
            if (out_length < 0x20u)
                return IosResult::Ok(kDiSecurityError);

            // Stable virtual drive profile used by Dolphin's documented Wii
            // DI model: revision/device code 0x00000002, release date
            // 2006-05-26, and firmware version 0x41000000. The remaining
            // inquiry bytes are reserved and zero. This is emulator metadata.
            constexpr std::array<std::uint8_t, 0x20u> inquiry{{
                0x00u, 0x00u, 0x00u, 0x02u, 0x20u, 0x06u, 0x05u, 0x26u,
                0x41u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
                0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
                0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u}};
            if (!memory.WriteBytes(out_buffer, inquiry.data(), inquiry.size()) ||
                !memory.guest().Write32(kWiiDiCommandBuffer0, 0x12000000u) ||
                !memory.guest().Write32(kWiiDiCommandBuffer1, 0u) ||
                !memory.guest().Write32(0xCD006014u, out_buffer) ||
                !memory.guest().Write32(0xCD006018u, 0x20u) ||
                !memory.guest().Write32(kWiiDiControlRegister, 0u))
                return IosResult::Ok(-1);
            return IosResult::Ok(1);
        }
        case kDiIoctlClearCoverInterrupt: {
            // DICVR bit 2 is write-one-to-clear. Preserve the current cover
            // and reserved bits while clearing only the interrupt latch.
            std::uint32_t cover_register = 0u;
            if (!memory.guest().Read32(kWiiDiCoverRegister, cover_register) ||
                !memory.guest().Write32(kWiiDiCoverRegister,
                                        cover_register & ~kWiiDiCoverInterruptBit))
                return IosResult::Ok(-1);
            return IosResult::Ok(1);
        }
        case kDiIoctlGetStatusRegister: {
            if (out_buffer == 0u || (out_buffer & 3u) != 0u)
                return IosResult::Ok(kDiUnsupportedCommand);
            if (out_length < 4u)
                return IosResult::Ok(kDiSecurityError);
            std::uint32_t status = 0u;
            if (!memory.guest().Read32(kWiiDiStatusRegister, status) ||
                !memory.Write32(out_buffer, status))
                return IosResult::Ok(-1);
            return IosResult::Ok(1);
        }
        case kDiIoctlStopMotor: {
            if (out_buffer == 0u || (out_buffer & 3u) != 0u)
                return IosResult::Ok(kDiUnsupportedCommand);
            if (out_length < 4u)
                return IosResult::Ok(kDiSecurityError);

            // Byte offsets 7 and 11 are the eject and kill flags respectively.
            const bool eject = (request[7] & 1u) != 0u;
            const bool kill = (request[11] & 1u) != 0u;
            const std::uint32_t command_word = 0xE3000000u |
                (static_cast<std::uint32_t>(eject) << 17u) |
                (static_cast<std::uint32_t>(kill) << 20u);
            std::uint32_t immediate = 0u;
            if (!memory.guest().Read32(kWiiDiImmediateBuffer, immediate) ||
                !memory.guest().Write32(kWiiDiCommandBuffer0, command_word) ||
                !memory.guest().Write32(kWiiDiCommandBuffer1, 0u) ||
                !memory.guest().Write32(kWiiDiControlRegister, 0u) ||
                !memory.Write32(out_buffer, immediate))
                return IosResult::Ok(-1);
            return IosResult::Ok(1);
        }
        default:
            return IosResult::Ok(kDiUnsupportedCommand);
        }
    }
};

// The IOS FS error values are distinct from the small generic IOS errno set.
constexpr std::int32_t kFsEInvalid = -101;
constexpr std::int32_t kFsEAccess = -102;
constexpr std::int32_t kFsEExists = -105;
constexpr std::int32_t kFsENoEnt = -106;
constexpr std::int32_t kFsENoSpaceInodes = -107;
constexpr std::int32_t kFsENoSpaceClusters = -108;
constexpr std::int32_t kFsENameTooLong = -110;
constexpr std::int32_t kFsETextBusy = -111;
constexpr std::int32_t kFsEBusy = -118;
constexpr std::int32_t kFsEShutdown = -119;
constexpr std::uint32_t kFsPathBytes = 64u;
constexpr std::uint32_t kFsAttrBytes = 74u;
constexpr std::uint32_t kFsAttrStorageBytes = 76u;
constexpr std::uint32_t kFsRenameBytes = 128u;
constexpr std::uint32_t kFsDirEntryBytes = 13u;
constexpr std::uint32_t kNandClusterBytes = 0x4000u;
constexpr std::uint32_t kNandTotalClusters = 0x1000u; // bounded 64 MiB volatile guest volume
constexpr std::uint32_t kNandReservedClusters = 0x40u;
constexpr std::uint32_t kNandTotalInodes = 0x2000u;
constexpr std::size_t kNandMaximumFileBytes = 16u * 1024u * 1024u;
constexpr std::size_t kNandMaximumTotalBytes =
    static_cast<std::size_t>(kNandTotalClusters - kNandReservedClusters) * kNandClusterBytes;

std::uint16_t LoadBe16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8u) | p[1]);
}

std::uint32_t LoadBe32(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint32_t>(p[0]) << 24u) |
           (static_cast<std::uint32_t>(p[1]) << 16u) |
           (static_cast<std::uint32_t>(p[2]) << 8u) |
           static_cast<std::uint32_t>(p[3]);
}

void StoreBe16(std::uint8_t* p, std::uint16_t value) noexcept {
    p[0] = static_cast<std::uint8_t>(value >> 8u);
    p[1] = static_cast<std::uint8_t>(value);
}

void StoreBe32(std::uint8_t* p, std::uint32_t value) noexcept {
    p[0] = static_cast<std::uint8_t>(value >> 24u);
    p[1] = static_cast<std::uint8_t>(value >> 16u);
    p[2] = static_cast<std::uint8_t>(value >> 8u);
    p[3] = static_cast<std::uint8_t>(value);
}

bool ReadFixedPath(IosMemory& memory, std::uint32_t address,
                   std::uint32_t length, std::string& path) {
    if (length == 0u || length > kFsPathBytes) return false;
    std::vector<std::uint8_t> bytes(length);
    if (!memory.ReadBytes(address, bytes.data(), bytes.size())) return false;
    const auto end = std::find(bytes.begin(), bytes.end(), std::uint8_t{0});
    if (end == bytes.end()) return false;
    path.assign(bytes.begin(), end);
    return !path.empty();
}

struct NandAttributes {
    std::uint32_t owner_id{};
    std::uint16_t group_id{};
    std::uint8_t owner_perm{3u};
    std::uint8_t group_perm{3u};
    std::uint8_t other_perm{1u};
    std::uint8_t attributes{};
};

class NandVolume final : public std::enable_shared_from_this<NandVolume> {
public:
    struct Node {
        bool directory{};
        std::vector<std::uint8_t> bytes;
        NandAttributes attributes{};
        std::uint32_t open_count{};
    };

    // DR-152: the title's own data folder is kept in save_file on the host
    // (empty: nothing is kept). Everything else is rebuilt on every start.
    explicit NandVolume(std::uint64_t title_id = 0x0001000157523945ull,
                        std::string save_file = std::string())
        : save_file_(std::move(save_file)) {
        char low[9], dlc[9];
        std::snprintf(low, sizeof(low), "%08x", static_cast<unsigned>(title_id));
        std::snprintf(dlc, sizeof(dlc), "%08x",
                      static_cast<unsigned>(title_id + 0x20000000u));
        const std::string title = std::string("/title/00010001/") + low;
        const std::string dlc_title = std::string("/title/00010005/") + dlc;
        save_root_ = title + "/data";
        AddInitialDirectory("/");
        AddInitialDirectory("/tmp");
        AddInitialDirectory("/meta");
        AddInitialDirectory("/import");
        AddInitialDirectory("/shared1");
        AddInitialDirectory("/shared2");
        AddInitialDirectory("/shared2/sys");
        AddInitialDirectory("/title");
        AddInitialDirectory("/title/00000001");
        AddInitialDirectory("/title/00000001/00000002");
        AddInitialDirectory("/title/00000001/00000002/data");
        AddInitialDirectory("/title/00010001");
        AddInitialDirectory(title);
        AddInitialDirectory(save_root_);
        AddInitialDirectory(title + "/content");
        AddInitialDirectory("/title/00010005");
        AddInitialDirectory(dlc_title);
        AddInitialDirectory(dlc_title + "/data");
        AddInitialDirectory(dlc_title + "/content");
        AddInitialDirectory("/shared2/test2");
        AddInitialDirectory("/ticket");
        AddInitialDirectory("/sys");
        AddInitialFile("/shared2/sys/SYSCONF", MakeMm9Sysconf());
        AddInitialFile("/title/00000001/00000002/data/setting.txt",
                       MakeMm9SettingTxt());
        LoadSave();
    }

    const std::shared_ptr<NandSaveStatus>& save_status() const noexcept {
        return save_status_;
    }

    bool IsShutdown() const noexcept { return shutdown_; }
    void Shutdown() noexcept { shutdown_ = true; }

    bool NormalizePath(const std::string& input, std::string& output) const {
        if (input.empty() || input.size() >= kFsPathBytes || input.front() != '/')
            return false;
        if (input.find('\\') != std::string::npos) return false;
        output = input;
        while (output.size() > 1u && output.back() == '/') output.pop_back();
        std::size_t depth = 0;
        std::size_t start = 1;
        while (start < output.size()) {
            const std::size_t slash = output.find('/', start);
            const std::size_t end = slash == std::string::npos ? output.size() : slash;
            const std::string component = output.substr(start, end - start);
            if (component.empty() || component == "." || component == "..") return false;
            ++depth;
            if (depth > 8u) return false;
            start = end + 1u;
        }
        if (output == "/") return true;
        const bool supported = output == "/tmp" || output.compare(0, 5, "/tmp/") == 0 ||
            output == "/meta" || output.compare(0, 6, "/meta/") == 0 ||
            output == "/import" || output.compare(0, 8, "/import/") == 0 ||
            output == "/shared1" || output.compare(0, 9, "/shared1/") == 0 ||
            output == "/shared2" || output.compare(0, 9, "/shared2/") == 0 ||
            output == "/title" || output.compare(0, 7, "/title/") == 0 ||
            output == "/ticket" || output.compare(0, 8, "/ticket/") == 0 ||
            output == "/sys" || output.compare(0, 5, "/sys/") == 0;
        return supported;
    }

    std::int32_t OpenFile(const std::string& path, std::uint32_t mode) {
        if (shutdown_) return kFsEShutdown;
        std::string normalized;
        if (!NormalizePath(path, normalized)) return kFsEInvalid;
        if ((mode & ~3u) != 0u || (mode & 3u) == 0u) return kFsEInvalid;
        auto it = nodes_.find(normalized);
        if (it == nodes_.end()) return kFsENoEnt;
        Node& node = it->second;
        if (node.directory) return kFsEInvalid;
        if ((mode & 1u) != 0u && (node.attributes.owner_perm & 1u) == 0u)
            return kFsEAccess;
        if ((mode & 2u) != 0u && (node.attributes.owner_perm & 2u) == 0u)
            return kFsEAccess;
        if (open_files_ >= 15u) return -109; // /dev/fs consumes one of IOS's 16 slots.
        ++node.open_count;
        ++open_files_;
        return 0;
    }

    void CloseFile(const std::string& path) noexcept {
        const auto it = nodes_.find(path);
        if (it != nodes_.end() && it->second.open_count != 0u) --it->second.open_count;
        if (open_files_ != 0u) --open_files_;
        StoreSave();
    }

    std::int32_t ReadFile(const std::string& path, std::uint64_t offset,
                          std::uint8_t* destination, std::size_t capacity,
                          std::size_t& bytes_read) const {
        bytes_read = 0;
        if (shutdown_) return kFsEShutdown;
        const auto it = nodes_.find(path);
        if (it == nodes_.end() || it->second.directory) return kFsENoEnt;
        const Node& node = it->second;
        if (offset >= node.bytes.size() || capacity == 0u) return 0;
        const std::size_t available = node.bytes.size() - static_cast<std::size_t>(offset);
        bytes_read = std::min(available, capacity);
        if (bytes_read != 0u)
            std::copy_n(node.bytes.data() + static_cast<std::size_t>(offset),
                        bytes_read, destination);
        return static_cast<std::int32_t>(bytes_read);
    }

    std::int32_t WriteFile(const std::string& path, std::uint64_t offset,
                           const std::uint8_t* source, std::size_t length) {
        auto it = nodes_.find(path);
        if (shutdown_) return kFsEShutdown;
        if (it == nodes_.end() || it->second.directory) return kFsENoEnt;
        if (length == 0u) return 0;
        if (offset > kNandMaximumFileBytes || length > kNandMaximumFileBytes -
            static_cast<std::size_t>(offset)) return kFsENoSpaceClusters;
        const std::size_t old_size = it->second.bytes.size();
        const std::size_t new_size = std::max(old_size,
            static_cast<std::size_t>(offset) + length);
        const std::uint32_t old_clusters = ClustersForSize(old_size);
        const std::uint32_t new_clusters = ClustersForSize(new_size);
        const std::uint32_t used_clusters = UsedClusters();
        const std::uint32_t usable_clusters = kNandTotalClusters - kNandReservedClusters;
        if (new_clusters > old_clusters &&
            new_clusters - old_clusters > usable_clusters -
                std::min(used_clusters, usable_clusters))
            return kFsENoSpaceClusters;
        it->second.bytes.resize(new_size, 0u);
        if (length != 0u)
            std::copy_n(source, length, it->second.bytes.data() + static_cast<std::size_t>(offset));
        MarkSave(path);
        return static_cast<std::int32_t>(length);
    }

    std::int32_t SeekFile(const std::string& path, std::uint64_t current,
                          std::int32_t offset, std::uint32_t whence,
                          std::uint64_t& result) const {
        if (shutdown_) return kFsEShutdown;
        const auto it = nodes_.find(path);
        if (it == nodes_.end() || it->second.directory) return kFsENoEnt;
        std::int64_t base = 0;
        if (whence == 0u) base = 0;
        else if (whence == 1u) {
            if (current > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
                return kFsEInvalid;
            base = static_cast<std::int64_t>(current);
        } else if (whence == 2u) base = static_cast<std::int64_t>(it->second.bytes.size());
        else return kFsEInvalid;
        const std::int64_t next = base + static_cast<std::int64_t>(offset);
        if (next < 0 || static_cast<std::uint64_t>(next) > kNandMaximumFileBytes)
            return kFsEInvalid;
        result = static_cast<std::uint64_t>(next);
        return static_cast<std::int32_t>(result);
    }

    std::uint32_t FileSize(const std::string& path) const noexcept {
        const auto it = nodes_.find(path);
        return it == nodes_.end() || it->second.directory
            ? 0u : static_cast<std::uint32_t>(it->second.bytes.size());
    }

    std::int32_t Create(const std::string& path, bool directory,
                        const NandAttributes& attributes) {
        if (shutdown_) return kFsEShutdown;
        std::string normalized;
        if (!NormalizePath(path, normalized) || normalized == "/") return kFsEInvalid;
        if (nodes_.find(normalized) != nodes_.end()) return kFsEExists;
        const std::string parent = ParentPath(normalized);
        const auto parent_it = nodes_.find(parent);
        if (parent_it == nodes_.end()) return kFsENoEnt;
        if (!parent_it->second.directory) return kFsEInvalid;
        if (nodes_.size() >= kNandTotalInodes) return kFsENoSpaceInodes;
        Node node{};
        node.directory = directory;
        node.attributes = attributes;
        nodes_.emplace(normalized, std::move(node));
        MarkSave(normalized);
        return 0;
    }

    std::int32_t Delete(const std::string& path) {
        if (shutdown_) return kFsEShutdown;
        std::string normalized;
        if (!NormalizePath(path, normalized) || normalized == "/") return kFsEInvalid;
        auto it = nodes_.find(normalized);
        if (it == nodes_.end()) return kFsENoEnt;
        if (it->second.open_count != 0u) return kFsETextBusy;
        if (it->second.directory) {
            const std::string prefix = normalized + "/";
            for (const auto& entry : nodes_)
                if (entry.first.compare(0, prefix.size(), prefix) == 0)
                    return -115; // ISFS directory not empty.
        }
        nodes_.erase(it);
        MarkSave(normalized);
        StoreSave();
        return 0;
    }

    std::int32_t Rename(const std::string& old_path, const std::string& new_path) {
        if (shutdown_) return kFsEShutdown;
        std::string old_normalized, new_normalized;
        if (!NormalizePath(old_path, old_normalized) ||
            !NormalizePath(new_path, new_normalized) || old_normalized == "/" ||
            new_normalized == "/") return kFsEInvalid;
        auto source = nodes_.find(old_normalized);
        if (source == nodes_.end()) return kFsENoEnt;
        if (source->second.open_count != 0u) return kFsEBusy;
        if (new_normalized == old_normalized) return 0;
        // 6.0: a file takes the place of the file that has the name already, as
        // on the console: NANDSafeClose moves the freshly written copy over the
        // old save this way. Refusing it stopped every later save in MM10.
        const auto target = nodes_.find(new_normalized);
        if (target != nodes_.end()) {
            if (target->second.directory || source->second.directory)
                return kFsEExists;
            if (target->second.open_count != 0u) return kFsEBusy;
        }
        const auto parent = nodes_.find(ParentPath(new_normalized));
        if (parent == nodes_.end() || !parent->second.directory) return kFsENoEnt;
        if (source->second.directory &&
            new_normalized.compare(0, old_normalized.size() + 1u,
                                   old_normalized + "/") == 0) return kFsEInvalid;
        std::vector<std::pair<std::string, Node>> moved;
        moved.emplace_back(new_normalized, source->second);
        const std::string old_prefix = old_normalized + "/";
        for (auto it = nodes_.upper_bound(old_normalized); it != nodes_.end() &&
             it->first.compare(0, old_prefix.size(), old_prefix) == 0; ++it) {
            if (it->second.open_count != 0u) return kFsEBusy;
            moved.emplace_back(new_normalized + it->first.substr(old_normalized.size()),
                               it->second);
        }
        for (auto it = nodes_.begin(); it != nodes_.end();) {
            if (it->first == old_normalized ||
                it->first.compare(0, old_prefix.size(), old_prefix) == 0)
                it = nodes_.erase(it);
            else ++it;
        }
        for (auto& item : moved) nodes_[item.first] = std::move(item.second);
        MarkSave(old_normalized);
        MarkSave(new_normalized);
        StoreSave();
        return 0;
    }

    std::int32_t SetAttributes(const std::string& path, const NandAttributes& attributes) {
        if (shutdown_) return kFsEShutdown;
        std::string normalized;
        if (!NormalizePath(path, normalized)) return kFsEInvalid;
        auto it = nodes_.find(normalized);
        if (it == nodes_.end()) return kFsENoEnt;
        it->second.attributes = attributes;
        return 0;
    }

    bool GetAttributes(const std::string& path, Node& node) const {
        std::string normalized;
        if (!NormalizePath(path, normalized)) return false;
        const auto it = nodes_.find(normalized);
        if (it == nodes_.end()) return false;
        node = it->second;
        return true;
    }

    std::int32_t ListDirectory(const std::string& path,
                               std::vector<std::string>& names) const {
        std::string normalized;
        if (!NormalizePath(path, normalized)) return kFsEInvalid;
        const auto it = nodes_.find(normalized);
        if (it == nodes_.end()) return kFsENoEnt;
        if (!it->second.directory) return kFsEInvalid;
        names.clear();
        const std::string prefix = normalized == "/" ? "/" : normalized + "/";
        for (const auto& entry : nodes_) {
            if (entry.first.compare(0, prefix.size(), prefix) != 0 ||
                entry.first.size() <= prefix.size()) continue;
            const std::string rest = entry.first.substr(prefix.size());
            if (rest.find('/') == std::string::npos) names.push_back(rest);
        }
        std::sort(names.begin(), names.end());
        return 0;
    }

    std::int32_t Usage(const std::string& path, std::uint32_t& clusters,
                       std::uint32_t& inodes) const {
        std::string normalized;
        if (!NormalizePath(path, normalized)) return kFsEInvalid;
        const auto root = nodes_.find(normalized);
        if (root == nodes_.end()) return kFsENoEnt;
        clusters = 0u;
        inodes = 0u;
        const std::string prefix = normalized == "/" ? "/" : normalized + "/";
        for (const auto& entry : nodes_) {
            if (entry.first != normalized &&
                entry.first.compare(0, prefix.size(), prefix) != 0) continue;
            ++inodes;
            if (!entry.second.directory && !entry.second.bytes.empty()) {
                const std::size_t size = entry.second.bytes.size();
                clusters += static_cast<std::uint32_t>(
                    (size + kNandClusterBytes - 1u) / kNandClusterBytes);
            }
        }
        return 0;
    }

    void Stats(std::array<std::uint32_t, 7>& stats) const {
        const std::uint32_t used_clusters = UsedClusters();
        const std::uint32_t used_inodes = static_cast<std::uint32_t>(nodes_.size());
        const std::uint32_t usable_clusters = kNandTotalClusters - kNandReservedClusters;
        stats = {{kNandClusterBytes,
                  usable_clusters > used_clusters ? usable_clusters - used_clusters : 0u,
                  used_clusters,
                  0u,
                  kNandReservedClusters,
                  kNandTotalInodes > used_inodes ? kNandTotalInodes - used_inodes : 0u,
                  used_inodes}};
    }

    std::uint32_t open_files() const noexcept { return open_files_; }

private:
    static std::string ParentPath(const std::string& path) {
        const std::size_t slash = path.find_last_of('/');
        if (slash == 0u) return "/";
        return path.substr(0u, slash);
    }

    void AddInitialDirectory(const std::string& path) {
        Node node{};
        node.directory = true;
        node.attributes.owner_perm = 3u;
        node.attributes.group_perm = 3u;
        node.attributes.other_perm = 1u;
        nodes_.emplace(path, std::move(node));
    }

    void AddInitialFile(const std::string& path, std::vector<std::uint8_t> bytes) {
        if (bytes.empty()) return;
        Node node{};
        node.bytes = std::move(bytes);
        node.attributes.owner_perm = 3u;
        node.attributes.group_perm = 3u;
        node.attributes.other_perm = 1u;
        nodes_.emplace(path, std::move(node));
    }

    static std::uint32_t ClustersForSize(std::size_t size) noexcept {
        if (size == 0u) return 0u;
        return static_cast<std::uint32_t>(
            (size + kNandClusterBytes - 1u) / kNandClusterBytes);
    }

    std::uint32_t UsedClusters() const noexcept {
        std::uint32_t used = 0u;
        for (const auto& entry : nodes_) {
            if (!entry.second.directory)
                used += ClustersForSize(entry.second.bytes.size());
        }
        return used;
    }

    // --- save file -------------------------------------------------------
    // "DRSV", version, count, then per entry: kind, attributes, path, bytes;
    // a CRC-32 of everything before it at the end. The previous file stays as
    // .bak, so an interrupted write never costs more than the newest save.
    bool InSave(const std::string& path) const {
        return path.size() > save_root_.size() + 1u &&
               path.compare(0, save_root_.size(), save_root_) == 0 &&
               path[save_root_.size()] == '/';
    }

    void MarkSave(const std::string& path) {
        if (!save_file_.empty() && InSave(path)) save_dirty_ = true;
    }

    static std::uint32_t Crc32(const std::uint8_t* data, std::size_t size) noexcept {
        std::uint32_t crc = 0xFFFFFFFFu;
        for (std::size_t i = 0; i < size; ++i) {
            crc ^= data[i];
            for (int bit = 0; bit < 8; ++bit)
                crc = (crc >> 1u) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
        return ~crc;
    }

    static void Append32(std::vector<std::uint8_t>& out, std::uint32_t value) {
        std::uint8_t bytes[4];
        StoreBe32(bytes, value);
        out.insert(out.end(), bytes, bytes + 4);
    }

    void StoreSave() noexcept {
        if (!save_dirty_ || save_file_.empty() || save_status_->hold) return;
        // The game may be part way through a file: wait until it is closed.
        for (const auto& entry : nodes_)
            if (entry.second.open_count != 0u && InSave(entry.first)) return;
        try {
            std::vector<std::uint8_t> out = {'D', 'R', 'S', 'V'};
            Append32(out, 1u);
            std::uint32_t count = 0u;
            for (const auto& entry : nodes_) count += InSave(entry.first) ? 1u : 0u;
            Append32(out, count);
            for (const auto& entry : nodes_) {
                if (!InSave(entry.first)) continue;
                const Node& node = entry.second;
                Append32(out, node.directory ? 1u : 0u);
                Append32(out, node.attributes.owner_id);
                Append32(out, node.attributes.group_id);
                out.push_back(node.attributes.owner_perm);
                out.push_back(node.attributes.group_perm);
                out.push_back(node.attributes.other_perm);
                out.push_back(node.attributes.attributes);
                const std::string name = entry.first.substr(save_root_.size() + 1u);
                Append32(out, static_cast<std::uint32_t>(name.size()));
                out.insert(out.end(), name.begin(), name.end());
                Append32(out, static_cast<std::uint32_t>(node.bytes.size()));
                out.insert(out.end(), node.bytes.begin(), node.bytes.end());
            }
            Append32(out, Crc32(out.data(), out.size()));

            const std::string fresh = save_file_ + ".new", old = save_file_ + ".bak";
            std::FILE* file = std::fopen(fresh.c_str(), "wb");
            bool ok = file != nullptr;
            if (ok) ok = std::fwrite(out.data(), 1u, out.size(), file) == out.size();
            if (file != nullptr && std::fclose(file) != 0) ok = false;
            if (ok) {
                std::FILE* current = std::fopen(save_file_.c_str(), "rb");
                if (current != nullptr) {
                    std::fclose(current);
                    std::remove(old.c_str());
                    ok = std::rename(save_file_.c_str(), old.c_str()) == 0;
                }
                ok = ok && std::rename(fresh.c_str(), save_file_.c_str()) == 0;
            }
            // On failure it stays marked and is tried again at the next close.
            if (ok) save_dirty_ = false;
            ++(ok ? save_status_->stored : save_status_->failed);
        } catch (...) {
            ++save_status_->failed;
        }
    }

    bool ReadSave(const std::string& path) {
        std::FILE* file = std::fopen(path.c_str(), "rb");
        if (file == nullptr) return false;
        std::vector<std::uint8_t> in;
        std::uint8_t part[1024];
        for (std::size_t got; (got = std::fread(part, 1u, sizeof(part), file)) != 0u;) {
            in.insert(in.end(), part, part + got);
            if (in.size() > kNandMaximumTotalBytes) break;
        }
        std::fclose(file);
        if (in.size() < 16u || in.size() > kNandMaximumTotalBytes ||
            !std::equal(in.begin(), in.begin() + 4, "DRSV") || LoadBe32(&in[4]) != 1u ||
            LoadBe32(&in[in.size() - 4u]) != Crc32(in.data(), in.size() - 4u))
            return false;
        const std::size_t end = in.size() - 4u;
        std::size_t at = 12u;
        std::map<std::string, Node> loaded;
        for (std::uint32_t left = LoadBe32(&in[8]); left != 0u; --left) {
            if (end - at < 20u) return false;
            Node node{};
            node.directory = LoadBe32(&in[at]) != 0u;
            node.attributes.owner_id = LoadBe32(&in[at + 4u]);
            node.attributes.group_id =
                static_cast<std::uint16_t>(LoadBe32(&in[at + 8u]));
            node.attributes.owner_perm = in[at + 12u];
            node.attributes.group_perm = in[at + 13u];
            node.attributes.other_perm = in[at + 14u];
            node.attributes.attributes = in[at + 15u];
            const std::size_t name_size = LoadBe32(&in[at + 16u]);
            at += 20u;
            if (name_size == 0u || name_size > kFsPathBytes || end - at < name_size + 4u)
                return false;
            const std::string name = save_root_ + "/" +
                std::string(in.begin() + at, in.begin() + at + name_size);
            at += name_size;
            const std::size_t size = LoadBe32(&in[at]);
            at += 4u;
            std::string normal;
            if (size > end - at || size > kNandMaximumFileBytes ||
                !NormalizePath(name, normal) || normal != name) return false;
            node.bytes.assign(in.begin() + at, in.begin() + at + size);
            at += size;
            loaded.emplace(name, std::move(node));
        }
        if (at != end) return false;
        for (auto& entry : loaded) nodes_[entry.first] = std::move(entry.second);
        save_status_->loaded = static_cast<std::uint32_t>(loaded.size());
        return true;
    }

    void LoadSave() {
        if (save_file_.empty()) return;
        if (ReadSave(save_file_)) return;
        std::FILE* damaged = std::fopen(save_file_.c_str(), "rb");
        if (damaged != nullptr) { // keep it, but out of the way of the backup
            std::fclose(damaged);
            const std::string aside = save_file_ + ".damaged";
            std::remove(aside.c_str());
            (void)std::rename(save_file_.c_str(), aside.c_str());
            save_status_->damaged = true;
        }
        (void)ReadSave(save_file_ + ".bak");
    }

    std::string save_file_;
    std::string save_root_;
    std::shared_ptr<NandSaveStatus> save_status_{std::make_shared<NandSaveStatus>()};
    bool save_dirty_{};
    std::map<std::string, Node> nodes_;
    std::uint32_t open_files_{};
    bool shutdown_{};
};

class NandFileHandle final : public IosDevice {
public:
    NandFileHandle(std::shared_ptr<NandVolume> volume, std::string path,
                   std::uint32_t mode)
        : volume_(std::move(volume)), path_(std::move(path)), mode_(mode) {}

    ~NandFileHandle() override { Close(); }

    IosResult Read(IosMemory& memory, std::uint32_t buffer,
                   std::uint32_t length) override {
        if ((mode_ & 1u) == 0u) return IosResult::Ok(kFsEAccess);
        if (length > 1024u * 1024u) return IosResult::Ok(kFsEInvalid);
        std::vector<std::uint8_t> bytes(length);
        std::size_t count = 0u;
        const std::int32_t result = volume_->ReadFile(path_, position_, bytes.data(),
                                                       bytes.size(), count);
        if (result < 0) return IosResult::Ok(result);
        if (count != 0u && !memory.WriteBytes(buffer, bytes.data(), count))
            return IosResult::Ok(kFsEInvalid);
        position_ += count;
        return IosResult::Ok(static_cast<std::int32_t>(count));
    }

    IosResult Write(IosMemory& memory, std::uint32_t buffer,
                    std::uint32_t length) override {
        if ((mode_ & 2u) == 0u) return IosResult::Ok(kFsEAccess);
        if (length > 1024u * 1024u) return IosResult::Ok(kFsEInvalid);
        std::vector<std::uint8_t> bytes(length);
        if (length != 0u && !memory.ReadBytes(buffer, bytes.data(), bytes.size()))
            return IosResult::Ok(kFsEInvalid);
        const std::int32_t result = volume_->WriteFile(path_, position_,
                                                        bytes.data(), bytes.size());
        if (result >= 0) position_ += static_cast<std::uint32_t>(result);
        return IosResult::Ok(result);
    }

    IosResult Seek(IosMemory&, std::int32_t offset,
                   std::uint32_t whence) override {
        std::uint64_t next = 0u;
        const std::int32_t result = volume_->SeekFile(path_, position_, offset,
                                                       whence, next);
        if (result >= 0) position_ = next;
        return IosResult::Ok(result);
    }

    IosResult Ioctl(IosMemory& memory, std::uint32_t command,
                    std::uint32_t, std::uint32_t,
                    std::uint32_t out_buffer, std::uint32_t out_length) override {
        if (volume_->IsShutdown()) return IosResult::Ok(kFsEShutdown);
        if (command != kFsIoctlGetFileStats || out_length < 8u)
            return IosResult::Ok(kFsEInvalid);
        if (!memory.Write32(out_buffer, volume_->FileSize(path_)) ||
            !memory.Write32(out_buffer + 4u, static_cast<std::uint32_t>(position_)))
            return IosResult::Ok(kFsEInvalid);
        return IosResult::Ok();
    }

    void Close() override {
        if (!closed_) {
            volume_->CloseFile(path_);
            closed_ = true;
        }
    }

private:
    std::shared_ptr<NandVolume> volume_;
    std::string path_;
    std::uint32_t mode_{};
    std::uint64_t position_{};
    bool closed_{};
};

bool ReadAttrInput(IosMemory& memory, std::uint32_t address,
                   std::uint32_t length, std::string& path,
                   NandAttributes& attributes) {
    if (length < kFsAttrBytes) return false;
    std::array<std::uint8_t, kFsAttrStorageBytes> bytes{};
    const std::size_t count = std::min<std::size_t>(length, bytes.size());
    if (!memory.ReadBytes(address, bytes.data(), count)) return false;
    if (std::find(bytes.begin() + 6, bytes.begin() + 70, std::uint8_t{0}) ==
        bytes.begin() + 70) return false;
    const auto end = std::find(bytes.begin() + 6, bytes.begin() + 70, std::uint8_t{0});
    path.assign(reinterpret_cast<const char*>(bytes.data() + 6),
                 static_cast<std::size_t>(end - (bytes.begin() + 6)));
    if (path.empty()) return false;
    attributes.owner_id = LoadBe32(bytes.data());
    attributes.group_id = LoadBe16(bytes.data() + 4u);
    attributes.owner_perm = bytes[70];
    attributes.group_perm = bytes[71];
    attributes.other_perm = bytes[72];
    attributes.attributes = bytes[73];
    return true;
}

bool WriteAttrOutput(IosMemory& memory, std::uint32_t address,
                     std::uint32_t length, const std::string& path,
                     const NandAttributes& attributes) {
    if (length < kFsAttrStorageBytes || path.size() >= kFsPathBytes) return false;
    std::array<std::uint8_t, kFsAttrStorageBytes> bytes{};
    StoreBe32(bytes.data(), attributes.owner_id);
    StoreBe16(bytes.data() + 4u, attributes.group_id);
    std::memcpy(bytes.data() + 6u, path.c_str(), path.size() + 1u);
    bytes[70] = attributes.owner_perm;
    bytes[71] = attributes.group_perm;
    bytes[72] = attributes.other_perm;
    bytes[73] = attributes.attributes;
    return memory.WriteBytes(address, bytes.data(), kFsAttrStorageBytes);
}

class FsControlDevice final : public IosDevice {
public:
    explicit FsControlDevice(std::shared_ptr<NandVolume> volume)
        : volume_(std::move(volume)) {}

    IosResult Ioctl(IosMemory& memory, std::uint32_t command,
                    std::uint32_t in_buffer, std::uint32_t in_length,
                    std::uint32_t out_buffer, std::uint32_t out_length) override {
        if (volume_->IsShutdown()) return IosResult::Ok(kFsEShutdown);
        switch (command) {
        case kFsIoctlFormat:
            // Never implement ISFS_Format: on a real Wii this erases NAND.
            return IosResult::Ok(kFsEAccess);
        case kFsIoctlGetStats: {
            if (in_length != 0u || out_length < 28u) return IosResult::Ok(kFsEInvalid);
            std::array<std::uint32_t, 7> stats{};
            volume_->Stats(stats);
            for (std::uint32_t i = 0; i < stats.size(); ++i)
                if (!memory.Write32(out_buffer + i * 4u, stats[i]))
                    return IosResult::Ok(kFsEInvalid);
            return IosResult::Ok();
        }
        case kFsIoctlCreateDir:
        case kFsIoctlCreateFile: {
            std::string path;
            NandAttributes attributes{};
            if (!ReadAttrInput(memory, in_buffer, in_length, path, attributes))
                return IosResult::Ok(kFsEInvalid);
            return IosResult::Ok(volume_->Create(path,
                command == kFsIoctlCreateDir, attributes));
        }
        case kFsIoctlSetAttr: {
            std::string path;
            NandAttributes attributes{};
            if (!ReadAttrInput(memory, in_buffer, in_length, path, attributes))
                return IosResult::Ok(kFsEInvalid);
            return IosResult::Ok(volume_->SetAttributes(path, attributes));
        }
        case kFsIoctlGetAttr: {
            std::string path;
            if (!ReadFixedPath(memory, in_buffer, in_length, path))
                return IosResult::Ok(kFsEInvalid);
            NandVolume::Node node{};
            if (!volume_->GetAttributes(path, node)) return IosResult::Ok(kFsENoEnt);
            return IosResult::Ok(WriteAttrOutput(memory, out_buffer, out_length,
                                                  path, node.attributes) ? 0 : kFsEInvalid);
        }
        case kFsIoctlDelete: {
            std::string path;
            if (!ReadFixedPath(memory, in_buffer, in_length, path))
                return IosResult::Ok(kFsEInvalid);
            return IosResult::Ok(volume_->Delete(path));
        }
        case kFsIoctlRename: {
            if (in_length < kFsRenameBytes) return IosResult::Ok(kFsEInvalid);
            std::string old_path, new_path;
            if (!ReadFixedPath(memory, in_buffer, kFsPathBytes, old_path) ||
                !ReadFixedPath(memory, in_buffer + kFsPathBytes,
                               kFsPathBytes, new_path))
                return IosResult::Ok(kFsEInvalid);
            return IosResult::Ok(volume_->Rename(old_path, new_path));
        }
        case kFsIoctlShutdown:
            // The shutdown request itself succeeds. Subsequent FS and NAND
            // requests are rejected with ESHUTDOWN by the volume/device guards.
            volume_->Shutdown();
            return IosResult::Ok();
        default:
            return IosResult::Ok(kFsEInvalid);
        }
    }

    IosResult Ioctlv(IosMemory& memory, std::uint32_t command,
                     const std::vector<IosVector>& inputs,
                     const std::vector<IosVector>& outputs) override {
        if (volume_->IsShutdown()) return IosResult::Ok(kFsEShutdown);
        if (command == kFsIoctlReadDir) {
            // libogc uses 1-in/1-out when only the entry count is requested,
            // and 2-in/2-out when the caller also supplies a name buffer.
            const bool count_only = inputs.size() == 1u && outputs.size() == 1u;
            const bool with_names = inputs.size() == 2u && outputs.size() == 2u;
            if ((!count_only && !with_names) || inputs[0].length < kFsPathBytes ||
                outputs[count_only ? 0u : 1u].length < 4u ||
                (with_names && inputs[1].length < 4u))
                return IosResult::Ok(kFsEInvalid);
            std::string path;
            if (!ReadFixedPath(memory, inputs[0].address, kFsPathBytes, path))
                return IosResult::Ok(kFsEInvalid);
            std::vector<std::string> names;
            const std::int32_t list_result = volume_->ListDirectory(path, names);
            if (list_result < 0) return IosResult::Ok(list_result);
            if (count_only) {
                if (names.size() > std::numeric_limits<std::uint32_t>::max() ||
                    !memory.Write32(outputs[0].address,
                                    static_cast<std::uint32_t>(names.size())))
                    return IosResult::Ok(kFsEInvalid);
                return IosResult::Ok();
            }
            std::uint32_t max_count = 0u;
            if (!memory.Read32(inputs[1].address, max_count) || max_count > 4096u ||
                static_cast<std::uint64_t>(max_count) * kFsDirEntryBytes > outputs[0].length)
                return IosResult::Ok(kFsEInvalid);
            const std::uint32_t written = std::min<std::uint32_t>(
                max_count, static_cast<std::uint32_t>(names.size()));
            for (std::uint32_t i = 0; i < written; ++i)
                if (names[i].size() >= kFsDirEntryBytes)
                    return IosResult::Ok(kFsENameTooLong);
            if (written != 0u && !memory.Fill(outputs[0].address, 0u,
                    static_cast<std::size_t>(written) * kFsDirEntryBytes))
                return IosResult::Ok(kFsEInvalid);
            for (std::uint32_t i = 0; i < written; ++i) {
                const std::uint32_t address = outputs[0].address + i * kFsDirEntryBytes;
                if (!memory.WriteBytes(address, names[i].c_str(), names[i].size() + 1u))
                    return IosResult::Ok(kFsEInvalid);
            }
            if (!memory.Write32(outputs[1].address, written))
                return IosResult::Ok(kFsEInvalid);
            return IosResult::Ok();
        }
        if (command == kFsIoctlGetUsage) {
            if (inputs.size() != 1u || outputs.size() != 2u ||
                inputs[0].length < kFsPathBytes || outputs[0].length < 4u ||
                outputs[1].length < 4u) return IosResult::Ok(kFsEInvalid);
            std::string path;
            if (!ReadFixedPath(memory, inputs[0].address, kFsPathBytes, path))
                return IosResult::Ok(kFsEInvalid);
            std::uint32_t clusters = 0u, inodes = 0u;
            const std::int32_t result = volume_->Usage(path, clusters, inodes);
            if (result < 0) return IosResult::Ok(result);
            if (!memory.Write32(outputs[0].address, clusters) ||
                !memory.Write32(outputs[1].address, inodes))
                return IosResult::Ok(kFsEInvalid);
            return IosResult::Ok();
        }
        return IosResult::Ok(kFsEInvalid);
    }

private:
    std::shared_ptr<NandVolume> volume_;
};

class EsDevice final : public IosDevice {
public:
    explicit EsDevice(std::uint64_t title_id) : title_id_(title_id) {}

    IosResult Ioctlv(IosMemory& memory, std::uint32_t command,
                     const std::vector<IosVector>& inputs,
                     const std::vector<IosVector>& outputs) override {
        if (command == 0x20u) { // ES_GetTitleId: no input vectors, one 8-byte output.
            if (!inputs.empty() || outputs.size() != 1u || outputs[0].length < 8u)
                return IosResult::Ok(kIosEInvalid);
            if (!memory.Write32(outputs[0].address,
                    static_cast<std::uint32_t>(title_id_ >> 32u)) ||
                !memory.Write32(outputs[0].address + 4u,
                    static_cast<std::uint32_t>(title_id_)))
                return IosResult::Ok(kIosEInvalid);
            return IosResult::Ok();
        }
        if (command == 0x1Du) { // ES_GetDataDir: title ID in, 30-byte path out.
            if (inputs.size() != 1u || outputs.size() != 1u ||
                inputs[0].length < 8u || outputs[0].length < 30u)
                return IosResult::Ok(kIosEInvalid);
            std::uint32_t high = 0u, low = 0u;
            if (!memory.Read32(inputs[0].address, high) ||
                !memory.Read32(inputs[0].address + 4u, low))
                return IosResult::Ok(kIosEInvalid);
            const std::uint64_t requested =
                (static_cast<std::uint64_t>(high) << 32u) | low;
            if (requested != title_id_) return IosResult::Ok(kIosENoEnt);
            char path[30]{};
            const int count = std::snprintf(path, sizeof(path),
                "/title/%08X/%08X/data", high, low);
            if (count != 29) return IosResult::Ok(kIosEInvalid);
            return IosResult::Ok(memory.WriteBytes(outputs[0].address,
                                                    path, sizeof(path)) ? 0 : kIosEInvalid);
        }
        return IosResult::Ok(kIosEInvalid);
    }

private:
    std::uint64_t title_id_{};
};

} // namespace

void RegisterStmDevices(IosServer& server) {
    server.RegisterDevice("/dev/stm/immediate",
                          [](std::uint32_t) { return std::make_unique<StmImmediate>(); });
    server.RegisterDevice("/dev/stm/eventhook",
                          [](std::uint32_t) { return std::make_unique<StmEventHook>(); });
}

std::shared_ptr<NandSaveStatus> RegisterMm9SystemDevices(
    IosServer& server, std::uint64_t title_id, const std::string& save_file) {
    const auto volume = std::make_shared<NandVolume>(title_id, save_file);
    server.RegisterDevice("/dev/fs", [volume](std::uint32_t) {
        return std::make_unique<FsControlDevice>(volume);
    });
    server.RegisterDevice("/dev/es", [title_id](std::uint32_t) {
        return std::make_unique<EsDevice>(title_id);
    });
    server.RegisterDevice("/dev/di", [](std::uint32_t) {
        return std::make_unique<DiDevice>();
    });
    server.RegisterPathDeviceFactory([volume](const std::string& path, std::uint32_t mode) {
        if (path.compare(0, 5, "/dev/") == 0)
            return IosPathOpenResult{nullptr, kIosENoEnt};
        std::string normalized;
        if (!volume->NormalizePath(path, normalized))
            return IosPathOpenResult{nullptr, kFsEInvalid};
        const std::int32_t result = volume->OpenFile(normalized, mode);
        if (result < 0) return IosPathOpenResult{nullptr, result};
        return IosPathOpenResult{
            std::make_unique<NandFileHandle>(volume, std::move(normalized), mode), 0};
    });
    return volume->save_status();
}

} // namespace ios
} // namespace double_rock
