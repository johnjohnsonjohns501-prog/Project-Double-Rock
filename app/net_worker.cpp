#if DR_COOP
#include "net_worker.hpp"

#include <cstring>

namespace double_rock::app {

bool NetWorker::Queue::Put(const net::UdpAddress& address, const std::uint8_t* data, std::size_t size) noexcept
{
    if (size > kBytes || Full()) return false; // as on any network: it is sent again
    const std::uint32_t at = written.load(std::memory_order_relaxed);
    Packet& packet = packets[at % kPackets];
    packet.address = address;
    packet.size = static_cast<std::uint16_t>(size);
    std::memcpy(packet.data, data, size);
    written.store(at + 1u, std::memory_order_release);
    return true;
}

std::size_t NetWorker::Queue::Take(net::UdpAddress& address, std::uint8_t* data, std::size_t capacity) noexcept
{
    const std::uint32_t at = read.load(std::memory_order_relaxed);
    if (at == written.load(std::memory_order_acquire)) return 0u;
    const Packet& packet = packets[at % kPackets];
    const std::size_t size = packet.size <= capacity ? packet.size : 0u;
    address = packet.address;
    std::memcpy(data, packet.data, size);
    read.store(at + 1u, std::memory_order_release);
    return size;
}

bool NetWorker::Start(net::UdpTransport& line) noexcept
{
    Stop();
    line_ = &line;
    if (!Begin()) return false;
    line.Through(this);
    return true;
}

bool NetWorker::Start(net::Transport& wireless) noexcept
{
    Stop();
    wireless_ = &wireless;
    return Begin();
}

bool NetWorker::Begin() noexcept
{
    out_.written = out_.read = in_.written = in_.read = 0u;
    stop_ = false;
    LightEvent_Init(&wake_, RESET_ONESHOT);
    s32 priority = 0x30;
    svcGetThreadPriority(&priority, CUR_THREAD_HANDLE);
    // Before the game, after the sound: it nearly always sleeps or waits for an answer.
    thread_ = threadCreate([](void* self) { static_cast<NetWorker*>(self)->Work(); }, this,
                           16u * 1024u, priority - 2, 0, false);
    if (thread_ == nullptr) line_ = nullptr, wireless_ = nullptr;
    return thread_ != nullptr;
}

void NetWorker::Stop() noexcept
{
    if (thread_ == nullptr) return;
    stop_.store(true, std::memory_order_release);
    LightEvent_Signal(&wake_);
    threadJoin(thread_, U64_MAX);
    threadFree(thread_);
    thread_ = nullptr;
    if (line_ != nullptr) line_->Through(nullptr);
    line_ = nullptr;
    wireless_ = nullptr;
}

void NetWorker::Work() noexcept
{
    std::uint8_t data[Queue::kBytes];
    net::UdpAddress address;
    for (;;) {
        const bool last = stop_.load(std::memory_order_acquire);
        while (const std::size_t size = out_.Take(address, data, sizeof data)) {
            if (line_ != nullptr) line_->SocketSend(address, data, size);
            else wireless_->Send(data, size);
        }
        if (last) return;
        for (int i = 0; i < 32 && !in_.Full(); ++i) {
            const std::size_t size = line_ != nullptr ? line_->SocketReceive(address, data, sizeof data)
                                                      : wireless_->Receive(data, sizeof data);
            if (size == 0u) break;
            in_.Put(address, data, size);
        }
        LightEvent_WaitTimeout(&wake_, 2000000ll);
    }
}

bool NetWorker::SendTo(const net::UdpAddress& to, const std::uint8_t* data, std::size_t size) noexcept
{
    const bool good = out_.Put(to, data, size);
    LightEvent_Signal(&wake_);
    return good;
}

std::size_t NetWorker::ReceiveFrom(net::UdpAddress& from, std::uint8_t* data, std::size_t capacity) noexcept
{
    return in_.Take(from, data, capacity);
}

} // namespace double_rock::app
#endif
