#include "double_rock/coop_link.hpp"

#include <algorithm>

namespace double_rock::net {
namespace {
constexpr std::uint32_t kMagic = 0x44524332u; // "DRC2"
constexpr std::uint32_t kMask = CoopLink::kWindow - 1u;
static_assert((CoopLink::kWindow & kMask) == 0u);
static_assert(CoopLink::kDelay > 0u && CoopLink::kLongestDelay * 2u < CoopLink::kPerPacket);

void Put32(std::uint8_t* at, std::uint32_t value) noexcept
{
    for (unsigned i = 0u; i < 4u; ++i) at[i] = static_cast<std::uint8_t>(value >> (i * 8u));
}
std::uint32_t Get32(const std::uint8_t* at) noexcept
{
    return at[0] | static_cast<std::uint32_t>(at[1]) << 8u |
           static_cast<std::uint32_t>(at[2]) << 16u | static_cast<std::uint32_t>(at[3]) << 24u;
}
} // namespace

const char* LinkEndText(LinkEnd end) noexcept
{
    switch (end) {
    case LinkEnd::None: return "connected";
    case LinkEnd::LeftHere: return "you left";
    case LinkEnd::LeftThere: return "the other player left";
    case LinkEnd::Silent: return "connection lost";
    case LinkEnd::OtherVersion: return "the other console has another version";
    case LinkEnd::OtherGame: return "the other console plays something else";
    case LinkEnd::SameRole: return "both consoles are host, or both joined";
    case LinkEnd::Diverged: return "the two games no longer match";
    }
    return "?";
}

void CoopLink::Open(Transport& transport, bool host, std::uint32_t game,
                    std::uint32_t session, const std::array<std::uint32_t, 2>& seeds,
                    std::uint32_t now_ms, std::uint32_t delay) noexcept
{
    *this = CoopLink{};
    delay_ = std::clamp(delay, kDelay, kLongestDelay);
    transport_ = &transport;
    host_ = host;
    game_ = game;
    other_game_ = 0u;
    session_ = session;
    seeds_ = seeds;
    state_ = LinkState::Greeting;
    last_heard_ = now_ms;
    Send(Kind::Hello, now_ms);
}

void CoopLink::Finish(LinkEnd end) noexcept
{
    if (state_ == LinkState::Closed || state_ == LinkState::Idle) return;
    state_ = LinkState::Closed;
    end_ = end;
}

// What is wrong shows in any packet: sent again, the other side sees it as well.
void CoopLink::Refuse(LinkEnd end, std::uint32_t now_ms) noexcept
{
    if (state_ == LinkState::Closed || state_ == LinkState::Idle) return;
    const Kind kind = state_ == LinkState::Playing ? Kind::Input : Kind::Hello;
    for (int i = 0; i < 3; ++i) Send(kind, now_ms);
    Finish(end);
}

void CoopLink::Close() noexcept
{
    if (state_ == LinkState::Closed || state_ == LinkState::Idle) return;
    // Nobody answers a farewell; three make a loss unlikely, silence covers the rest.
    for (int i = 0; i < 3; ++i) Send(Kind::Bye, last_sent_);
    Finish(LinkEnd::LeftHere);
}

// 0 magic, 4 version, 5 kind, 6 role, 7 count, 8 game, 12 first step (greeting: the delay), 16 needs,
// 20 checked step, 24 checked value (greeting: the seeds), 28 session, 32 buttons
void CoopLink::Send(Kind kind, std::uint32_t now_ms) noexcept
{
    std::uint8_t packet[kPacketBytes]{};
    // From the first step the other side lacks, so a lost packet costs nothing but time.
    const std::uint32_t first = std::max(other_needs_, own_end_ > kWindow ? own_end_ - kWindow : 0u);
    const std::uint32_t count = kind == Kind::Input ? std::min(own_end_ - first, kPerPacket) : 0u;
    Put32(packet, kMagic);
    packet[4] = static_cast<std::uint8_t>(kVersion);
    packet[5] = static_cast<std::uint8_t>(kind);
    packet[6] = static_cast<std::uint8_t>((host_ ? 1u : 0u) | (heard_ ? 2u : 0u) | (waited_lately_ ? 4u : 0u));
    packet[7] = static_cast<std::uint8_t>(count);
    Put32(packet + 8, game_);
    Put32(packet + 12, kind == Kind::Hello ? delay_ : first);
    Put32(packet + 16, other_end_);
    Put32(packet + 20, kind == Kind::Hello ? seeds_[0] : own_check_step_);
    Put32(packet + 24, kind == Kind::Hello ? seeds_[1] : own_check_);
    Put32(packet + 28, session_);
    for (std::uint32_t i = 0u; i < count; ++i) {
        const std::uint16_t value = own_[(first + i) & kMask];
        packet[kHeaderBytes + i * 2u] = static_cast<std::uint8_t>(value);
        packet[kHeaderBytes + 1u + i * 2u] = static_cast<std::uint8_t>(value >> 8u);
    }
    if (transport_ != nullptr) transport_->Send(packet, kHeaderBytes + count * 2u);
    last_sent_ = now_ms;
}

bool CoopLink::ReadGreeting(const std::uint8_t* data, std::size_t size, bool host,
                            std::uint32_t& game) noexcept
{
    if (size != kHeaderBytes || Get32(data) != kMagic || data[4] != kVersion ||
        data[5] != static_cast<std::uint8_t>(Kind::Hello) || ((data[6] & 1u) != 0u) == host)
        return false;
    game = Get32(data + 8);
    return true;
}

void CoopLink::Take(const std::uint8_t* data, std::size_t size, std::uint32_t now_ms) noexcept
{
    if (size < kHeaderBytes || Get32(data) != kMagic) { ++rejected_; return; }
    if (data[4] != kVersion) { Refuse(LinkEnd::OtherVersion, now_ms); return; }
    const std::uint32_t count = data[7];
    const Kind kind = static_cast<Kind>(data[5]);
    if (count > kPerPacket || size != kHeaderBytes + count * 2u || data[5] < 1u || data[5] > 3u) {
        ++rejected_;
        return;
    }
    const std::uint32_t session = Get32(data + 28);
    if (session < session_) return; // a late one of the game before
    if (session > session_) {
        // The other side has gone on to its next stage without us.
        if (state_ == LinkState::Playing) Finish(LinkEnd::LeftThere);
        if (state_ != LinkState::Greeting || kind != Kind::Hello) return;
        // Here a stage was played alone: count on from the other side's number.
        session_ = session;
        was_heard_ = false;
    }
    if (((data[6] & 1u) != 0u) == host_) { Refuse(LinkEnd::SameRole, now_ms); return; }
    other_game_ = Get32(data + 8);
    if (Get32(data + 8) != game_) { Refuse(LinkEnd::OtherGame, now_ms); return; }
    if (kind == Kind::Bye) { Finish(LinkEnd::LeftThere); return; }

    last_heard_ = now_ms;
    heard_ = true;
    was_heard_ = was_heard_ || (data[6] & 2u) != 0u;
    // Before the first step only: it cannot change once buttons are counted.
    if (kind == Kind::Hello && !host_ && state_ == LinkState::Greeting)
        delay_ = std::clamp(Get32(data + 12), kDelay, kLongestDelay);
    if (kind == Kind::Hello) other_seeds_ = {Get32(data + 20), Get32(data + 24)};
    if (state_ == LinkState::Greeting && was_heard_) state_ = LinkState::Ready;
    if (kind == Kind::Input && Get32(data + 20) > other_check_step_) {
        other_check_step_ = Get32(data + 20);
        other_check_ = Get32(data + 24);
        Compare();
    }
    if (kind != Kind::Input || state_ == LinkState::Closed) return;

    const std::uint32_t first = Get32(data + 12), needs = Get32(data + 16);
    // Numbers that cannot come from a partner in the same game are not used.
    if (first > other_end_ || needs > own_end_ ||
        first + count > step_ + kWindow) {
        ++rejected_;
        return;
    }
    other_needs_ = std::max(other_needs_, needs);
    other_waited_ = (data[6] & 4u) != 0u;
    for (std::uint32_t at = other_end_; at < first + count; ++at) {
        const std::uint8_t* from = data + kHeaderBytes + (at - first) * 2u;
        other_[at & kMask] = static_cast<std::uint16_t>(from[0] | from[1] << 8u);
        other_end_ = at + 1u;
    }
}

void CoopLink::Compare() noexcept
{
    if (own_check_step_ == 0u || own_check_step_ != other_check_step_) return;
    if (own_check_ != other_check_) Refuse(LinkEnd::Diverged, last_sent_);
    else ++checked_;
}

void CoopLink::Check(std::uint32_t step, std::uint32_t value) noexcept
{
    if (state_ != LinkState::Playing || step <= own_check_step_) return;
    own_check_step_ = step;
    own_check_ = value;
    Compare();
}

void CoopLink::Poll(std::uint32_t now_ms) noexcept
{
    if (state_ == LinkState::Idle || state_ == LinkState::Closed) return;
    std::uint8_t packet[kPacketBytes + 1u];
    for (int i = 0; i < 32 && state_ != LinkState::Closed; ++i) {
        const std::size_t size = transport_->Receive(packet, sizeof(packet));
        if (size == 0u) break;
        Take(packet, size, now_ms);
    }
    if (state_ == LinkState::Closed) return;
    // Before anybody was there, waiting is not silence.
    if (heard_ && now_ms - last_heard_ > kSilentMs) { Finish(LinkEnd::Silent); return; }
    if (now_ms - last_sent_ >= kResendMs)
        Send(state_ == LinkState::Playing ? Kind::Input : Kind::Hello, now_ms);
}

void CoopLink::Start(std::uint32_t now_ms) noexcept
{
    if (state_ != LinkState::Ready) return;
    state_ = LinkState::Playing;
    // The first steps have no buttons: nobody could have sent them in time. What the
    // other side has sent already stays.
    own_end_ = delay_;
    least_delay_ = delay_;
    Send(Kind::Input, now_ms);
}

// Every 32 steps: did buttons come late here and there? Then it is the line, and both
// give theirs more of a head start. Late on one side only means that the other console
// is the slower one, which no head start helps.
void CoopLink::Adapt() noexcept
{
    if (step_ % kAdaptSteps != kAdaptSteps - 1u) return;
    waited_lately_ = long_waits_ * 8u >= kAdaptSteps;
    long_waits_ = 0u;
    if (waited_lately_ && other_waited_) {
        delay_ = std::min(delay_ + 1u, kLongestDelay);
        calm_ = 0u;
    } else if (waited_lately_ || other_waited_) {
        calm_ = 0u;
    } else if (++calm_ >= 20u && delay_ > least_delay_) {
        --delay_;
        calm_ = 0u;
    }
}

bool CoopLink::Step(std::uint16_t own, Buttons& out, std::uint32_t now_ms) noexcept
{
    if (state_ != LinkState::Playing) return false;
    if (!taken_) {
        // The head start of these buttons is this console's own matter: the other one
        // only takes them by number. One more step of it: the same buttons twice. One
        // less: none this time, the ones already sent last until then.
        const std::uint32_t ahead = own_end_ - step_;
        if (ahead <= delay_) own_[own_end_++ & kMask] = own;
        if (ahead < delay_) own_[own_end_++ & kMask] = own;
        taken_ = true;
        asked_ = now_ms;
        Send(Kind::Input, now_ms);
    }
    Poll(now_ms);
    if (state_ != LinkState::Playing) return false;
    if (other_end_ <= step_) { ++waits_; return false; }
    if (now_ms - asked_ >= kLongWaitMs) ++long_waits_;
    Adapt();
    out.player[host_ ? 0 : 1] = own_[step_ & kMask];
    out.player[host_ ? 1 : 0] = other_[step_ & kMask];
    ++step_;
    taken_ = false;
    return true;
}

} // namespace double_rock::net
