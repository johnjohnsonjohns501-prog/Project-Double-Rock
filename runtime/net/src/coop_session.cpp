#include "double_rock/coop_session.hpp"

#include <algorithm>
#include <cstring>

namespace double_rock::net {
namespace {
// 0 magic, 4 version, 5 part, 6 size of all, 8 sum of all, 12 nothing, 16 up to 80 bytes
constexpr std::uint32_t kProgressMagic = 0x47505244u;
constexpr std::size_t kPartHeader = 16u, kPartBytes = CoopLink::kPacketBytes - kPartHeader;

void Put(std::uint8_t* to, std::uint32_t value) noexcept
{
    for (int i = 0; i < 4; ++i) to[i] = static_cast<std::uint8_t>(value >> (i * 8));
}
std::uint32_t Get(const std::uint8_t* from) noexcept
{
    return from[0] | from[1] << 8u | from[2] << 16u | static_cast<std::uint32_t>(from[3]) << 24u;
}
std::uint32_t SumOf(const std::uint8_t* data, std::size_t size) noexcept
{
    std::uint32_t sum = 2166136261u;
    for (std::size_t i = 0; i < size; ++i) sum = (sum ^ data[i]) * 16777619u;
    return sum;
}
} // namespace

void CoopSession::Connect(Transport* transport, bool host) noexcept
{
    *this = CoopSession{};
    transport_ = transport;
    host_ = host;
}

void CoopSession::Disconnect() noexcept
{
    link_.Close();
    transport_ = nullptr;
    waiting_ = opened_ = false;
}

void CoopSession::GiveProgress(const std::uint8_t* data, std::size_t size) noexcept
{
    if (!host_ || size > kMostProgress) return;
    std::memcpy(progress_.data(), data, size);
    progress_size_ = size;
    progress_sum_ = SumOf(data, size);
}

void CoopSession::SendProgress(std::uint32_t now_ms) noexcept
{
    if (!host_ || progress_size_ == 0u || now_ms - progress_at_ < 60u) return;
    progress_at_ = now_ms;
    for (std::size_t at = 0u, part = 0u; at < progress_size_; at += kPartBytes, ++part) {
        std::uint8_t packet[CoopLink::kPacketBytes]{};
        const std::size_t size = std::min(kPartBytes, progress_size_ - at);
        Put(packet, kProgressMagic);
        packet[4] = static_cast<std::uint8_t>(CoopLink::kVersion);
        packet[5] = static_cast<std::uint8_t>(part);
        packet[6] = static_cast<std::uint8_t>(progress_size_);
        packet[7] = static_cast<std::uint8_t>(progress_size_ >> 8u);
        Put(packet + 8, progress_sum_);
        std::memcpy(packet + kPartHeader, progress_.data() + at, size);
        (void)transport_->Send(packet, kPartHeader + size);
    }
}

void CoopSession::ReadProgress(const std::uint8_t* data, std::size_t size, std::uint32_t now_ms) noexcept
{
    if (host_ || size <= kPartHeader || size > CoopLink::kPacketBytes || Get(data) != kProgressMagic ||
        data[4] != CoopLink::kVersion)
        return;
    const std::size_t all = data[6] | static_cast<std::size_t>(data[7]) << 8u, at = data[5] * kPartBytes;
    if (all == 0u || all > kMostProgress || at >= all ||
        size - kPartHeader != std::min(kPartBytes, all - at))
        return;
    if (Get(data + 8) != progress_sum_ || all != progress_size_) { // of another stage
        progress_sum_ = Get(data + 8);
        progress_size_ = all;
        progress_parts_ = 0u;
    }
    std::memcpy(progress_.data() + at, data + kPartHeader, size - kPartHeader);
    progress_parts_ |= 1u << data[5];
    progress_at_ = now_ms;
}

std::size_t CoopSession::TakeProgress(std::uint8_t* data, std::size_t capacity,
                                      std::uint32_t now_ms) const noexcept
{
    const std::size_t parts = (progress_size_ + kPartBytes - 1u) / kPartBytes;
    if (host_ || transport_ == nullptr || progress_size_ == 0u || progress_size_ > capacity ||
        progress_parts_ != (1u << parts) - 1u || now_ms - progress_at_ > 1500u ||
        SumOf(progress_.data(), progress_size_) != progress_sum_)
        return 0u;
    std::memcpy(data, progress_.data(), progress_size_);
    return progress_size_;
}

void CoopSession::Listen(std::uint32_t now_ms) noexcept
{
    if (transport_ == nullptr || opened_ || playing()) return;
    // The other side may be some steps behind, and miss our last buttons.
    if (left_ && link_.state() == LinkState::Playing && now_ms - left_at_ < 1000u) {
        link_.Poll(now_ms);
        return;
    }
    std::uint8_t data[CoopLink::kPacketBytes + 1u];
    std::uint32_t game = 0u;
    for (int i = 0; i < 64; ++i) {
        const std::size_t size = transport_->Receive(data, sizeof(data));
        if (size == 0u) break;
        ReadProgress(data, size, now_ms);
        if (!CoopLink::ReadGreeting(data, size, host_, game)) continue;
        other_stage_ = game;
        heard_ = now_ms;
    }
    if (now_ms - heard_ > 2000u) other_stage_ = 0u;
}

void CoopSession::LeaveStage(std::uint32_t now_ms) noexcept
{
    if (!playing()) return;
    left_ = true;
    left_at_ = now_ms;
    waiting_ = false;
    other_stage_ = 0u;
}

bool CoopSession::BeginStage(std::uint32_t stage, Seeds& seeds, std::uint32_t now_ms) noexcept
{
    if (transport_ == nullptr) return true;
    if (!opened_) {
        ++stages_;
        // What came while nobody listened is about an earlier stage.
        std::uint8_t old[CoopLink::kPacketBytes + 1u];
        for (int i = 0; i < 20000 && transport_->Receive(old, sizeof(old)) != 0u; ++i) {}
        link_.Open(*transport_, host_, stage, stages_, seeds, now_ms, delay_);
        since_ = now_ms;
        left_ = false;
        opened_ = waiting_ = true;
    }
    link_.Poll(now_ms);
    if (link_.other_game() != 0u) {
        other_stage_ = link_.other_game();
        heard_ = now_ms;
    }
    if (link_.state() == LinkState::Greeting) {
        SendProgress(now_ms);
        if (now_ms - since_ < kPatienceMs) return false;
        link_.Close();
    }
    stages_ = link_.session();
    if (link_.state() == LinkState::Ready) {
        if (!host_) seeds = link_.other_seeds();
        link_.Start(now_ms);
    }
    opened_ = waiting_ = false;
    return true;
}

bool CoopSession::Step(std::uint16_t own, std::uint32_t check, CoopLink::Buttons& out,
                       std::uint32_t now_ms) noexcept
{
    if (!playing()) return true;
    const std::uint32_t step = link_.step();
    if (step != 0u && step % 16u == 0u) link_.Check(step, check);
    waiting_ = !link_.Step(own, out, now_ms) && playing();
    return !waiting_;
}

void CoopSession::Poll(std::uint32_t now_ms) noexcept
{
    if (transport_ != nullptr) link_.Poll(now_ms);
}

} // namespace double_rock::net
