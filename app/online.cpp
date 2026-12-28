#if DR_COOP
#include "online.hpp"

#include <3ds.h>
#include <arpa/inet.h>
#include <malloc.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace double_rock::app {
namespace {
constexpr std::size_t kSocketMemory = 0x40000u;
#if DR_GAME == 9
constexpr std::uint32_t kGame = 0x0D0B0911u;
#else
constexpr std::uint32_t kGame = 0x0D0B1011u;
#endif
// The name of the own party, offered the next time.
constexpr char kNameFile[] = "sdmc:/3ds/double-rock/room.txt";
// Earlier versions kept a friend's internet code here, which is an address.
constexpr char kOldFriendFile[] = "sdmc:/3ds/double-rock/friend.txt";

std::uint32_t Now() noexcept { return static_cast<std::uint32_t>(osGetTime()); }
}

bool Online::Start() noexcept
{
    if (started_) return true;
    memory_ = memalign(0x1000u, kSocketMemory);
    if (memory_ == nullptr) return false;
    if (R_FAILED(socInit(static_cast<u32*>(memory_), kSocketMemory))) {
        std::free(memory_);
        memory_ = nullptr;
        return false;
    }
    started_ = true;
    return true;
}

void Online::Close() noexcept
{
    world_.Close();
    line.Close();
    if (started_) socExit();
    std::free(memory_);
    memory_ = nullptr;
    started_ = false;
}

bool Online::AskForName() noexcept
{
    char text[net::UdpTransport::kNameText]{};
    if (FILE* const file = std::fopen(kNameFile, "rb")) {
        text[std::fread(text, 1u, sizeof(text) - 1u, file)] = '\0';
        std::fclose(file);
    }
    if (!net::UdpTransport::CleanName(text, name_)) name_[0] = '\0';
    SwkbdState keyboard;
    swkbdInit(&keyboard, SWKBD_TYPE_WESTERN, 2, sizeof(text) - 1);
    swkbdSetHintText(&keyboard, "Name of your party (everybody sees it)");
    swkbdSetInitialText(&keyboard, name_);
    swkbdSetValidation(&keyboard, SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
    swkbdSetFeatures(&keyboard, SWKBD_DARKEN_TOP_SCREEN);
    if (swkbdInputText(&keyboard, text, sizeof(text)) != SWKBD_BUTTON_CONFIRM ||
        !net::UdpTransport::CleanName(text, name_))
        return false;
    if (FILE* const file = std::fopen(kNameFile, "wb")) {
        std::fputs(name_, file);
        std::fclose(file);
    }
    return true;
}

namespace {
bool Look(const char* name, const char* port, net::UdpAddress& address) noexcept
{
    addrinfo want{}, *found = nullptr;
    want.ai_family = AF_INET;
    if (getaddrinfo(name, port, &want, &found) != 0 || found == nullptr) return false;
    const auto* const at = reinterpret_cast<const sockaddr_in*>(found->ai_addr);
    address = {ntohl(at->sin_addr.s_addr), ntohs(at->sin_port)};
    freeaddrinfo(found);
    return address.port != 0u;
}
bool Unguessable(net::WorldParties::Random& random) noexcept
{
    if (R_FAILED(psInit())) return false;
    const bool good = R_SUCCEEDED(PS_GenerateRandomBytes(random.data(), random.size()));
    psExit();
    std::uint8_t any = 0u;
    for (const std::uint8_t b : random) any |= b;
    return good && any != 0u;
}
}

bool Online::Warn(Pages& pages) noexcept
{
    BottomScreen::Page page;
    page.title = "PARTIES";
    page.text = "\n\4Before you play online\n"
                "Two consoles are connected directly, so the other player's console gets your internet address. "
                "It is never shown, and sent locked, but a player with the right tools could find it.";
    page.rows[0] = {"A", "OK, show the parties", KEY_A};
    page.back = {"B", "Back", KEY_B};
    pages.Show(page);
    while (aptMainLoop()) {
        const u32 pressed = pages.Keys();
        if ((pressed & KEY_B) != 0u) return false;
        if ((pressed & KEY_A) != 0u) return warned_ = true;
        gspWaitForVBlank();
    }
    return false;
}

// A new line, as the host's or as somebody's who looks for a party. Without an answer from
// the internet the parties of the same Wi-Fi are still found.
bool Online::Reach(bool host) noexcept
{
    world_.Close();
    line.Close();
    if (!Start() || !line.Open(host, kGame, static_cast<std::uint32_t>(svcGetSystemTick()))) return false;
    line.World();
    line.Poll(Now());
    if (!asked_) {
        asked_ = true; // asked for once: it takes a moment each time
        (void)Look("stun.l.google.com", "19302", stun_[0]);
        (void)Look("stun.cloudflare.com", "3478", stun_[1]);
        (void)Look("test.mosquitto.org", "1883", servers_[0]);
        (void)Look("broker.hivemq.com", "1883", servers_[1]);
    }
    net::WorldParties::Random random{};
    internet_ = (stun_[0].port != 0u || stun_[1].port != 0u) && (servers_[0].port != 0u || servers_[1].port != 0u) &&
                Unguessable(random);
    if (internet_) {
        world_.Open(kGame ^ net::CoopLink::kVersion << 24u, random, Now());
        for (const net::UdpAddress& server : servers_)
            if (server.port != 0u) world_.AddServer(server);
        line.AskOutside(stun_[stun_[0].port != 0u ? 0 : 1], Now());
    } else {
        asked_ = false; // perhaps the next time
    }
    std::fill(random.begin(), random.end(), std::uint8_t{});
    return true;
}

bool Online::FindParty(bool& host, Pages& pages) noexcept
{
    using Line = net::UdpTransport;
    using World = net::WorldParties;
    enum class At : std::uint8_t { List, Own, Joining };
    constexpr u32 kPick[] = {KEY_A, KEY_X, KEY_L, KEY_R};
    constexpr const char* kPickName[] = {"A", "X", "L", "R"};
    constexpr std::size_t kShown = 4u, kAll = Line::kRooms + World::kParties;
    struct Entry {
        bool near{};
        Line::Room room{};
        World::Key key{};
        char name[Line::kNameText]{};
        std::uint32_t id{};
    };
    static Entry list[kAll];
    std::remove(kOldFriendFile);
    if (!warned_ && !Warn(pages)) return false;
    BottomScreen::Page busy;
    busy.title = "PARTIES";
    busy.text = "\n\n\n\4Connecting...";
    pages.Show(busy);
    for (unsigned i = 0u; i < 3u; ++i) gspWaitForVBlank(); // names may take seconds to be found

    At at = host ? At::Own : At::List;
    if (host && name_[0] == '\0' && !AskForName()) at = At::List;
    bool good = Reach(at == At::Own), calling = false, second = false, reached = false;
    std::uint32_t since = Now(), called = since, begun = since;
    std::size_t from = 0u, count = 0u;
    const char* news = "";
    char shown[720] = "?", joining[Line::kNameText]{};
    const auto show_own = [&] {
        line.Forget();
        line.OpenRoom(name_);
        if (internet_) world_.Host(name_, line.tag() * 2654435769u);
        calling = false;
    };
    const auto look = [&] {
        world_.Leave();
        line.Forget();
        line.Look(ntohl(static_cast<std::uint32_t>(gethostid())));
        at = At::List;
        calling = false;
        begun = Now();
    };
    if (good && at == At::Own) show_own();
    else if (good) look();
    while (aptMainLoop()) {
        const u32 pressed = pages.Keys();
        if ((pressed & KEY_B) != 0u) {
            if (at == At::List || !good) break;
            news = "";
            if (at == At::Own) good = Reach(false);
            if (good) look();
        } else if (!good) {
            if ((pressed & KEY_A) != 0u && (good = Reach(false))) look();
        } else if (at == At::List) {
            // The list is still the one that was drawn.
            for (std::size_t i = 0u; i < kShown && from + i < count; ++i) {
                if ((pressed & kPick[i]) == 0u) continue;
                const Entry& entry = list[from + i];
                std::snprintf(joining, sizeof joining, "%s", entry.name);
                news = "";
                if (entry.near ? line.Enter(entry.room) : world_.Join(entry.key)) {
                    at = At::Joining;
                    calling = entry.near;
                    called = Now();
                } else {
                    news = "\5That party is not there any more.";
                }
                break;
            }
            if ((pressed & KEY_SELECT) != 0u) from += kShown;
            if ((pressed & KEY_Y) != 0u && AskForName()) {
                pages.Show(busy);
                good = Reach(true);
                at = At::Own;
                news = "";
                if (good) show_own();
            }
        } else if (at == At::Own && !line.together() && (pressed & KEY_A) != 0u && AskForName()) {
            show_own();
        }

        if (good) {
            line.Poll(Now());
            if (internet_) {
                world_.SetOwn(line.outside(), {ntohl(static_cast<std::uint32_t>(gethostid())), line.port()});
                world_.Poll(Now());
                if (line.outside().port != 0u) reached = true;
                else if (!second && Now() - begun > 3000u && stun_[1].port != 0u) {
                    second = true;
                    line.AskOutside(stun_[1], Now());
                }
                if (!calling && at != At::List && world_.matched()) {
                    const World::Match& match = world_.match();
                    line.CallBoth(match.outside, match.home, match.tag, match.host);
                    calling = true;
                    called = Now();
                }
            }
            // A little longer than that: the other one needs our answers just as much.
            if (at == At::List || !line.together()) since = Now();
            else {
                if (at == At::Own && !calling) world_.Leave(), calling = true; // came by the Wi-Fi: full now
                if (Now() - since > 1000u) {
                    host = at == At::Own;
                    world_.Close();
                    return true;
                }
            }
            if (at == At::Joining && ((!calling && world_.refused()) || (calling && !line.together() && Now() - called > 15000u))) {
                news = calling ? "\5That party could not be reached." : "\5That party is full or closed.";
                look();
            } else if (at == At::Own && calling && !line.together() && Now() - called > 15000u) {
                show_own(); // some routers let nobody in; the next one may
            }
        }
        // What is open now: each party once, the way over the Wi-Fi first.
        if (at == At::List) {
            count = 0u;
            for (std::size_t i = 0u; good && i < line.rooms(); ++i) {
                const Line::Room& room = line.room(i);
                if (room.game != kGame) continue;
                Entry& entry = list[count++];
                entry = Entry{};
                entry.near = true;
                entry.room = room;
                entry.id = room.tag * 2654435769u;
                std::memcpy(entry.name, room.name, sizeof entry.name);
            }
            const std::size_t near = count;
            for (std::size_t i = 0u; good && internet_ && i < world_.count() && count < kAll; ++i) {
                const World::Party& party = world_.party(i);
                bool twice = party.full;
                for (std::size_t k = 0u; k < near; ++k) twice = twice || list[k].id == party.id;
                if (twice) continue;
                Entry& entry = list[count++];
                entry = Entry{};
                entry.key = party.key;
                entry.id = party.id;
                std::memcpy(entry.name, party.name, sizeof entry.name);
            }
            // Always in the same order, wherever the servers put them.
            std::sort(list, list + count, [](const Entry& a, const Entry& b) {
                const int order = std::strcmp(a.name, b.name);
                return a.near != b.near ? a.near : order != 0 ? order < 0 : a.id < b.id;
            });
            if (from >= count) from = 0u;
        }

        BottomScreen::Page page;
        page.title = "PARTIES";
        page.back = {"B", at == At::List ? "Back" : at == At::Own ? "Close party" : "Parties", KEY_B};
        char text[360], labels[kShown][40];
        std::size_t row = 0u;
        const char* const reach = !internet_ ? "Only this Wi-Fi: the internet does not answer." :
            world_.connected() && reached ? "" : Now() - begun > 12000u ? "The internet is slow to answer..." : "Connecting to the world...";
        if (!good) {
            std::snprintf(text, sizeof text, "\n\n\5No connection.\n\nIs Wi-Fi on?");
            page.rows[row++] = {"A", "Try again", KEY_A};
        } else if (line.together()) {
            std::snprintf(text, sizeof text, "\n\n\3%s\n\4Connected!", at == At::Own ? name_ : joining);
        } else if (at == At::Own) {
            page.side = "1 / 2";
            std::snprintf(text, sizeof text, "\3%s\n\4%s\nOther players see it in their list.\n%s", name_,
                          calling ? "A player is joining..." : "Your party is open", reach);
            page.rows[row++] = {"A", "Change the name", KEY_A};
        } else if (at == At::Joining) {
            std::snprintf(text, sizeof text, "\n\n\3%s\n\4Joining...", joining);
        } else {
            if (*news != '\0') std::snprintf(text, sizeof text, "%s", news);
            else if (count != 0u) std::snprintf(text, sizeof text, "\4Tap a party to join. %s", reach);
            else std::snprintf(text, sizeof text, "\4%s\n%s", Now() - begun > 5000u ? "No parties are open now." : "Looking for parties...", reach);
            for (; row < kShown && from + row < count; ++row) {
                const Entry& entry = list[from + row];
                std::snprintf(labels[row], sizeof labels[row], "%s%s", entry.name, entry.near ? "  (this Wi-Fi)" : "");
                page.rows[row] = {kPickName[row], labels[row], kPick[row]};
            }
            page.rows[row++] = {"Y", "Open a party", KEY_Y};
            if (count > kShown) page.rows[row++] = {"SELECT", "More parties", KEY_SELECT};
        }
        page.text = text;
        char now[720];
        int length = std::snprintf(now, sizeof now, "%s|%s", text, page.back.label);
        for (std::size_t i = 0u; i < row; ++i)
            length += std::snprintf(now + length, sizeof now - static_cast<std::size_t>(length), "|%s", page.rows[i].label);
        if (std::strcmp(now, shown) != 0) {
            std::strcpy(shown, now);
            pages.Show(page);
        }
        gspWaitForVBlank();
    }
    Close();
    return false;
}

} // namespace double_rock::app
#endif
