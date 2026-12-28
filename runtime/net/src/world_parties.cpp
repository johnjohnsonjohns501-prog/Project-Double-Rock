#include "double_rock/world_parties.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" {
#include "../third_party/monocypher/monocypher.h"
}

namespace double_rock::net {
namespace {
// 0 "DW", 2 version, 3 kind, 4 from; a party: 36 id, 40 name
// to one: 36 to, 68 nonce, 92 check, 108 locked: outside 6, home 6, nothing 4
constexpr std::size_t kLeftBytes = 36u, kHereBytes = 40u + UdpTransport::kNameText, kPlain = 16u, kLockedBytes = 108u + kPlain;
constexpr std::uint8_t kVersion = 2u;

void Put(std::uint8_t* at, std::uint32_t v) noexcept
{
    for (unsigned i = 0u; i < 4u; ++i) at[i] = static_cast<std::uint8_t>(v >> (24u - i * 8u));
}
std::uint32_t Get(const std::uint8_t* at) noexcept
{
    return static_cast<std::uint32_t>(at[0]) << 24u | static_cast<std::uint32_t>(at[1]) << 16u |
           static_cast<std::uint32_t>(at[2]) << 8u | at[3];
}
void PutAddress(std::uint8_t* at, const UdpAddress& a) noexcept
{
    Put(at, a.ip);
    at[4] = static_cast<std::uint8_t>(a.port >> 8u);
    at[5] = static_cast<std::uint8_t>(a.port);
}
UdpAddress GetAddress(const std::uint8_t* at) noexcept
{
    return {Get(at), static_cast<std::uint16_t>(at[4] << 8u | at[5])};
}
} // namespace

void WorldParties::Open(std::uint32_t game, const Random& random, std::uint32_t now_ms) noexcept
{
    Close();
    game_ = game;
    pool_ = random;
    now_ = now_ms;
    NewKeys();
}

// For every visit: nobody can tell that the same player comes back.
void WorldParties::NewKeys() noexcept
{
    std::uint8_t made[64], count[4];
    Put(count, ++count_);
    crypto_blake2b_keyed(made, 64u, pool_.data(), 64u, count, 4u);
    std::copy_n(made, 32u, secret_.begin());
    crypto_x25519_public_key(public_.data(), secret_.data());
    // The pool goes on as well, so that an old key cannot be found from a later one.
    Put(count, ++count_);
    crypto_blake2b_keyed(made, 64u, pool_.data(), 64u, count, 4u);
    std::copy_n(made, 64u, pool_.begin());
    crypto_wipe(made, sizeof(made));
}

void WorldParties::AddServer(const UdpAddress& server) noexcept
{
    for (Server& s : servers_)
        if (s.at.port == 0u) {
            s.at = server;
            s.since = now_ - 5000u;
            return;
        }
}

void WorldParties::Drop(Server& s) noexcept
{
    if (s.socket >= 0) ::close(s.socket);
    s.socket = -1;
    s.stage = 0u;
    s.in_size = s.out_size = 0u;
    s.since = now_;
}

void WorldParties::Close() noexcept
{
    Leave();
    for (Server& s : servers_) {
        if (s.stage == 3u) {
            constexpr std::uint8_t bye[2]{0xE0u, 0u};
            Queue(s, bye, sizeof(bye));
            (void)::send(s.socket, s.out, s.out_size, 0);
        }
        Drop(s);
    }
    crypto_wipe(secret_.data(), secret_.size());
    crypto_wipe(pool_.data(), pool_.size());
    *this = WorldParties{};
}

void WorldParties::Queue(Server& s, const std::uint8_t* data, std::size_t size) noexcept
{
    if (s.out_size + size > sizeof(s.out)) return; // said again soon
    std::memcpy(s.out + s.out_size, data, size);
    s.out_size += size;
    s.sent = now_;
}

void WorldParties::Topic(bool all, char (&text)[48]) const noexcept
{
    std::snprintf(text, sizeof(text), "double-rock/p%u/%08lx/%s", kVersion, static_cast<unsigned long>(game_), all ? "+" : "0");
}

void WorldParties::Host(const char* name, std::uint32_t id) noexcept
{
    Leave();
    if (!UdpTransport::CleanName(name, name_)) return;
    NewKeys();
    role_ = Role::Hosting;
    id_ = id;
    here_ = now_ - kHereMs;
}

bool WorldParties::Join(const Key& party) noexcept
{
    Leave();
    if (Find(party) == nullptr || outside_.port == 0u) return false;
    NewKeys();
    role_ = Role::Joining;
    other_ = party;
    offered_ = said_ = now_;
    Say(Kind::Offer, other_);
    return true;
}

void WorldParties::Leave() noexcept
{
    if (role_ == Role::Hosting) Say(Kind::Left, Key{});
    role_ = Role::None;
    matched_ = refused_ = false;
}

bool WorldParties::connected() const noexcept
{
    return std::any_of(servers_.begin(), servers_.end(), [](const Server& s) { return s.stage == 3u; });
}

WorldParties::Party* WorldParties::Find(const Key& key) noexcept
{
    for (std::size_t i = 0u; i < count_seen_; ++i)
        if (seen_[i].key == key) return &seen_[i];
    return nullptr;
}

bool WorldParties::Secret(const Key& other, Key& key, std::uint32_t& tag) const noexcept
{
    std::uint8_t shared[32], all[96], made[64];
    crypto_x25519(shared, secret_.data(), other.data());
    std::uint8_t any = 0u;
    for (const std::uint8_t b : shared) any |= b;
    const bool first = public_ < other;
    std::memcpy(all, shared, 32u);
    std::memcpy(all + 32, (first ? public_ : other).data(), 32u);
    std::memcpy(all + 64, (first ? other : public_).data(), 32u);
    crypto_blake2b(made, 64u, all, sizeof(all));
    std::copy_n(made, 32u, key.begin());
    tag = Get(made + 32) | 1u;
    crypto_wipe(shared, sizeof(shared));
    crypto_wipe(all, sizeof(all));
    crypto_wipe(made, sizeof(made));
    return any != 0u; // a key that gives the same secret with everybody
}

void WorldParties::Say(Kind kind, const Key& to) noexcept
{
    std::uint8_t text[kLockedBytes]{'D', 'W', kVersion, static_cast<std::uint8_t>(kind)};
    std::copy(public_.begin(), public_.end(), text + 4);
    std::size_t size = kLeftBytes;
    if (kind == Kind::Here) {
        Put(text + 36, id_);
        std::memcpy(text + 40, name_, sizeof(name_));
        size = kHereBytes;
    }
    if (kind == Kind::Offer || kind == Kind::Accept) {
        Key key;
        std::uint32_t tag;
        if (!Secret(to, key, tag)) return;
        std::copy(to.begin(), to.end(), text + 36);
        std::uint8_t seed[4], plain[kPlain];
        Put(seed, ++count_);
        crypto_blake2b_keyed(text + 68, 24u, pool_.data(), 64u, seed, 4u);
        PutAddress(plain, outside_);
        PutAddress(plain + 6, home_);
        Put(plain + 12, 0u);
        crypto_aead_lock(text + 108, text + 92, key.data(), text + 68, text, 68u, plain, kPlain);
        crypto_wipe(key.data(), key.size());
        size = kLockedBytes;
    }
    char topic[48];
    Topic(false, topic);
    const std::size_t name = std::strlen(topic), rest = 2u + name + size;
    std::uint8_t packet[256];
    std::size_t at = 0u;
    packet[at++] = 0x30u; // publish, not kept by the server
    if (rest > 127u) {
        packet[at++] = static_cast<std::uint8_t>((rest & 127u) | 128u);
        packet[at++] = static_cast<std::uint8_t>(rest >> 7u);
    } else {
        packet[at++] = static_cast<std::uint8_t>(rest);
    }
    packet[at++] = 0u;
    packet[at++] = static_cast<std::uint8_t>(name);
    std::memcpy(packet + at, topic, name);
    std::memcpy(packet + at + name, text, size);
    for (Server& s : servers_)
        if (s.stage == 3u) Queue(s, packet, at + name + size);
}

// Who joins offers; whose party it is takes the first and tells nobody else anything.
void WorldParties::Hear(const std::uint8_t* data, std::size_t size) noexcept
{
    if (size < kLeftBytes || data[0] != 'D' || data[1] != 'W' || data[2] != kVersion) return;
    const Kind kind = static_cast<Kind>(data[3]);
    Key from;
    std::copy_n(data + 4, kKey, from.begin());
    if (from == public_) return;
    if (kind == Kind::Left) {
        if (Party* const party = Find(from)) *party = seen_[--count_seen_];
        return;
    }
    if (kind == Kind::Here) {
        if (size != kHereBytes) return;
        char text[UdpTransport::kNameText], name[UdpTransport::kNameText];
        std::memcpy(text, data + 40, sizeof(text));
        text[sizeof(text) - 1u] = '\0';
        if (!UdpTransport::CleanName(text, name)) return;
        Party* party = Find(from);
        if (party == nullptr) {
            if (count_seen_ == kParties) return;
            party = &seen_[count_seen_++];
            *party = Party{};
            party->key = from;
        }
        std::memcpy(party->name, name, sizeof(name));
        party->id = Get(data + 36);
        party->seen = now_;
        return;
    }
    if (size != kLockedBytes || outside_.port == 0u || !std::equal(public_.begin(), public_.end(), data + 36)) return;
    if (kind == Kind::Accept ? role_ != Role::Joining || matched_ || other_ != from
                             : kind != Kind::Offer || role_ != Role::Hosting || (matched_ && other_ != from))
        return;
    Key key;
    std::uint32_t tag;
    std::uint8_t plain[kPlain];
    const bool good = Secret(from, key, tag) &&
                      crypto_aead_unlock(plain, data + 92, key.data(), data + 68, data, 68u, data + 108, kPlain) == 0;
    crypto_wipe(key.data(), key.size());
    if (!good) return;
    if (matched_) { // our answer was lost
        if (now_ - said_ >= 400u) said_ = now_, Say(Kind::Accept, from);
        return;
    }
    match_.outside = GetAddress(plain);
    match_.home = GetAddress(plain + 6);
    match_.tag = tag;
    match_.host = role_ == Role::Hosting;
    other_ = from;
    matched_ = true;
    if (match_.host) {
        Say(Kind::Accept, from);
        Say(Kind::Left, Key{}); // full: out of everybody's list
        said_ = now_;
    }
}

void WorldParties::Talk(Server& s) noexcept
{
    if (s.at.port == 0u) return;
    if (s.stage == 0u) {
        if (now_ - s.since < 5000u) return;
        s.since = now_;
        s.socket = ::socket(AF_INET, SOCK_STREAM, 0);
        if (s.socket < 0) return;
        const int flags = ::fcntl(s.socket, F_GETFL, 0);
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_addr.s_addr = htonl(s.at.ip);
        to.sin_port = htons(s.at.port);
        if (flags < 0 || ::fcntl(s.socket, F_SETFL, flags | O_NONBLOCK) != 0 ||
            (::connect(s.socket, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) != 0 && errno != EINPROGRESS && errno != EAGAIN)) {
            Drop(s);
            return;
        }
        s.stage = 1u;
    }
    if (s.stage == 1u) {
        pollfd ask{s.socket, POLLOUT, 0};
        if (::poll(&ask, 1, 0) > 0) {
            if ((ask.revents & (POLLERR | POLLHUP)) != 0) { Drop(s); return; }
            // A name that says nothing: part of the key of this visit.
            std::uint8_t hello[30]{0x10u, 28u, 0u, 4u, 'M', 'Q', 'T', 'T', 4u, 2u, 0u, 30u, 0u, 16u};
            for (std::size_t i = 0u; i < 16u; ++i) hello[14u + i] = static_cast<std::uint8_t>("0123456789abcdef"[public_[16u + i] & 15u]);
            Queue(s, hello, sizeof(hello));
            s.stage = 2u;
        } else if (now_ - s.since > 8000u) {
            Drop(s);
            return;
        }
    }
    if (s.stage < 2u) return;
    if (s.stage == 2u && now_ - s.since > 12000u) { Drop(s); return; }
    if (s.stage == 3u && now_ - s.sent > 10000u) {
        constexpr std::uint8_t ping[2]{0xC0u, 0u};
        Queue(s, ping, sizeof(ping));
    }
    if (s.out_size != 0u) {
        const ssize_t sent = ::send(s.socket, s.out, s.out_size, 0);
        if (sent < 0 && errno != EAGAIN && errno != EWOULDBLOCK) { Drop(s); return; }
        if (sent > 0) {
            s.out_size -= static_cast<std::size_t>(sent);
            std::memmove(s.out, s.out + sent, s.out_size);
        }
    }
    for (int round = 0; round < 8; ++round) {
        const ssize_t got = ::recv(s.socket, s.in + s.in_size, sizeof(s.in) - s.in_size, 0);
        if (got == 0 || (got < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) { Drop(s); return; }
        if (got < 0) break;
        s.in_size += static_cast<std::size_t>(got);
        std::size_t at = 0u;
        while (s.in_size - at >= 2u) {
            std::size_t length = 0u, head = 1u;
            bool whole = false;
            for (unsigned shift = 0u; head < 5u && at + head < s.in_size && !whole; shift += 7u, ++head) {
                length |= static_cast<std::size_t>(s.in[at + head] & 127u) << shift;
                whole = (s.in[at + head] & 128u) == 0u;
            }
            if (!whole && head < 5u) break;
            if (!whole || head + length > sizeof(s.in)) { Drop(s); return; } // nothing of ours is so long
            if (at + head + length > s.in_size) break;
            const std::uint8_t* const body = s.in + at + head;
            const std::uint8_t kind = s.in[at] >> 4u;
            at += head + length;
            if (kind == 2u && s.stage == 2u) {
                if (length < 2u || body[1] != 0u) { Drop(s); return; }
                char topic[48];
                Topic(true, topic);
                const std::size_t name = std::strlen(topic);
                std::uint8_t ask[64]{0x82u, static_cast<std::uint8_t>(name + 5u), 0u, 1u, 0u, static_cast<std::uint8_t>(name)};
                std::memcpy(ask + 6, topic, name);
                Queue(s, ask, name + 7u);
            } else if (kind == 9u && s.stage == 2u) {
                if (length < 3u || body[2] == 0x80u) { Drop(s); return; }
                s.stage = 3u;
            } else if (kind == 3u && length >= 2u) {
                const std::size_t name = static_cast<std::size_t>(body[0]) << 8u | body[1];
                const std::size_t skip = 2u + name + ((s.in[at - head - length] & 6u) != 0u ? 2u : 0u);
                char topic[48];
                Topic(true, topic);
                const std::size_t start = std::strlen(topic) - 1u;
                if (skip > length || name <= start || name > start + 2u || std::memcmp(body + 2, topic, start) != 0) continue;
                Hear(body + skip, length - skip);
            }
        }
        s.in_size -= at;
        std::memmove(s.in, s.in + at, s.in_size);
    }
}

void WorldParties::Poll(std::uint32_t now_ms) noexcept
{
    now_ = now_ms;
    for (std::size_t i = 0u; i < count_seen_;)
        if (now_ - seen_[i].seen >= kGoneMs) seen_[i] = seen_[--count_seen_];
        else ++i;
    if (!matched_ && connected()) {
        if (role_ == Role::Joining && !refused_) {
            if (now_ - offered_ > kOfferMs) {
                refused_ = true;
                if (Party* const party = Find(other_)) party->full = true;
            } else if (now_ - said_ >= 1000u) {
                said_ = now_;
                Say(Kind::Offer, other_);
            }
        }
        if (role_ == Role::Hosting && outside_.port != 0u && now_ - here_ >= kHereMs) here_ = now_, Say(Kind::Here, Key{});
    }
    for (Server& s : servers_) Talk(s);
}

} // namespace double_rock::net
