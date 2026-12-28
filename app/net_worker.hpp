#pragma once

#include "double_rock/udp_transport.hpp"

#include <3ds.h>

#include <atomic>

namespace double_rock::app {

// Every question to the console's network waits for an answer of another processor core. Asked
// by the game itself, some hundred times a second, that took a third of its speed. While a game
// runs, this thread asks instead, and the game only looks into two queues in memory.
class NetWorker final : public net::UdpTransport::Wire, public net::Transport {
public:
    ~NetWorker() override { Stop(); }
    // Over the internet or Wi-Fi: `line` sends and receives through this until Stop().
    bool Start(net::UdpTransport& line) noexcept;
    // By the consoles' own wireless: this is used in place of `wireless`.
    bool Start(net::Transport& wireless) noexcept;
    void Stop() noexcept; // sends what is left first
    bool running() const noexcept { return thread_ != nullptr; }

    bool SendTo(const net::UdpAddress& to, const std::uint8_t* data, std::size_t size) noexcept override;
    std::size_t ReceiveFrom(net::UdpAddress& from, std::uint8_t* data, std::size_t capacity) noexcept override;
    bool Send(const std::uint8_t* data, std::size_t size) noexcept override { return SendTo({}, data, size); }
    std::size_t Receive(std::uint8_t* data, std::size_t capacity) noexcept override
    {
        net::UdpAddress from;
        return ReceiveFrom(from, data, capacity);
    }

private:
    // One writes, one reads: no lock is needed.
    struct Queue {
        static constexpr std::uint32_t kPackets = 64u, kBytes = 256u;
        struct Packet {
            net::UdpAddress address{};
            std::uint16_t size{};
            std::uint8_t data[kBytes];
        };
        Packet packets[kPackets];
        std::atomic<std::uint32_t> written{0u}, read{0u};
        bool Full() const noexcept
        {
            return written.load(std::memory_order_relaxed) - read.load(std::memory_order_acquire) == kPackets;
        }
        bool Put(const net::UdpAddress& address, const std::uint8_t* data, std::size_t size) noexcept;
        std::size_t Take(net::UdpAddress& address, std::uint8_t* data, std::size_t capacity) noexcept;
    };
    bool Begin() noexcept;
    void Work() noexcept;

    Queue out_, in_;
    net::UdpTransport* line_{};
    net::Transport* wireless_{};
    Thread thread_{};
    LightEvent wake_{};
    std::atomic<bool> stop_{false};
};

} // namespace double_rock::app
