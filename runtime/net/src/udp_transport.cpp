#include "double_rock/udp_transport.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>

namespace double_rock::net {
namespace {
constexpr std::uint32_t kMagic = 0x4B4E4B44u; // "DKNK"
constexpr std::size_t kKnockBytes = 24u;
constexpr std::uint32_t kStunCookie = 0x2112A442u;
// Of other sizes, so that no older version takes them for a knock.
constexpr std::size_t kLookBytes = 28u, kRoomBytes = 44u;

void Put(std::uint8_t* at, std::uint32_t value) noexcept
{
    for (unsigned i = 0u; i < 4u; ++i) at[i] = static_cast<std::uint8_t>(value >> (24u - i * 8u));
}
std::uint32_t Get(const std::uint8_t* at) noexcept
{
    return static_cast<std::uint32_t>(at[0]) << 24u | static_cast<std::uint32_t>(at[1]) << 16u |
           static_cast<std::uint32_t>(at[2]) << 8u | at[3];
}
} // namespace

bool UdpTransport::Open(bool host, std::uint32_t game, std::uint32_t key) noexcept
{
    Close();
    *this = UdpTransport{};
    host_ = host;
    game_ = game;
    key_ = key | 1u;
    const int made = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (made < 0) return false;
    sockaddr_in here{};
    here.sin_family = AF_INET;
    here.sin_addr.s_addr = htonl(INADDR_ANY);
    const int yes = 1; // for Look; the 3DS needs no leave for it and may refuse
    ::setsockopt(made, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes));
    // One network only: a router would throw these away. Local() is what counts, though.
    const int hops = 1;
    ::setsockopt(made, IPPROTO_IP, IP_TTL, &hops, sizeof(hops));
    // Only the host's number has to be known. The other one takes any, but never the
    // host's: on one PC it would take the host's place and find itself.
    bool bound = false;
    for (std::uint32_t i = 0u; !bound && i < (host ? 1u : 8u); ++i) {
        here.sin_port = htons(static_cast<std::uint16_t>(
            host ? kPort : kPort + 1u + (key_ / 2u + i * 131u) % 2000u));
        bound = ::bind(made, reinterpret_cast<sockaddr*>(&here), sizeof(here)) == 0;
    }
    const int flags = bound ? ::fcntl(made, F_GETFL, 0) : -1;
    if (flags < 0 || ::fcntl(made, F_SETFL, flags | O_NONBLOCK) != 0) {
        ::close(made);
        return false;
    }
    socket_ = made;
    port_ = ntohs(here.sin_port);
    return true;
}

// The addresses that home networks use among themselves and the internet does not know.
bool UdpTransport::Local(std::uint32_t ip) noexcept
{
    return ip >> 24u == 10u || ip >> 20u == 0xAC1u || ip >> 16u == 0xC0A8u || ip >> 16u == 0xA9FEu ||
           ip >> 24u == 127u || ip == 0xFFFFFFFFu;
}

void UdpTransport::Close() noexcept
{
    if (socket_ >= 0) ::close(socket_);
    socket_ = -1;
    answered_ = 0u;
}

bool UdpTransport::SendTo(const UdpAddress& to, const std::uint8_t* data,
                          std::size_t size) noexcept
{
    if (socket_ < 0 || to.port == 0u || (!world_ && !Local(to.ip))) return false;
    return wire_ != nullptr ? wire_->SendTo(to, data, size) : SocketSend(to, data, size);
}

bool UdpTransport::SocketSend(const UdpAddress& to, const std::uint8_t* data, std::size_t size) const noexcept
{
    sockaddr_in there{};
    there.sin_family = AF_INET;
    there.sin_addr.s_addr = htonl(to.ip);
    there.sin_port = htons(to.port);
    return ::sendto(socket_, data, size, 0, reinterpret_cast<const sockaddr*>(&there),
                    sizeof(there)) == static_cast<ssize_t>(size);
}

// 0 magic, 4 kind (1 knock, 2 answer), 8 game, 12 key, 16 the knocker's clock, 20 the room
void UdpTransport::Knock(std::uint8_t kind, std::uint32_t stamp) noexcept
{
    std::uint8_t packet[kKnockBytes]{};
    Put(packet, kMagic);
    packet[4] = kind;
    Put(packet + 8, game_);
    Put(packet + 12, key_);
    Put(packet + 16, stamp);
    Put(packet + 20, tag_);
    SendTo(other_, packet, sizeof(packet));
}

// True: not for the game.
bool UdpTransport::Own(const std::uint8_t* data, std::size_t size, const UdpAddress& from) noexcept
{
    if (world_) {
        if (server_.port != 0u && from == server_) {
            // The answer to AskOutside: look for the address in it.
            if (size < 20u || Get(data) >> 16u != 0x0101u || Get(data + 4) != kStunCookie || Get(data + 8) != key_)
                return true;
            const std::size_t end = std::min<std::size_t>(size, 20u + (Get(data) & 0xFFFFu));
            for (std::size_t at = 20u; at + 4u <= end;) {
                const std::uint32_t head = Get(data + at), length = head & 0xFFFFu;
                if (head >> 16u == 0x0020u && length >= 8u && at + 12u <= end && data[at + 5u] == 1u) {
                    outside_.port = static_cast<std::uint16_t>((data[at + 6u] << 8u | data[at + 7u]) ^ (kStunCookie >> 16u));
                    outside_.ip = Get(data + at + 8u) ^ kStunCookie;
                }
                at += 4u + ((length + 3u) & ~std::size_t{3u});
            }
            return true;
        }
        // Whoever does not know what only the partner knows gets no answer at all.
        if (size == kKnockBytes && Get(data) == kMagic && (tag_ == 0u || Get(data + 20) != tag_ || Get(data + 8) != game_)) return true;
    }
    // Asked from the internet, nobody here has a room: WorldParties is for that.
    if (size == kLookBytes && Get(data) == kMagic && data[4] == 4u) {
        if (!Local(from.ip)) return true;
        if (host_ && tag_ != 0u && other_key_ == 0u && Get(data + 12) != key_) TellRoom(from);
        return true;
    }
    if (size == kRoomBytes && Get(data) == kMagic && data[4] == 5u) {
        if (looking_ && Local(from.ip)) HearRoom(data, from);
        return true;
    }
    if (size == kKnockBytes && Get(data) == kMagic) {
        const std::uint32_t key = Get(data + 12);
        if (key == key_) return true; // our own, come back
        if (Get(data + 8) != game_) {
            if (data[4] == 1u && other_key_ == 0u) {
                // So that the other side can say it too; it knows no key of ours.
                const UdpAddress kept = other_;
                other_ = from;
                Knock(3u, 0u);
                other_ = kept;
            }
            other_game_ = other_key_ == 0u;
            other_game_at_ = now_;
            return true;
        }
        // Only who comes through the open room's name, and not for another room.
        if (other_key_ == 0u && (looking_ || Get(data + 20) != tag_)) return true;
        // The first who knocks is the partner. The same one may come from another
        // address later: some routers change it.
        if (other_key_ == 0u && (host_ || world_ || from.ip == other_.ip)) other_key_ = key;
        if (key != other_key_) return true;
        other_ = from;
        calling_ = true;
        heard_ = now_;
        if (data[4] == 1u) {
            Knock(2u, Get(data + 16));
        } else if (data[4] == 2u) {
            const std::uint32_t trip = now_ - Get(data + 16);
            if (trip > 5000u || !measure_) return true;
            times_[answered_++ % kTimes] = trip;
            // The middle of the last ones, and how far most are above it. Not the mean: an
            // answer from a console that was busy, as with its keyboard, says nothing.
            std::uint32_t sorted[kTimes];
            const std::uint32_t count = std::min(answered_, kTimes);
            std::copy(times_, times_ + count, sorted);
            std::sort(sorted, sorted + count);
            trip_ = sorted[count / 2u];
            uneven_ = sorted[count * 3u / 4u] - trip_;
        }
        return true;
    }
    if (other_key_ == 0u || !(from == other_)) return true; // a stranger
    heard_ = now_;
    return false;
}

void UdpTransport::Poll(std::uint32_t now_ms, bool measure) noexcept
{
    measure_ = measure;
    now_ = now_ms;
    std::uint8_t rest[CoopLink::kPacketBytes + 1u];
    // What is meant for a stage is sent again and again; between stages nobody needs it.
    for (int i = 0; i < 32 && Receive(rest, sizeof(rest)) != 0u; ++i) {}
    // The partner has gone: whoever knocks next may take the place.
    if (host_ && gone(now_)) answered_ = other_key_ = 0u, calling_ = false;
    if (calling_ && now_ - knocked_ >= (together() ? kKeepMs : kKnockMs)) {
        knocked_ = now_;
        Knock(1u, now_);
        if (world_ && other_key_ == 0u && home_.port != 0u) {
            const UdpAddress kept = other_;
            other_ = home_;
            Knock(1u, now_);
            other_ = kept;
        }
    }
    if (world_ && server_.port != 0u && now_ - asked_ >= (outside_.port == 0u ? 500u : 15000u) && !calling_)
        AskOutside(server_, now_); // again and again: a router forgets a way that is not used
    if (!looking_) return;
    if (now_ - looked_ >= kLookMs) {
        looked_ = now_;
        Search();
    }
    std::size_t kept = 0u;
    for (std::size_t i = 0u; i < room_count_; ++i)
        if (now_ - rooms_[i].seen <= kRoomMs) rooms_[kept++] = rooms_[i];
    room_count_ = kept;
}

void UdpTransport::World() noexcept
{
    world_ = true;
    const int hops = 64;
    ::setsockopt(socket_, IPPROTO_IP, IP_TTL, &hops, sizeof(hops));
}

void UdpTransport::AskOutside(const UdpAddress& server, std::uint32_t now_ms) noexcept
{
    if (!world_) return;
    server_ = server;
    asked_ = now_ms;
    std::uint8_t request[20]{};
    Put(request, 0x00010000u); // binding request, nothing attached
    Put(request + 4, kStunCookie);
    Put(request + 8, key_);
    Put(request + 12, key_ * 2654435761u);
    Put(request + 16, ~key_);
    SendTo(server_, request, sizeof(request));
}

void UdpTransport::CallBoth(const UdpAddress& outside, const UdpAddress& home, std::uint32_t tag, bool host) noexcept
{
    if (!world_) return;
    Forget();
    host_ = host;
    looking_ = false;
    tag_ = tag;
    other_ = outside;
    home_ = Local(home.ip) ? home : UdpAddress{}; // nobody makes this console call strangers
    calling_ = true;
    knocked_ = now_ - kKnockMs;
}

void UdpTransport::Forget() noexcept
{
    calling_ = other_game_ = false;
    tag_ = other_key_ = answered_ = trip_ = uneven_ = 0u;
    other_ = home_ = UdpAddress{};
}

bool UdpTransport::CleanName(const char* text, char (&name)[kNameText]) noexcept
{
    std::size_t at = 0u;
    for (const char* c = text; *c != '\0' && at + 1u < kNameText; ++c) {
        const auto letter = static_cast<unsigned char>(*c);
        if (letter < 0x20u || letter > 0x7Eu || (letter == ' ' && (at == 0u || name[at - 1u] == ' '))) continue;
        name[at++] = *c;
    }
    while (at != 0u && name[at - 1u] == ' ') --at;
    name[at] = '\0';
    return at != 0u;
}

void UdpTransport::OpenRoom(const char* name) noexcept
{
    if (!CleanName(name, name_)) std::memcpy(name_, "Room", 5u);
    tag_ = ((key_ + ++opened_) * 2654435761u) | 1u; // another one each time
}

void UdpTransport::Look(std::uint32_t own) noexcept
{
    own_ = own;
    looking_ = true;
    calling_ = false;
    other_key_ = answered_ = tag_ = 0u;
    Refresh();
}

bool UdpTransport::Enter(const Room& room) noexcept
{
    if (room.game != game_) return false;
    Forget();
    tag_ = room.tag;
    other_ = room.at;
    looking_ = false;
    calling_ = true;
    return true;
}

// 0 magic, 4 kind (4 who has a room, 5 a room), 8 game, 12 key, 16 the room, 20 its name
void UdpTransport::TellRoom(const UdpAddress& to) noexcept
{
    std::uint8_t packet[kRoomBytes]{};
    Put(packet, kMagic);
    packet[4] = 5u;
    Put(packet + 8, game_);
    Put(packet + 12, key_);
    Put(packet + 16, tag_);
    std::memcpy(packet + 20, name_, kNameText);
    SendTo(to, packet, sizeof(packet));
}

void UdpTransport::HearRoom(const std::uint8_t* data, const UdpAddress& from) noexcept
{
    char text[kNameText];
    Room room;
    std::memcpy(text, data + 20, kNameText);
    text[kNameText - 1u] = '\0';
    if (!CleanName(text, room.name) || Get(data + 16) == 0u) return;
    room.at = from;
    room.game = Get(data + 8);
    room.tag = Get(data + 16);
    room.seen = now_;
    std::size_t i = 0u;
    while (i < room_count_ && !(rooms_[i].at == from)) ++i;
    if (i == kRooms) return;
    rooms_[i] = room;
    room_count_ = std::max(room_count_, i + 1u);
}

// To everybody at once; and as some routers do not pass that on, to a few addresses of
// this network in turn, all of them within four seconds.
void UdpTransport::Search() noexcept
{
    std::uint8_t packet[kLookBytes]{};
    Put(packet, kMagic);
    packet[4] = 4u;
    Put(packet + 8, game_);
    Put(packet + 12, key_);
    SendTo({0xFFFFFFFFu, kPort}, packet, sizeof(packet));
    for (int i = 0; i < 28 && own_ != 0u; ++i) {
        next_ = next_ % 254u + 1u;
        SendTo({(own_ & 0xFFFFFF00u) | next_, kPort}, packet, sizeof(packet));
    }
}

std::uint32_t UdpTransport::Delay(std::uint32_t step_ms) const noexcept
{
    // Half the way there and back, what it varies by, and a step to be read in.
    const std::uint32_t ms = trip_ / 2u + uneven_ * 2u;
    const std::uint32_t step = std::max<std::uint32_t>(step_ms, 1u);
    return std::clamp((ms + step - 1u) / step + 1u, CoopLink::kDelay, CoopLink::kLongestDelay);
}

bool UdpTransport::Send(const std::uint8_t* data, std::size_t size) noexcept
{
    return other_key_ != 0u && SendTo(other_, data, size);
}

// 0: none. An empty packet, which nobody here sends, counts as none too.
std::size_t UdpTransport::SocketReceive(UdpAddress& from, std::uint8_t* data, std::size_t capacity) const noexcept
{
    sockaddr_in there{};
    socklen_t length = sizeof(there);
    const ssize_t size = ::recvfrom(socket_, data, capacity, 0, reinterpret_cast<sockaddr*>(&there), &length);
    if (size <= 0) return 0u;
    from = {ntohl(there.sin_addr.s_addr), ntohs(there.sin_port)};
    return static_cast<std::size_t>(size);
}

std::size_t UdpTransport::Receive(std::uint8_t* data, std::size_t capacity) noexcept
{
    if (socket_ < 0) return 0u;
    for (int i = 0; i < 64; ++i) {
        std::uint8_t packet[256];
        UdpAddress source;
        const std::size_t size = wire_ != nullptr ? wire_->ReceiveFrom(source, packet, sizeof(packet))
                                                  : SocketReceive(source, packet, sizeof(packet));
        if (size == 0u) return 0u;
        if (!world_ && !Local(source.ip)) continue; // nobody from outside is listened to
        if (Own(packet, size, source) || size > capacity) continue;
        std::memcpy(data, packet, size);
        return size;
    }
    return 0u;
}

} // namespace double_rock::net
