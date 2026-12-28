#include "double_rock/ios_server.hpp"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace double_rock {
namespace ios {
namespace {
constexpr std::uint32_t kReqCommand = 0x00u;
constexpr std::uint32_t kReqResult = 0x04u;
constexpr std::uint32_t kReqFd = 0x08u; // becomes the original command in a reply
constexpr std::uint32_t kReqArg0 = 0x0Cu;
constexpr std::uint32_t kMaxPathLength = 64u;
constexpr std::uint32_t kMaxVectors = 32u;

constexpr std::uint32_t kPpcCtrl = 0xCD000004u;
constexpr std::uint32_t kPpcIrqFlag = 0xCD000030u;
constexpr std::uint32_t kCtrlY1 = 1u << 2;
constexpr std::uint32_t kCtrlY2 = 1u << 1;
constexpr std::uint32_t kIrqBit = 1u << 30;
} // namespace

// ---------------------------------------------------------------- IosMemory
bool IosMemory::Read32(std::uint32_t physical, std::uint32_t& value) const noexcept {
    return memory_->Read32(ToVirtual(physical), value);
}
bool IosMemory::Write32(std::uint32_t physical, std::uint32_t value) noexcept {
    return memory_->Write32(ToVirtual(physical), value);
}
bool IosMemory::ReadBytes(std::uint32_t physical, void* destination, std::size_t length) const noexcept {
    std::uint8_t* out = static_cast<std::uint8_t*>(destination);
    for (std::size_t i = 0; i < length; ++i)
        if (!memory_->Read8(ToVirtual(physical + static_cast<std::uint32_t>(i)), out[i])) return false;
    return true;
}
bool IosMemory::WriteBytes(std::uint32_t physical, const void* source, std::size_t length) noexcept {
    const std::uint8_t* in = static_cast<const std::uint8_t*>(source);
    for (std::size_t i = 0; i < length; ++i)
        if (!memory_->Write8(ToVirtual(physical + static_cast<std::uint32_t>(i)), in[i])) return false;
    return true;
}
bool IosMemory::Fill(std::uint32_t physical, std::uint8_t value, std::size_t length) noexcept {
    for (std::size_t i = 0; i < length; ++i)
        if (!memory_->Write8(ToVirtual(physical + static_cast<std::uint32_t>(i)), value)) return false;
    return true;
}
bool IosMemory::ReadCString(std::uint32_t physical, std::string& out, std::size_t max_length) const noexcept {
    out.clear();
    for (std::size_t i = 0; i < max_length; ++i) {
        std::uint8_t c = 0;
        if (!memory_->Read8(ToVirtual(physical + static_cast<std::uint32_t>(i)), c)) return false;
        if (c == 0u) return true;
        out.push_back(static_cast<char>(c));
    }
    return false; // unterminated within the limit
}

// ---------------------------------------------------------------- IosServer
void IosServer::Trace(const std::string& line) {
    constexpr std::size_t kTraceCap = 256u;
    if (stats_.trace.size() >= kTraceCap) return;
    if (std::find(stats_.trace.begin(), stats_.trace.end(), line) == stats_.trace.end())
        stats_.trace.push_back(line);
}

void IosServer::RegisterDevice(const std::string& path, IosDeviceFactory factory) {
    factories_[path] = std::move(factory);
}

void IosServer::RegisterPathDeviceFactory(IosPathDeviceFactory factory) {
    path_factory_ = std::move(factory);
}

void IosServer::QueueReply(IosMemory& mem, std::uint32_t address, std::uint32_t command,
                           std::int32_t result) {
    // Reply layout established from the SDK's IPC ISR: word0 = REPLY(8),
    // word1 = result, word2 = original command (shares the fd slot). The
    // argument words are left untouched because the ISR reads them back.
    mem.Write32(address + kReqCommand, static_cast<std::uint32_t>(IosCommand::Reply));
    mem.Write32(address + kReqResult, static_cast<std::uint32_t>(result));
    mem.Write32(address + kReqFd, command);
    replies_.push_back(PendingReply{address, command, result});
}

IosResult IosServer::HandleOpen(IosMemory& mem, std::uint32_t address) {
    std::uint32_t path_ptr = 0, mode = 0;
    if (!mem.Read32(address + kReqArg0, path_ptr) || !mem.Read32(address + kReqArg0 + 4u, mode))
        return IosResult::Ok(kIosEInvalid);
    std::string path;
    if (path_ptr == 0u || !mem.ReadCString(path_ptr, path, kMaxPathLength))
        return IosResult::Ok(kIosEInvalid);
    Trace("OPEN " + path);
    std::unique_ptr<IosDevice> device;
    const auto it = factories_.find(path);
    if (it != factories_.end()) {
        device = it->second(mode);
        if (!device) return IosResult::Ok(kIosEAccess);
    } else if (path_factory_) {
        IosPathOpenResult opened = path_factory_(path, mode);
        if (!opened.device) {
            if (std::find(stats_.unhandled_open_paths.begin(), stats_.unhandled_open_paths.end(), path) ==
                stats_.unhandled_open_paths.end())
                stats_.unhandled_open_paths.push_back(path);
            return IosResult::Ok(opened.error);
        }
        device = std::move(opened.device);
    } else {
        if (std::find(stats_.unhandled_open_paths.begin(), stats_.unhandled_open_paths.end(), path) ==
            stats_.unhandled_open_paths.end())
            stats_.unhandled_open_paths.push_back(path);
        return IosResult::Ok(kIosENoEnt);
    }
    const std::int32_t fd = next_fd_++;
    descriptors_[fd] = Descriptor{path, std::move(device)};
    return IosResult::Ok(fd);
}

void IosServer::HandleRequest(IosMemory& mem, std::uint32_t address) {
    std::uint32_t command = 0, raw_fd = 0;
    if (!mem.Read32(address + kReqCommand, command) || !mem.Read32(address + kReqFd, raw_fd)) {
        // Unreadable request header: nothing safe can be written back.
        return;
    }
    ++stats_.requests_handled;
    const std::int32_t fd = static_cast<std::int32_t>(raw_fd);
    IosResult result = IosResult::Ok(kIosEInvalid);

    if (command == static_cast<std::uint32_t>(IosCommand::Open)) {
        result = HandleOpen(mem, address);
    } else {
        auto it = descriptors_.find(fd);
        if (it == descriptors_.end()) {
            result = IosResult::Ok(kIosEInvalid);
        } else {
            IosDevice& dev = *it->second.device;
            std::uint32_t a[5] = {};
            for (std::uint32_t i = 0; i < 5u; ++i) mem.Read32(address + kReqArg0 + i * 4u, a[i]);
            {
                char buf[128];
                const auto fmt = [&](const char* name) {
                    std::snprintf(buf, sizeof(buf), "%s %s a0=0x%X a1=0x%X a2=0x%X a3=0x%X a4=0x%X",
                                  name, it->second.path.c_str(), a[0], a[1], a[2], a[3], a[4]);
                    Trace(buf);
                };
                switch (static_cast<IosCommand>(command)) {
                case IosCommand::Close: fmt("CLOSE"); break;
                case IosCommand::Read: fmt("READ"); break;
                case IosCommand::Write: fmt("WRITE"); break;
                case IosCommand::Seek: fmt("SEEK"); break;
                case IosCommand::Ioctl: fmt("IOCTL"); break;
                case IosCommand::Ioctlv: fmt("IOCTLV"); break;
                default: break;
                }
            }
            switch (static_cast<IosCommand>(command)) {
            case IosCommand::Close:
                dev.Close();
                descriptors_.erase(it);
                result = IosResult::Ok();
                break;
            case IosCommand::Read:  result = dev.Read(mem, a[0], a[1]); break;
            case IosCommand::Write: result = dev.Write(mem, a[0], a[1]); break;
            case IosCommand::Seek:
                result = dev.Seek(mem, static_cast<std::int32_t>(a[0]), a[1]); break;
            case IosCommand::Ioctl: result = dev.Ioctl(mem, a[0], a[1], a[2], a[3], a[4]); break;
            case IosCommand::Ioctlv: {
                const std::uint32_t n_in = a[1], n_out = a[2], table = a[3];
                if (n_in > kMaxVectors || n_out > kMaxVectors || (table == 0u && (n_in + n_out) != 0u)) {
                    result = IosResult::Ok(kIosEInvalid);
                    break;
                }
                std::vector<IosVector> in(n_in), out(n_out);
                bool ok = true;
                for (std::uint32_t i = 0; i < n_in + n_out && ok; ++i) {
                    IosVector v{};
                    ok = mem.Read32(table + i * 8u, v.address) && mem.Read32(table + i * 8u + 4u, v.length);
                    if (i < n_in) in[i] = v; else out[i - n_in] = v;
                }
                result = ok ? dev.Ioctlv(mem, a[0], in, out) : IosResult::Ok(kIosEInvalid);
                break;
            }
            default: result = IosResult::Ok(kIosEInvalid); break;
            }
        }
    }

    if (result.pending) {
        pending_commands_[address] = command;
        ++stats_.pending_requests;
    } else {
        QueueReply(mem, address, command, result.value);
    }
}

bool IosServer::InvokeMm9DiClearCoverInterrupt(GuestMemory& memory,
                                                       std::int32_t fd,
                                                       std::uint32_t request_physical,
                                                       std::int32_t& result) {
    const auto it = descriptors_.find(fd);
    if (it == descriptors_.end() || it->second.path != "/dev/di" ||
        !it->second.device || (request_physical & 3u) != 0u) {
        result = kIosENoEnt;
        return false;
    }

    // The MM9 newContext path constructs a 0x20-byte diCommand with opcode
    // 0x86 and submits it through IOS_IoctlAsync. Run that exact registered
    // /dev/di device operation and let the guest's real completion callback
    // perform context release and owner notification.
    ++stats_.requests_handled;
    IosMemory mem(memory);
    const IosResult completed = it->second.device->Ioctl(
        mem, 0x86u, request_physical, 0x20u, 0u, 0u);
    if (completed.pending) {
        result = kIosEIo;
        Trace("ASYNC IOCTL /dev/di cmd=0x86 unexpectedly pending");
        return false;
    }
    result = completed.value;
    char line[128];
    std::snprintf(line, sizeof(line),
                  "ASYNC IOCTL /dev/di cmd=0x86 in=0x%08X len=0x20 result=%d",
                  request_physical, result);
    Trace(line);
    return true;
}

bool IosServer::CompletePending(std::uint32_t request_address, std::int32_t result) {
    // Writes the reply words immediately; Service() will publish it.
    const auto it = pending_commands_.find(request_address);
    if (it == pending_commands_.end()) return false;
    const std::uint32_t command = it->second;
    pending_commands_.erase(it);
    if (stats_.pending_requests > 0) --stats_.pending_requests;
    replies_.push_back(PendingReply{request_address, command, result});
    return true;
}

bool IosServer::Service(GuestMemory& memory) {
    IosMemory mem(memory);
    bool changed = false;

    std::uint32_t request_address = 0;
    if (memory.TakeWiiIpcRequest(request_address)) {
        HandleRequest(mem, request_address);
        if (memory.AcknowledgeWiiIpcRequest()) ++stats_.acks_posted;
        changed = true;
    }

    // Publish one reply only when the guest has consumed the previous ack/reply
    // (Y1/Y2 clear and IRQ30 clear), exactly as a real IOS cannot overwrite an
    // unacknowledged ARMMSG.
    if (!replies_.empty()) {
        std::uint32_t ctrl = 0, irq = 0;
        if (memory.Read32(kPpcCtrl, ctrl) && memory.Read32(kPpcIrqFlag, irq) &&
            (ctrl & (kCtrlY1 | kCtrlY2)) == 0u && (irq & kIrqBit) == 0u) {
            PendingReply r = replies_.front();
            // Pending completions need their words written now.
            IosMemory m2(memory);
            m2.Write32(r.address + kReqCommand, static_cast<std::uint32_t>(IosCommand::Reply));
            m2.Write32(r.address + kReqResult, static_cast<std::uint32_t>(r.result));
            m2.Write32(r.address + kReqFd, r.command);
            if (memory.PostWiiIpcReply(r.address)) {
                replies_.pop_front();
                ++stats_.replies_posted;
                changed = true;
            }
        }
    }
    return changed;
}

} // namespace ios
} // namespace double_rock
