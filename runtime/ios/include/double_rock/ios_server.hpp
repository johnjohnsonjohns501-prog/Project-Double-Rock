#pragma once

#include "double_rock/guest_memory.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace double_rock {
namespace ios {
using runtime::GuestMemory;
using runtime::RegionKind;

// IOS error codes returned in the reply "result" word (negative = error).
constexpr std::int32_t kIosOk = 0;
constexpr std::int32_t kIosEAccess = -1;
constexpr std::int32_t kIosEExists = -2;
constexpr std::int32_t kIosEInvalid = -4;
constexpr std::int32_t kIosEMax = -5;
constexpr std::int32_t kIosENoEnt = -6;
constexpr std::int32_t kIosEQueueFull = -8;
constexpr std::int32_t kIosEIo = -12;
constexpr std::int32_t kIosENoMem = -22;

enum class IosCommand : std::uint32_t {
    Open = 1,
    Close = 2,
    Read = 3,
    Write = 4,
    Seek = 5,
    Ioctl = 6,
    Ioctlv = 7,
    Reply = 8
};

// Outcome of a device operation. `pending` means the device keeps the request
// and the reply is posted later through IosServer::CompletePending.
struct IosResult {
    std::int32_t value{kIosOk};
    bool pending{false};
    static IosResult Ok(std::int32_t v = kIosOk) { return IosResult{v, false}; }
    static IosResult Pending() { return IosResult{0, true}; }
};

// Access to guest memory using the *physical* addresses IOS requests carry
// (MEM1 0x00000000.., MEM2 0x10000000..). Physical p maps to guest virtual
// p | 0x80000000 on a Wii.
class IosMemory {
public:
    explicit IosMemory(GuestMemory& memory) noexcept : memory_(&memory) {}
    static std::uint32_t ToVirtual(std::uint32_t physical) noexcept {
        return physical | 0x80000000u;
    }
    bool Read32(std::uint32_t physical, std::uint32_t& value) const noexcept;
    bool Write32(std::uint32_t physical, std::uint32_t value) noexcept;
    bool ReadBytes(std::uint32_t physical, void* destination, std::size_t length) const noexcept;
    bool WriteBytes(std::uint32_t physical, const void* source, std::size_t length) noexcept;
    bool Fill(std::uint32_t physical, std::uint8_t value, std::size_t length) noexcept;
    // Reads a NUL-terminated string of at most `max_length` bytes.
    bool ReadCString(std::uint32_t physical, std::string& out, std::size_t max_length) const noexcept;
    GuestMemory& guest() noexcept { return *memory_; }

private:
    GuestMemory* memory_;
};

struct IosVector {
    std::uint32_t address{}; // physical
    std::uint32_t length{};
};

// One open IOS resource. A device instance is created per successful Open.
class IosDevice {
public:
    virtual ~IosDevice() = default;
    virtual IosResult Read(IosMemory&, std::uint32_t /*buffer*/, std::uint32_t /*length*/) {
        return IosResult::Ok(kIosEInvalid);
    }
    virtual IosResult Write(IosMemory&, std::uint32_t /*buffer*/, std::uint32_t /*length*/) {
        return IosResult::Ok(kIosEInvalid);
    }
    virtual IosResult Seek(IosMemory&, std::int32_t /*offset*/, std::uint32_t /*whence*/) {
        return IosResult::Ok(kIosEInvalid);
    }
    virtual IosResult Ioctl(IosMemory&, std::uint32_t /*command*/,
                            std::uint32_t /*in_buffer*/, std::uint32_t /*in_length*/,
                            std::uint32_t /*out_buffer*/, std::uint32_t /*out_length*/) {
        return IosResult::Ok(kIosEInvalid);
    }
    virtual IosResult Ioctlv(IosMemory&, std::uint32_t /*command*/,
                             const std::vector<IosVector>& /*inputs*/,
                             const std::vector<IosVector>& /*outputs*/) {
        return IosResult::Ok(kIosEInvalid);
    }
    virtual void Close() {}
};

using IosDeviceFactory = std::function<std::unique_ptr<IosDevice>(std::uint32_t mode)>;
struct IosPathOpenResult {
    std::unique_ptr<IosDevice> device;
    std::int32_t error{kIosENoEnt};
};
using IosPathDeviceFactory = std::function<IosPathOpenResult(
    const std::string& path, std::uint32_t mode)>;

struct IosServerStats {
    std::uint64_t requests_handled{};
    std::uint64_t replies_posted{};
    std::uint64_t acks_posted{};
    std::uint64_t pending_requests{};
    // Distinct open paths the guest asked for that no device serves.
    std::vector<std::string> unhandled_open_paths;
    // First-seen request signatures (capped) for bring-up diagnostics, e.g.
    // "OPEN /dev/stm/immediate" or "IOCTL fd=1 cmd=0x1000 in=0x20 out=0x20".
    std::vector<std::string> trace;
};

// Host side of the Wii IPC protocol. Call Service() at block boundaries; it
// claims the guest's request (X1), decodes it, drives the opened device, then
// acknowledges (Y2) and later replies (Y1) via the GuestMemory IPC registers.
// It never fabricates success for an unknown device or command.
class IosServer {
public:
    void RegisterDevice(const std::string& path, IosDeviceFactory factory);

    // Register a fallback for IOS_Open() paths that represent filesystem
    // objects rather than named /dev devices. Exact device registrations
    // always take precedence over this callback.
    void RegisterPathDeviceFactory(IosPathDeviceFactory factory);

    // Returns true if guest-visible state changed (request consumed or reply
    // published).
    bool Service(GuestMemory& memory);

    // Complete a request a device previously returned Pending() for.
    // `request_address` is the physical address of the guest request.
    bool CompletePending(std::uint32_t request_address, std::int32_t result);

    // Executes the one MM9 WR9E asynchronous bootstrap request whose guest
    // completion path is known: /dev/di IOCTL 0x86. The caller supplies the
    // request buffer in IOS physical-address form. Unknown descriptors or
    // commands are rejected rather than reported as successful.
    bool InvokeMm9DiClearCoverInterrupt(GuestMemory& memory, std::int32_t fd,
                                        std::uint32_t request_physical,
                                        std::int32_t& result);

    const IosServerStats& stats() const noexcept { return stats_; }
    std::size_t open_descriptor_count() const noexcept { return descriptors_.size(); }

private:
    struct Descriptor {
        std::string path;
        std::unique_ptr<IosDevice> device;
    };
    struct PendingReply {
        std::uint32_t address{};
        std::uint32_t command{};
        std::int32_t result{};
    };

    void HandleRequest(IosMemory& mem, std::uint32_t address);
    IosResult HandleOpen(IosMemory& mem, std::uint32_t address);
    void QueueReply(IosMemory& mem, std::uint32_t address, std::uint32_t command,
                    std::int32_t result);

    std::map<std::string, IosDeviceFactory> factories_;
    IosPathDeviceFactory path_factory_;
    std::map<std::int32_t, Descriptor> descriptors_;
    void Trace(const std::string& line);
    std::map<std::uint32_t, std::uint32_t> pending_commands_; // address -> command
    std::deque<PendingReply> replies_;
    std::int32_t next_fd_{0};
    IosServerStats stats_{};
};

} // namespace ios
} // namespace double_rock
