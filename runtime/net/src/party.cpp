#include "double_rock/party.hpp"

#include <cstring>

namespace double_rock::net {
namespace {
constexpr std::uint32_t kMagic = 0x44505459u; // "DPTY"
constexpr std::uint8_t kVersion = 1u;
}

// 0 magic, 4 version, 5 host, 6 phase, 7 round, 8 character, 9 ready, 12 content, 16 name
void Party::Say() noexcept
{
    std::uint8_t text[kBytes]{};
    for (unsigned i = 0u; i < 4u; ++i) {
        text[i] = static_cast<std::uint8_t>(kMagic >> (24u - i * 8u));
        text[12u + i] = static_cast<std::uint8_t>(own_.content >> (24u - i * 8u));
    }
    text[4] = kVersion;
    text[5] = host_ ? 1u : 0u;
    text[6] = static_cast<std::uint8_t>(own_.phase);
    text[7] = own_.round;
    text[8] = own_.character;
    text[9] = own_.ready ? 1u : 0u;
    std::memcpy(text + 16, own_.name, kNameText);
    way_->Send(text, kBytes);
    told_ = now_;
    changed_ = false;
}

bool Party::Read(const std::uint8_t* data, std::size_t size) noexcept
{
    if (size != kBytes || data[0] != 'D' || data[1] != 'P' || data[2] != 'T' || data[3] != 'Y') return false;
    if (data[4] != kVersion || (data[5] != 0u) == host_ || data[6] < 1u || data[6] > 4u) return true;
    if (heard_ && other_.phase == Phase::Left) return true; // a late one from before
    // Packets may overtake each other: an older game does not come back.
    if (heard_ && static_cast<std::int8_t>(data[7] - other_.round) < 0) return true;
    // In the same round only forwards: from the game to the lobby.
    if (heard_ && data[7] == other_.round && other_.phase == Phase::Lobby && data[6] == 2u) return true;
    other_.phase = static_cast<Phase>(data[6]);
    other_.round = data[7];
    other_.character = data[8];
    other_.ready = data[9] != 0u;
    other_.content = static_cast<std::uint32_t>(data[12]) << 24u | static_cast<std::uint32_t>(data[13]) << 16u |
                     static_cast<std::uint32_t>(data[14]) << 8u | data[15];
    for (std::size_t i = 0u; i < kNameText; ++i) {
        const std::uint8_t c = data[16u + i];
        other_.name[i] = c >= 0x20u && c < 0x7Fu && i + 1u < kNameText ? static_cast<char>(c) : '\0';
        if (other_.name[i] == '\0') break;
    }
    heard_ = true;
    heard_at_ = now_;
    return true;
}

void Party::Open(Transport& way, bool host, std::uint32_t now_ms) noexcept
{
    *this = Party{};
    way_ = &way;
    host_ = host;
    now_ = heard_at_ = now_ms;
    changed_ = true;
}

void Party::Close(std::uint32_t now_ms) noexcept
{
    if (way_ == nullptr) return;
    now_ = now_ms;
    if (own_.phase != Phase::Removed) own_.phase = Phase::Left;
    for (int i = 0; i < 4; ++i) Say(); // nobody answers it
    way_ = nullptr;
}

void Party::SetOwn(std::uint8_t character, bool ready, std::uint32_t content, const char* name) noexcept
{
    char clean[kNameText]{};
    std::strncpy(clean, name, kNameText - 1u);
    if (own_.character == character && own_.ready == ready && own_.content == content &&
        std::strcmp(own_.name, clean) == 0)
        return;
    own_.character = character;
    own_.ready = ready;
    own_.content = content;
    std::memcpy(own_.name, clean, kNameText);
    changed_ = true;
}

void Party::Tell(std::uint32_t now_ms) noexcept
{
    if (way_ == nullptr) return;
    now_ = now_ms;
    if (changed_ || now_ - told_ >= kTellMs) Say();
}

void Party::Poll(std::uint32_t now_ms) noexcept
{
    if (way_ == nullptr) return;
    now_ = now_ms;
    // Of a game that is over: sent again and again, and of no use here.
    std::uint8_t rest[CoopLink::kPacketBytes + 1u];
    for (int i = 0; i < 32 && Receive(rest, sizeof(rest)) != 0u; ++i) {}
    Tell(now_ms);
}

bool Party::CanStart() const noexcept
{
    return way_ != nullptr && host_ && heard_ && own_.phase == Phase::Lobby && other_.phase == Phase::Lobby &&
           other_.round == own_.round && other_.ready;
}

bool Party::StartGame(std::uint32_t now_ms) noexcept
{
    if (!CanStart()) return false;
    now_ = now_ms;
    ++own_.round;
    own_.phase = Phase::Game;
    for (int i = 0; i < 2; ++i) Say();
    return true;
}

bool Party::Called() const noexcept
{
    return way_ != nullptr && !host_ && heard_ && own_.phase == Phase::Lobby && other_.phase == Phase::Game &&
           other_.round != own_.round;
}

void Party::Follow(std::uint32_t now_ms) noexcept
{
    if (!Called()) return;
    now_ = now_ms;
    own_.round = other_.round;
    own_.phase = Phase::Game;
    for (int i = 0; i < 2; ++i) Say();
}

void Party::EndGame(std::uint32_t now_ms) noexcept
{
    if (way_ == nullptr || own_.phase != Phase::Game) return;
    now_ = now_ms;
    own_.phase = Phase::Lobby;
    for (int i = 0; i < 3; ++i) Say();
}

bool Party::OtherEnded() const noexcept
{
    if (way_ == nullptr || own_.phase != Phase::Game || !heard_) return false;
    return other_.phase == Phase::Left || other_.phase == Phase::Removed ||
           (other_.phase == Phase::Lobby && other_.round == own_.round);
}

void Party::Remove(std::uint32_t now_ms) noexcept
{
    if (way_ == nullptr || !host_) return;
    own_.phase = Phase::Removed;
    Close(now_ms);
}

bool Party::Gone(std::uint32_t now_ms) const noexcept
{
    return way_ != nullptr && ((heard_ && (other_.phase == Phase::Left || other_.phase == Phase::Removed)) ||
                               now_ms - heard_at_ > kGoneMs);
}

bool Party::Send(const std::uint8_t* data, std::size_t size) noexcept
{
    return way_ != nullptr && way_->Send(data, size);
}

std::size_t Party::Receive(std::uint8_t* data, std::size_t capacity) noexcept
{
    if (way_ == nullptr) return 0u;
    for (int i = 0; i < 64; ++i) {
        const std::size_t size = way_->Receive(data, capacity);
        if (size == 0u) return 0u;
        if (!Read(data, size)) return size;
    }
    return 0u;
}

} // namespace double_rock::net
